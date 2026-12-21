"""Trains Restore, the small network that undoes the Switch's 720p-to-1080p stretch.

Training needs pictures the game drew, which a capture can't give directly.
But a 1080p capture of a 720p game, shrunk back to 720p, is close to what the
game drew. So the network learns the same job one size down: it gets that 720p
picture shrunk to 480p and stretched back to 720p (the same 1.5x stretch the
console does, with bilinear, bicubic or Lanczos filtering), and learns to give
back the 720p picture. It then runs on the real 1080p capture.

Each pixel's place in the stretch's 3-pixel pattern is an input too. Some
samples use other stretch sizes (1.25x, 1.33x, 2x) with the place left out,
so the network also does something sensible when the game isn't 720p.

Usage:
    python train.py FRAMES_DIR [steps] [out.npz]
FRAMES_DIR holds 1080p PNG frames captured from a 720p game (no game footage
is kept in this repository). Needs numpy, pillow, jax and optax (CPU is fine:
about 25 minutes for 15000 steps on 4 cores).
Then: python export_hlsl.py out.npz ../../src/shaders/restore.hlsl
"""
import glob
import sys
import time

import jax
import jax.numpy as jnp
import numpy as np
import optax
from PIL import Image

C, L = 4, 5          # channels per layer, layers after the first
P = 96               # training patch size (a multiple of 3 and 4 and 5)
KERNELS = [Image.BILINEAR, Image.BICUBIC, Image.LANCZOS]
SCALES = [(2, 3), (4, 5), (3, 4), (1, 2)]  # first: the Switch's 720p -> 1080p
rng = np.random.default_rng(0)


def load(folder):
    frames = []
    for path in sorted(glob.glob(folder + "/*.png")):
        im = Image.open(path).convert("RGB")
        frames.append(np.asarray(im.resize((im.width * 2 // 3, im.height * 2 // 3), Image.BOX)))
    return np.stack(frames)


def phase_feat(y0, x0, h, w):
    ys, xs = np.arange(y0, y0 + h) % 3, np.arange(x0, x0 + w) % 3
    py = np.eye(3, dtype=np.float32)[ys][:, None, :].repeat(w, 1)
    px = np.eye(3, dtype=np.float32)[xs][None, :, :].repeat(h, 0)
    return np.concatenate([py, px], -1)


# How the smaller picture is made. A sharp filter (Lanczos) most of the time,
# like a game drawn at that size; a soft one (box) alone teaches the network
# to over-sharpen crisp pictures.
DOWN = [Image.BOX, Image.BICUBIC, Image.LANCZOS]


def degrade(g, kernel, scale):
    lo_n, hi_n = scale
    h, w = g.shape[:2]
    down = DOWN[int(rng.choice(3, p=[0.2, 0.3, 0.5]))]
    lo = Image.fromarray(g).resize((w * lo_n // hi_n, h * lo_n // hi_n), down)
    return np.asarray(lo.resize((w, h), KERNELS[kernel]), dtype=np.float32) / 255


def batch(G, ids, size):
    X, Y = [], []
    H, W = G.shape[1:3]
    for _ in range(size):
        i = int(rng.choice(ids))
        k = int(rng.integers(3))
        sc = SCALES[0] if rng.random() < 0.7 else SCALES[int(rng.integers(1, 4))]
        q = sc[1]  # crop on the pattern's grid so its phase stays right
        y0 = int(rng.integers(0, (H - P) // q)) * q
        x0 = int(rng.integers(0, (W - P) // q)) * q
        g = G[i][y0:y0 + P, x0:x0 + P]
        d = degrade(g, k, sc)
        ph = phase_feat(y0, x0, P, P) if sc == SCALES[0] else np.zeros((P, P, 6), np.float32)
        X.append(np.concatenate([d, ph], -1))
        Y.append(g.astype(np.float32) / 255)
    X = np.stack(X)
    X[..., :3] += rng.normal(0, 0.004, X[..., :3].shape).astype(np.float32)
    return jnp.array(X), jnp.array(np.stack(Y))


def init(key):
    ks = jax.random.split(key, L + 3)
    p = {"w0": jax.random.normal(ks[0], (3, 3, 9, C)) * np.sqrt(2 / 81), "b0": jnp.zeros(C)}
    for l in range(L):
        p["w%d" % (l + 1)] = jax.random.normal(ks[l + 1], (3, 3, 2 * C, C)) * np.sqrt(2 / (18 * C))
        p["b%d" % (l + 1)] = jnp.zeros(C)
    p["wo"] = jax.random.normal(ks[-1], (2 * C * (L + 1), 3)) * 0.01
    p["bo"] = jnp.zeros(3)
    p["po"] = jnp.zeros((6, 3))  # output bias by stretch phase
    return p


def conv(x, w, b):
    return jax.lax.conv_general_dilated(x, w, (1, 1), "SAME",
                                        dimension_numbers=("NHWC", "HWIO", "NHWC")) + b


def crelu(x):
    return jnp.concatenate([jax.nn.relu(x), jax.nn.relu(-x)], -1)


def model(p, x):
    feats = [crelu(conv(x, p["w0"], p["b0"]))]
    for l in range(L):
        feats.append(crelu(conv(feats[-1], p["w%d" % (l + 1)], p["b%d" % (l + 1)])))
    return x[..., :3] + jnp.concatenate(feats, -1) @ p["wo"] + p["bo"] + x[..., 3:] @ p["po"]


def loss(p, x, y):
    o = model(p, x)
    m = slice(4, -4)  # crop edges, where the stretch of a patch differs from the whole picture's
    l1 = jnp.mean(jnp.abs(o - y)[:, m, m])
    gx = jnp.abs((o[:, :, 1:] - o[:, :, :-1]) - (y[:, :, 1:] - y[:, :, :-1]))[:, m, m]
    gy = jnp.abs((o[:, 1:] - o[:, :-1]) - (y[:, 1:] - y[:, :-1]))[:, m, m]
    return l1 + 0.5 * (jnp.mean(gx) + jnp.mean(gy))


def main():
    G = load(sys.argv[1])
    steps = int(sys.argv[2]) if len(sys.argv) > 2 else 15000
    out = sys.argv[3] if len(sys.argv) > 3 else "restore_weights.npz"
    ids = list(range(len(G) - max(1, len(G) // 6)))  # hold the last sixth back
    opt = optax.adam(optax.cosine_decay_schedule(2e-3, steps, 0.05))
    p = init(jax.random.PRNGKey(0))
    state = opt.init(p)

    @jax.jit
    def step(p, state, x, y):
        l, g = jax.value_and_grad(loss)(p, x, y)
        u, state = opt.update(g, state, p)
        return optax.apply_updates(p, u), state, l

    t = time.time()
    for s in range(steps):
        x, y = batch(G, ids, 16)
        p, state, l = step(p, state, x, y)
        if s % 500 == 0:
            print(s, float(l), "%.0fs" % (time.time() - t), flush=True)
    np.savez(out, **{k: np.asarray(v, np.float32) for k, v in p.items()})
    print("saved", out)


if __name__ == "__main__":
    main()
