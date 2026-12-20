"""Camera-view sim of water_shaders.hlsl PS_Water (waves, Fresnel, glint, fog) with real mip filtering.
Usage: python water_view_sim.py out.png water_view_sim_modes.json  (one row per mode; last mode = 1.00126 settings)
Variants: 'live' (a415afa), 'lean' (slope moments widen the glint), 'lean_aniso' (+8x aniso)."""
import numpy as np, sys
from PIL import Image

def lcg(seed):
    s = [seed]
    def r():
        s[0] = (s[0] * 1664525 + 1013904223) & 0xFFFFFFFF
        return (s[0] >> 8) / 16777216.0
    return r

def make_old(N=128):
    r = lcg(12345); W = []
    for i in range(14):
        kx = int(r() * 9) - 4; ky = int(r() * 9) - 4
        if not kx and not ky: kx = 1 + i % 3
        k = np.hypot(kx, ky); W.append((kx, ky, 1 / (k * k + 0.5), r() * 6.2831853))
    F = []
    for i in range(10):
        kx = int(r() * 17) - 8; ky = int(r() * 17) - 8
        if not kx and not ky: ky = 3
        F.append((kx, ky, r() * 6.2831853))
    u, v = np.meshgrid(np.arange(N) * 6.2831853 / N, np.arange(N) * 6.2831853 / N)
    ax = np.zeros((N, N)); ay = np.zeros((N, N)); fv = np.zeros((N, N))
    for kx, ky, am, ph in W:
        c = np.cos(kx * u + ky * v + ph) * am; ax += c * kx; ay += c * ky
    for kx, ky, ph in F: fv += np.sin(kx * u + ky * v + ph)
    m = max(abs(ax).max(), abs(ay).max())
    lv = [np.stack([ax / m, ay / m, (fv - fv.min()) / (fv.max() - fv.min()), (ax**2 + ay**2) / m**2], -1)]
    while lv[-1].shape[0] > 1:
        a = lv[-1]; lv.append((a[0::2, 0::2] + a[1::2, 0::2] + a[0::2, 1::2] + a[1::2, 1::2]) / 4)
    return lv

def make(N=256, kmax=9.0, nw=36):
    r = lcg(12345)
    W = []
    for i in range(nw):
        a = r() * 6.2831853; km = 1.5 * (kmax / 1.5) ** r()
        kx = int(np.floor(km * np.cos(a) + 0.5)); ky = int(np.floor(km * np.sin(a) + 0.5))
        if not kx and not ky: kx = 2
        k = np.hypot(kx, ky)
        W.append((kx, ky, 1 / (k * k + 0.5), r() * 6.2831853))
    F = []
    for i in range(12):
        kx = int(r() * 17) - 8; ky = int(r() * 17) - 8
        if not kx and not ky: ky = 3
        F.append((kx, ky, r() * 6.2831853))
    u, v = np.meshgrid(np.arange(N) * 6.2831853 / N, np.arange(N) * 6.2831853 / N)
    ax = np.zeros((N, N)); ay = np.zeros((N, N)); fv = np.zeros((N, N))
    for kx, ky, am, ph in W:
        c = np.cos(kx * u + ky * v + ph) * am; ax += c * kx; ay += c * ky
    for kx, ky, ph in F:
        fv += np.sin(kx * u + ky * v + ph)
    m = min(max(abs(ax).max(), abs(ay).max()), 3 * np.sqrt((ax**2 + ay**2).mean() / 2))
    sx = np.clip(ax / m, -1, 1); sy = np.clip(ay / m, -1, 1)
    lv = [np.stack([sx, sy, (fv - fv.min()) / (fv.max() - fv.min()), sx * sx + sy * sy], -1)]
    while lv[-1].shape[0] > 1:
        a = lv[-1]; lv.append((a[0::2, 0::2] + a[1::2, 0::2] + a[0::2, 1::2] + a[1::2, 1::2]) / 4)
    return lv

def bil(t, x, y):
    n = t.shape[0]
    x = x - 0.5; y = y - 0.5
    x0 = np.floor(x).astype(int); y0 = np.floor(y).astype(int); fx = (x - x0)[:, None]; fy = (y - y0)[:, None]
    g = lambda a, b: t[b % n, a % n]
    return g(x0, y0) * (1 - fx) * (1 - fy) + g(x0 + 1, y0) * fx * (1 - fy) + g(x0, y0 + 1) * (1 - fx) * fy + g(x0 + 1, y0 + 1) * fx * fy

def sample(lv, uv, dx, dy, aniso):
    """uv, dx, dy in tile units, shape (P,2). Trilinear, optional anisotropic taps."""
    N = lv[0].shape[0]; L = len(lv)
    lx = np.linalg.norm(dx, axis=1) * N; ly = np.linalg.norm(dy, axis=1) * N
    major = np.maximum(lx, ly); minor = np.maximum(np.minimum(lx, ly), 1e-6)
    axis = np.where((lx >= ly)[:, None], dx, dy)
    if aniso > 1:
        ratio = np.minimum(major / minor, aniso); taps = np.ceil(ratio).astype(int)
        lod = np.log2(np.maximum(major / ratio, 1e-6))
    else:
        taps = np.ones(len(uv), int); lod = np.log2(np.maximum(major, 1e-6))
    lod = np.clip(lod, 0, L - 1)
    out = np.zeros((len(uv), 4))
    for T in np.unique(taps):
        sel = taps == T
        acc = np.zeros((sel.sum(), 4))
        for i in range(T):
            off = ((i + 0.5) / T - 0.5) if T > 1 else 0.0
            p = uv[sel] + axis[sel] * off
            l = lod[sel]; l0 = np.floor(l).astype(int); f = (l - l0)[:, None]
            res = np.zeros((sel.sum(), 4))
            for k in np.unique(l0):
                s2 = l0 == k
                n0 = lv[k].shape[0]; a = bil(lv[k], p[s2, 0] * n0, p[s2, 1] * n0)
                k1 = min(k + 1, L - 1); n1 = lv[k1].shape[0]; b = bil(lv[k1], p[s2, 0] * n1, p[s2, 1] * n1)
                res[s2] = a * (1 - f[s2]) + b * f[s2]
            acc += res
        out[sel] = acc / T
    return out

def rot(p, deg):
    c, s = np.cos(np.radians(deg)), np.sin(np.radians(deg))
    return np.stack([p[..., 0] * c + p[..., 1] * s, -p[..., 0] * s + p[..., 1] * c], -1)

def render(mode, W=1032, H=432, camh=40.0, pitch=-24.0, sun_el=40.0, waves=2.0):
    vf = np.radians(54); tf = np.tan(vf / 2); asp = W / H
    xs = (np.arange(W) + 0.5) / W * 2 - 1; ys = 1 - (np.arange(H) + 0.5) / H * 2
    X, Y = np.meshgrid(xs, ys)
    pr = np.radians(pitch)
    fwd = np.array([0, np.cos(pr), np.sin(pr)]); right = np.array([1.0, 0, 0]); up = np.cross(right, fwd)
    d = fwd[None, None] + X[..., None] * tf * asp * right + Y[..., None] * tf * up
    d /= np.linalg.norm(d, axis=-1, keepdims=True)
    hit = d[..., 2] < -1e-4
    t = np.where(hit, -camh / np.minimum(d[..., 2], -1e-4), 0)
    P = d * t[..., None]; P[..., 2] = 0  # world, camera at (0,0,camh)
    dPx = np.gradient(P, axis=1); dPy = np.gradient(P, axis=0)
    dist = t * (d @ fwd)
    idx = np.where(hit & (dist < 3000))
    p = P[idx][:, :2]; gx = dPx[idx][:, :2]; gy = dPy[idx][:, :2]; dd = dist[idx]
    o = mode
    aniso = 1
    lvx = make(kmax=o.get('kmax', 13.5), nw=o.get('nw', 36)) if o.get('tex', 'new') == 'new' else make_old()
    def layer(deg, scale):
        return sample(lvx, rot(p, deg) / scale, rot(gx, deg) / scale, rot(gy, deg) / scale, aniso)
    if o.get('rotate', True):
        wa = layer(23, 14); wb = layer(-61, 5.3); wc = layer(104, 41); wm = layer(0, 211)
    else:
        wa = layer(0, 14); wb = layer(0, 5.3); wc = wa * 0; wm = wa * 0 + 0.5
    r0, r1 = o.get('rough', (0.45, 1.1))
    rough = r0 + r1 * wm[:, 2]
    amp = waves * 1.25 * np.clip(1.4 - dd / 350, 0, 1)
    wA, wB, wC = o.get('w', (0.45, 0.32, 0.4))
    w = [wA * rough * amp, wB * rough * amp, wC * amp]
    slope = wa[:, :2] * w[0][:, None] + wb[:, :2] * w[1][:, None] + wc[:, :2] * w[2][:, None]
    def nrm(sl):
        n = np.concatenate([-sl, np.ones((len(p), 1))], 1); return n / np.linalg.norm(n, axis=1, keepdims=True)
    n = nrm(slope)
    V = -(d[idx]); S = np.array([0.0, np.cos(np.radians(sun_el)), np.sin(np.radians(sun_el))])
    Hh = S + V; Hh /= np.linalg.norm(Hh, axis=1, keepdims=True)
    nh = np.clip((n * Hh).sum(1), 0, 1)
    gl = nh ** 450 * 2.2 * np.clip(rough * 0.9, 0, 1) * o.get('sunw', 0.4)
    nF = nrm(slope * o.get('fsoft', 1.0))
    NdotV = np.clip((nF * V).sum(1), 0, 1); F = 0.02 + 0.98 * (1 - NdotV) ** 5
    body = np.array(o.get('body', (0.05, 0.16, 0.20)))[None] * np.ones((len(p), 1))
    if o.get('shade', False):
        body = body * np.clip(1 + ((n - np.array([0, 0, 1])) @ S) * 0.84, 0, 1)[:, None]
    sky = np.array([0.30, 0.45, 0.46])
    col = body * (1 - 0.9 * F[:, None]) + sky * (0.9 * F[:, None]) + gl[:, None] * np.array([0.8, 0.85, 0.9])
    fog = np.clip((dd - 163) / (359 - 163), 0, 1)[:, None]
    col = col * (1 - fog) + np.array([0.24, 0.36, 0.38]) * fog
    img = np.zeros((H, W, 3)); img[...] = np.array([0.24, 0.36, 0.38])
    img[idx] = np.clip(col, 0, 1)
    return (img * 255).astype(np.uint8)

import json
if __name__ == '__main__':
    out = sys.argv[1]; modes = json.loads(open(sys.argv[2]).read())
    imgs = [render(m) for m in modes]
    gap = np.full((8, imgs[0].shape[1], 3), 255, np.uint8)
    stack = []
    for im in imgs: stack += [im, gap]
    Image.fromarray(np.concatenate(stack[:-1], 0)).save(out)
    print('ok')
