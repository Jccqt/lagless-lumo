"""Smooth mode as the app makes it today (clean look, precise motion on), in PyTorch.

A copy of src/shaders/frame_gen.hlsl and motion.hlsl with the settings in
src/frame_gen.cpp. Left out: the HUD history, which needs several real pictures.
Pictures are [3,h,w] from 0 to 1. A pixel's centre is at i + 0.5, as in the shaders.
"""
import torch
import torch.nn.functional as F

PENALTY, FIT, SPREAD = 0.25, 32.0, 12.0
ERR, GATE = 16.0, 0.20
STILL, COLOUR, AROUND = 2.0, 6.0, 6
AGREE, LOOK = 8.0, 32.0


def sample(img, x, y):
    """Bilinear reads of img [c,h,w] at x, y (any one shape), clamped at the edges."""
    c, h, w = img.shape
    grid = torch.stack([2 * x / w - 1, 2 * y / h - 1], -1).reshape(1, 1, -1, 2)
    out = F.grid_sample(img[None], grid, mode="bilinear", padding_mode="border", align_corners=False)
    return out.reshape(c, *x.shape)


def spots(h, w, like):
    """Whole numbers y, x for every pixel, as floats."""
    return torch.meshgrid(torch.arange(h, device=like.device, dtype=torch.float32),
                          torch.arange(w, device=like.device, dtype=torch.float32), indexing="ij")


def luma(rgb):
    return (rgb * rgb.new_tensor([0.2126, 0.7152, 0.0722])[:, None, None]).sum(0, keepdim=True)


def shrink(img, by):
    """Average of by x by blocks. The last row or column repeats when it does not divide."""
    h, w = img.shape[1:]
    return F.avg_pool2d(F.pad(img[None], (0, -w % by, 0, -h % by), mode="replicate"), by)[0]


def around(img, reach, kind):
    p = F.pad(img[None], (reach,) * 4, mode="replicate")
    if kind == "mean":
        return F.avg_pool2d(p, 2 * reach + 1, 1)[0]
    return F.max_pool2d(p, 2 * reach + 1, 1)[0] if kind == "max" else -F.max_pool2d(-p, 2 * reach + 1, 1)[0]


# --- Block motion: one guess per 4x4 pixels of a level ---

def block_cost(prev, cur, v):
    gh, gw = v.shape[:2]
    by, bx = spots(gh, gw, v)
    o = torch.arange(6, device=v.device, dtype=torch.float32) - 0.5
    y, x = (by * 4)[..., None, None] + o[:, None], (bx * 4)[..., None, None] + o
    hx, hy = v[..., 0, None, None] / 2, v[..., 1, None, None] / 2
    x, y = x.expand(gh, gw, 6, 6), y.expand(gh, gw, 6, 6)
    return (sample(prev, x - hx, y - hy) - sample(cur, x + hx, y + hy))[0].abs().sum((-1, -2)) * 255 / 36


def choose(options, costs):
    """The cheapest option for each block. The first wins a tie, as in the shader."""
    cost, i = torch.stack(costs).min(0)
    return torch.stack(options).gather(0, i[None, ..., None].expand(1, *i.shape, 2))[0], cost


def search(prev, cur):
    """prev, cur: brightness at 1/4, 1/8 and 1/16 size. Returns guesses in 1/4-size pixels."""
    field = None
    for level in (2, 1, 0):
        a, b = prev[level], cur[level]
        gh, gw = -(-a.shape[1] // 4), -(-a.shape[2] // 4)
        stray = lambda v, p: PENALTY * (v - p).abs().sum(-1)
        step = lambda x, y: a.new_tensor([x, y])
        if field is None:
            zero = a.new_zeros(gh, gw, 2)
            options = [zero + step(x, y) for y in range(-8, 9) for x in range(-8, 9)]
            best, cost = choose(options, [block_cost(a, b, v) + 0.5 * stray(v, zero) for v in options])
        else:
            ph, pw = field.shape[:2]
            by, bx = (g.long() for g in spots(gh, gw, a))
            py, px = (by // 2).clamp(max=ph - 1), (bx // 2).clamp(max=pw - 1)
            guess = field[py, px] * 2
            options = [guess] + [field[(py + dy).clamp(0, ph - 1), (px + dx).clamp(0, pw - 1)] * 2
                                 for dx, dy in ((-1, 0), (1, 0), (0, -1), (0, 1))] + [torch.zeros_like(guess)]
            best, cost = choose(options, [block_cost(a, b, v) + stray(v, guess) for v in options])
            tries = [[(x, y) for y in range(-2, 3) for x in range(-2, 3) if x or y]]
            if level == 0:
                tries.append([(x / 2, y / 2) for y in range(-1, 2) for x in range(-1, 2) if x or y])
            for steps in tries:
                options = [best] + [best + step(*s) for s in steps]
                best, cost = choose(options, [cost] + [block_cost(a, b, v) + stray(v, guess) for v in options[1:]])
        field = best
        for _ in range(2):
            options = near(field)
            fits = [block_cost(a, b, v) for v in options]
            field, _ = choose(options, fits[:1] + [f + 0.5 * PENALTY for f in fits[1:]])
    options = near(field)
    order = options[1:5] + options[:1] + options[5:]
    return choose(order, [sum((v - w).abs().sum(-1) for w in order) for v in order])[0]


def near(field):
    """The field itself, then its eight neighbours in reading order."""
    gh, gw = field.shape[:2]
    y, x = (g.long() for g in spots(gh, gw, field))
    at = lambda dx, dy: field[(y + dy).clamp(0, gh - 1), (x + dx).clamp(0, gw - 1)]
    return [field] + [at(dx, dy) for dy in (-1, 0, 1) for dx in (-1, 0, 1) if dx or dy]


# --- Precise motion: motion.hlsl ---

def patch_motion(a, b, coarse):
    h, w = a.shape[1:]
    ph, pw = -(-(h - 8) // 4) + 1, -(-(w - 8) // 4) + 1
    iy, ix = spots(ph, pw, a)
    cy, cx = (iy * 4).clamp(max=h - 8), (ix * 4).clamp(max=w - 8)
    o = torch.arange(8, device=a.device, dtype=torch.float32)
    y = (cy[..., None, None] + o[:, None]).expand(ph, pw, 8, 8)
    x = (cx[..., None, None] + o).expand(ph, pw, 8, 8)
    load = lambda dx, dy: a[0][(y.long() + dy).clamp(0, h - 1), (x.long() + dx).clamp(0, w - 1)]
    here = load(0, 0)
    miss = lambda u: sample(b, x + 0.5 + u[..., 0, None, None], y + 0.5 + u[..., 1, None, None])[0] - here
    error = lambda u: miss(u).var((-1, -2), unbiased=False)
    if coarse is None:
        u = a.new_zeros(ph, pw, 2)
    else:
        rx, ry = coarse.shape[2] / w, coarse.shape[1] / h
        u = sample(coarse, (cx + 4) * rx, (cy + 4) * ry).permute(1, 2, 0) / a.new_tensor([rx, ry])
    start = u
    first = e = error(u)
    gx, gy = (load(1, 0) - load(-1, 0)) / 2, (load(0, 1) - load(0, -1)) / 2
    gx, gy = gx - gx.mean((-1, -2), keepdim=True), gy - gy.mean((-1, -2), keepdim=True)
    hxx, hyy, hxy = (gx * gx).sum((-1, -2)) + 1e-4, (gy * gy).sum((-1, -2)) + 1e-4, (gx * gy).sum((-1, -2))
    det = hxx * hyy - hxy * hxy
    for turn in range(2):
        for _ in range(2):
            options = [u] + [u[(iy.long() + dy).clamp(0, ph - 1), (ix.long() + dx).clamp(0, pw - 1)]
                             for dx, dy in ((1, 0), (-1, 0), (0, 1), (0, -1))]
            u, e = choose(options, [e] + [error(v) for v in options[1:]])
        for _ in range(8):
            d = miss(u)
            bx, by = (gx * d).sum((-1, -2)), (gy * d).sum((-1, -2))
            u = u - torch.stack([hyy * bx - hxy * by, hxx * by - hxy * bx], -1) / det[..., None].clamp_min(1e-12)
        e = error(u)
    worse = e > first
    u = torch.where(worse[..., None], start, u)
    # Every pixel: a mean of the patches over it, less of those that fit it badly.
    py, px = spots(h, w, a)
    total, weights = a.new_zeros(2, h, w), a.new_zeros(h, w)
    for dy in (-1, 0, 1):
        for dx in (-1, 0, 1):
            jy, jx = py.long() // 4 + dy, px.long() // 4 + dx
            inside = (jy >= 0) & (jx >= 0) & (jy < ph) & (jx < pw)
            jy, jx = jy.clamp(0, ph - 1), jx.clamp(0, pw - 1)
            qy, qx = cy[jy, jx], cx[jy, jx]
            inside = inside & (py >= qy) & (px >= qx) & (py < qy + 8) & (px < qx + 8)
            v = u[jy, jx]
            off = (sample(b, px + 0.5 + v[..., 0], py + 0.5 + v[..., 1])[0] - a[0]).abs() * 255
            k = inside / off.clamp_min(1)
            total, weights = total + k * v.permute(2, 0, 1), weights + k
    return torch.where(weights > 0, total / weights.clamp_min(1e-9), 0)


def precise(prev, cur):
    """Halfway motion in full-size pixels [2,h/4,w/4] and how far to trust it [1,h/4,w/4].
    Then the whole motion from the older picture to the newer one, and back."""
    both = []
    for a, b in ((prev, cur), (cur, prev)):
        motion = None
        for p, q in reversed(list(zip(a, b))):
            if min(p.shape[1:]) >= 16:
                motion = patch_motion(p, q, motion)
        both.append(motion)
    f, r = both
    y, x = spots(*f.shape[1:], f)
    y, x = y + 0.5, x + 0.5
    there, back = 4 * (f + sample(r, x + f[0], y + f[1])), 4 * (r + sample(f, x + r[0], y + r[1]))
    agree = torch.exp(-((there ** 2).sum(0) + (back ** 2).sum(0)) / (2 * AGREE * AGREE))
    v = 2 * (f - r)
    hx, hy = v[0] / 8, v[1] / 8
    off = (sample(prev[0], x - hx, y - hy) - sample(cur[0], x + hx, y + hy)).abs() * 255
    trust = around(agree[None] * torch.exp(-around(off, 1, "mean") / LOOK), 1, "min")
    return v, around(trust, 2, "mean"), 4 * f, 4 * r


def is_still(a, b):
    """Pixels that look the same in both real pictures, with most of the 3x3 around them the same too."""
    d = (a - b) * 255
    same = ((luma(d).abs() < STILL) & (d.abs().amax(0, keepdim=True) < COLOUR)).float()
    return (same > 0) & (around(same, 1, "mean") * 9 > AROUND - 0.5)


def smooth(a, b):
    """Everything the last pass works with, for the older picture a and the newer one b."""
    h, w = a.shape[1:]
    la, lb = luma(a), luma(b)
    quarter = [[shrink(p, 4)] for p in (la, lb)]
    for levels in quarter:
        for _ in range(4):
            levels.append(shrink(levels[-1], 2))
    guesses = search(quarter[0][:3], quarter[1][:3]) * 4
    gh, gw = guesses.shape[:2]
    ha, hb = shrink(la, 2), shrink(lb, 2)
    qy, qx = spots(*ha.shape[1:], a)
    place = lambda q, n: torch.round((q * 2 + 1 - 8) / 16).clamp(0, n - 1).long()
    ny, nx = place(qy, gh), place(qx, gw)
    y, x = spots(h, w, a)
    iy, ix = y.long() // 2, x.long() // 2
    y, x = y + 0.5, x + 0.5
    best, total, weights = None, 0, 1e-6
    for k in range(9):
        jy, jx = (ny + k // 3 - 1).clamp(0, gh - 1), (nx + k % 3 - 1).clamp(0, gw - 1)
        v = guesses[jy, jx]
        cost = 0
        for dy in (-1, 0, 1):
            for dx in (-1, 0, 1):
                sx, sy = qx + 0.5 + dx, qy + 0.5 + dy
                cost = cost + (sample(ha, sx - v[..., 0] / 4, sy - v[..., 1] / 4)
                               - sample(hb, sx + v[..., 0] / 4, sy + v[..., 1] / 4))[0].abs()
        cost = cost * 255 / 9
        block = v if best is None else torch.where((cost < best)[..., None], v, block)
        best = cost if best is None else torch.minimum(best, cost)
        v, by, bx = v[iy, ix], jy[iy, ix] * 16 + 8, jx[iy, ix] * 16 + 8
        k = torch.exp(-((bx - x) ** 2 + (by - y) ** 2) / (2 * SPREAD * SPREAD)) * torch.exp(-cost[iy, ix] / FIT)
        total = total + k / 2 * (sample(a, x - v[..., 0] / 2, y - v[..., 1] / 2)
                                 + sample(b, x + v[..., 0] / 2, y + v[..., 1] / 2))
        weights = weights + k
    fit = shrink(best[None], 2)
    marks = (fit > ERR).float()
    share = marks.mean().item()
    marks = (around(around(marks, 2, "max"), 2, "mean") * 1.5).clamp(0, 1)
    v, trust, forth, back = precise(*quarter)
    full = sample(torch.cat([v, trust]), x / 4, y / 4)
    return {"blend": total / weights,
            "older": sample(a, x - full[0] / 2, y - full[1] / 2),
            "newer": sample(b, x + full[0] / 2, y + full[1] / 2),
            "real": b, "still": is_still(a, b), "share": share,
            "motion": v, "trust": trust, "marks": marks, "fit": fit, "before": quarter[0][0], "guesses": guesses, "forth": forth, "back": back,
            "block": block.permute(2, 0, 1)}
