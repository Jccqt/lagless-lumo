"""The detail model, and what the app does today to compare it with."""
import torch
import torch.nn as nn
import torch.nn.functional as F


def places(low, high, start, count, device):
    """Where output pixels start..start+count fall in the small picture."""
    return (torch.arange(start, start + count, device=device) + 0.5) * low / high - 0.5


class Detail(nn.Module):
    """A few small layers on the small picture. Each of its pixels then gives a
    little curved patch, and every output pixel blends the four patches around
    it. So one model fits every drawn size, and most work is on the small picture.

    pack=2 handles two by two pixels at a time: a quarter of the places to work
    out, so each can have more channels for the same cost.

    hold keeps every output pixel between the darkest and brightest of the four
    small pixels around it, so an edge can't get a halo."""

    def __init__(self, channels=8, layers=2, terms=8, pack=1, hold=False):
        super().__init__()
        self.hold = hold
        self.terms, self.pack = terms, pack
        width = 3 if pack > 1 else 5
        self.first = nn.Conv2d(pack * pack, channels, width, padding=width // 2, padding_mode="replicate")
        self.mid = nn.ModuleList(
            nn.Conv2d(channels, channels, 3, padding=1, padding_mode="replicate") for _ in range(layers))
        self.last = nn.Conv2d(channels, terms * pack * pack, 3, padding=1, padding_mode="replicate")
        nn.init.zeros_(self.last.weight)
        nn.init.zeros_(self.last.bias)

    def cost(self):
        """Multiplications for each pixel of the small picture."""
        return sum(p.numel() for n, p in self.named_parameters() if n.endswith("weight")) / self.pack ** 2

    def forward(self, small, ys, xs, base):
        """small [b,1,h,w]; ys [b,H] and xs [b,W]: places in small; base [b,1,H,W]."""
        inside = small - 0.5
        if self.pack > 1:
            high, wide = small.shape[2:]
            inside = F.pad(inside, (0, -wide % self.pack, 0, -high % self.pack), mode="replicate")
            inside = F.pixel_unshuffle(inside, self.pack)
        f = F.relu(self.first(inside))
        for conv in self.mid:
            f = F.relu(conv(f)) + f
        patch = self.last(f)
        if self.pack > 1:
            patch = F.pixel_shuffle(patch, self.pack)[:, :, : small.shape[2], : small.shape[3]]
        b, _, h, w = patch.shape
        y0, x0 = ys.floor().long(), xs.floor().long()
        batch = torch.arange(b, device=small.device)[:, None, None]
        out, around = 0, []
        for dy in (0, 1):
            for dx in (0, 1):
                yi, xi = (y0 + dy).clamp(0, h - 1), (x0 + dx).clamp(0, w - 1)
                v, u = (ys - (y0 + dy))[:, :, None], (xs - (x0 + dx))[:, None, :]
                weight = (1 - v.abs()) * (1 - u.abs())
                u, v = u.expand(-1, v.shape[1], -1), v.expand(-1, -1, u.shape[2])
                shape = torch.stack([torch.ones_like(u), u, v, u * v, u * u, v * v, u * u * v, u * v * v,
                                     u ** 3, v ** 3, u ** 3 * v, u * v ** 3][: self.terms], -1)
                c = patch.permute(0, 2, 3, 1)[batch, yi[:, :, None], xi[:, None, :]]
                out = out + weight * (c * shape).sum(-1)
                around.append(small[:, 0][batch, yi[:, :, None], xi[:, None, :]])
        out = base + out[:, None]
        if self.hold:
            around = torch.stack(around)
            out = torch.maximum(torch.minimum(out, around.amax(0)[:, None]), around.amin(0)[:, None])
        return out


def easu(small, ys, xs):
    """FSR 1's enlarging filter for one channel. Same arguments as Detail."""
    b, _, h, w = small.shape
    img = small[:, 0]
    batch = torch.arange(b, device=small.device)[:, None, None]
    y0, x0 = ys.floor().long(), xs.floor().long()
    v, u = (ys - y0)[:, :, None].expand(-1, -1, xs.shape[1]), (xs - x0)[:, None, :].expand(-1, ys.shape[1], -1)
    at = lambda ox, oy: img[batch, (y0 + oy).clamp(0, h - 1)[:, :, None], (x0 + ox).clamp(0, w - 1)[:, None, :]]
    dx = dy = length = 0
    for ox, oy, k in ((0, 0, (1 - u) * (1 - v)), (1, 0, u * (1 - v)), (0, 1, (1 - u) * v), (1, 1, u * v)):
        up, left, c, right, down = at(ox, oy - 1), at(ox - 1, oy), at(ox, oy), at(ox + 1, oy), at(ox, oy + 1)
        for a, z in ((left, right), (up, down)):
            big = torch.maximum((z - c).abs(), (c - a).abs())
            flat = torch.where(big > 1e-9, ((z - a).abs() / big.clamp_min(1e-9)).clamp(0, 1), 0)
            length = length + flat * flat * k
        dx, dy = dx + (right - left) * k, dy + (down - up) * k
    r = dx * dx + dy * dy
    none = r < 1 / 32768
    scale = 1 / r.clamp_min(1 / 32768).sqrt()
    dx, dy = torch.where(none, 1.0, dx * scale), torch.where(none, 0.0, dy * scale)
    length = (length * 0.5) ** 2
    stretch = (dx * dx + dy * dy) / torch.maximum(dx.abs(), dy.abs())
    lx, ly = 1 + (stretch - 1) * length, 1 - 0.5 * length
    lobe = 0.5 + (0.25 - 0.04 - 0.5) * length
    total = weights = 0
    for ox, oy in ((0, -1), (1, -1), (-1, 1), (0, 1), (0, 0), (-1, 0), (1, 1), (2, 1), (2, 0), (1, 0), (1, 2), (0, 2)):
        px, py = ox - u, oy - v
        d = torch.minimum((((px * dx + py * dy) * lx) ** 2 + ((py * dx - px * dy) * ly) ** 2), 1 / lobe)
        k = (25 / 16 * (0.4 * d - 1) ** 2 - 9 / 16) * (lobe * d - 1) ** 2
        total, weights = total + at(ox, oy) * k, weights + k
    near = torch.stack([at(0, 0), at(1, 0), at(0, 1), at(1, 1)])
    return torch.maximum(torch.minimum(total / weights, near.amax(0)), near.amin(0))[:, None]


def linear(small, ys, xs):
    """Plain bilinear enlarging, which costs almost nothing. Same arguments as easu."""
    b, _, h, w = small.shape
    batch = torch.arange(b, device=small.device)[:, None, None]
    y0, x0 = ys.floor().long(), xs.floor().long()
    v, u = (ys - y0)[:, :, None], (xs - x0)[:, None, :]
    at = lambda ox, oy: small[:, 0][batch, (y0 + oy).clamp(0, h - 1)[:, :, None], (x0 + ox).clamp(0, w - 1)[:, None, :]]
    return ((at(0, 0) * (1 - u) + at(1, 0) * u) * (1 - v) + (at(0, 1) * (1 - u) + at(1, 1) * u) * v)[:, None]


BASES = {"easu": easu, "linear": linear}


def cross(p):
    q = F.pad(p, (1, 1, 1, 1), mode="replicate")
    return q[..., :-2, 1:-1], q[..., 1:-1, :-2], q[..., 1:-1, 2:], q[..., 2:, 1:-1]


def trust(captured, model):
    worst = F.max_pool2d(F.pad((captured - model).abs(), (1, 1, 1, 1), mode="replicate"), 3, 1)
    return 1 - ((worst * 255 - 3) / 5).clamp(0, 1)


def today(captured, model, enlarged, sharpness=0.574):
    """ComposePS in unstretch.hlsl: light sharpening, less in smooth areas."""
    b, d, f, h = cross(enlarged)
    low, high = torch.stack([b, d, f, h]).amin(0), torch.stack([b, d, f, h]).amax(0)
    spread = torch.maximum(high, enlarged) - torch.minimum(low, enlarged)
    hit = torch.maximum(-low / (4 * high).clamp_min(1e-5), (1 - high) / (4 * low - 4).clamp_max(-1e-5))
    lobe = hit.clamp(-0.1875, 0) * sharpness
    change = (lobe * (b + d + f + h) + enlarged) / (4 * lobe + 1) - captured
    gate = ((spread * 255 - 4) / 8).clamp(0, 1)
    change = change * change.abs() / (change.abs() + 0.5 / 255) * gate * gate * (3 - 2 * gate)
    return (captured + trust(captured, model) * change).clamp(0, 1)
