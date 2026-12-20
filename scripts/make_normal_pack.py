#!/usr/bin/env python3
"""Build the normal-map pack: <texture>_n.blp for every terrain tileset texture.

usage: make_normal_pack.py [--data <client Data dir>] [--out <dir>] [--max-size 256] [--limit N] [--only <substr>]

normalmaps.cpp loads <texture>_n.blp for a texture when the game files have one
(else it makes a map from the texture on the GPU, at load). This makes those
files offline, from the textures the client really loads (the base MPQs and
every mandatory patch; the optional art packs - HD Textures, Alt World, the HD
packs - are left out), better than the in-game generator can afford:

  * height = log luma, with the large-scale light baked into the art taken out
    (a wide periodic blur subtracted: a painted shadow is not a dent);
  * slopes from three scales (1, 2 and 4 texels) mixed, so both fine grain
    and the broad shapes of stones and planks show;
  * gloss from the texture's own specular mask (Foo_s.blp's alpha, which the
    client uses for terrain specular) where there is one, else from local
    contrast as in game;
  * the tiles wrap, so every filter is periodic (no seams).

Each file: BLP2 DXT5 at most --max-size texels on a side (made at the texture's
own size, then filtered down: a 512 texture gets a 256 map), full mip chain, R/G = the normal's x (toward +u) / y
(toward +v), B = 1, A = gloss; then a 24-byte trailer normalmaps.cpp checks to
skip a map whose diffuse an art pack replaced (see MatchesDiffuse there).

Output: <out>/maps/... (the files), <out>/patch-P.MPQ (StormLib, zlib), and
<out>/normal-maps.zip (the launcher pack: patch-P.MPQ at its root, extracted into
Data).

Needs numpy, Pillow (DXT5 writing), tools/worldterrain/mpqx.py,
tools/recolor/blp.py and tools/WDBX/x64/StormLib.dll from the wow tools folder.
"""
import argparse
import ctypes
import os
import re
import struct
import sys
import time
import zipfile
import zlib

import numpy as np
from PIL import Image

WOW = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..'))
TOOLS = os.path.join(WOW, 'tools')
sys.path.insert(0, os.path.join(TOOLS, 'worldterrain'))
sys.path.insert(0, os.path.join(TOOLS, 'recolor'))
from mpqx import MPQX          # noqa: E402
import blp as blplib           # noqa: E402

OPTIONAL = set('FGHLTUY')      # launcher optional packs: never the base of a map
STRENGTH = 1.5                 # as [Materials] GenStrength: slope per unit of log luma, per texel
SCALES = ((1.0, 0.5), (2.0, 0.3), (4.0, 0.2))   # (blur sigma in texels, weight)


def load_order(data):
    """The client's MPQs, lowest priority first (base, then patch, patch-2.., patch-A..)."""
    base = [n for n in ('common.MPQ', 'common-2.MPQ', 'expansion.MPQ', 'lichking.MPQ', 'patch.MPQ')
            if os.path.exists(os.path.join(data, n))]
    patches = []
    for n in os.listdir(data):
        m = re.fullmatch(r'patch-([0-9A-Z])\.MPQ', n, re.I)
        if m and m.group(1).upper() not in OPTIONAL:
            patches.append((m.group(1).upper(), n))
    patches.sort(key=lambda p: (not p[0].isdigit(), p[0]))
    return base + [n for _, n in patches]


class Files:
    def __init__(self, data):
        self.order = []
        for n in load_order(data):
            try:
                self.order.append((n, MPQX(os.path.join(data, n))))
            except Exception as e:
                print('skip %s: %s' % (n, e))

    def names(self, prefix):
        out = {}
        for n, m in self.order:
            try:
                for f in m.listfile():
                    if f.lower().startswith(prefix):
                        out.setdefault(f.lower(), f)
            except Exception:
                pass
        return out

    def read(self, name):
        for n, m in reversed(self.order):
            try:
                if m.find(name) is not None:
                    return m.read(name)
            except Exception:
                continue
        return None


def periodic_blur(a, sigma):
    """Gaussian blur with wrap-around (the textures tile), through the FFT."""
    h, w = a.shape
    fy = np.fft.fftfreq(h)[:, None]
    fx = np.fft.fftfreq(w)[None, :]
    g = np.exp(-2.0 * (np.pi ** 2) * (sigma ** 2) * (fx ** 2 + fy ** 2))
    return np.real(np.fft.ifft2(np.fft.fft2(a) * g))


def make_map(rgba, spec):
    """RGBA uint8 normal map (R/G normal, B 255, A gloss) from a diffuse (and its _s alpha)."""
    rgb = rgba[..., :3].astype(np.float64) / 255.0
    lum = rgb @ np.array([0.299, 0.587, 0.114])
    hgt = np.log(lum + 0.02)
    h, w = hgt.shape
    hgt = hgt - periodic_blur(hgt, max(h, w) / 8.0)        # the painted light, out
    gx = np.zeros_like(hgt)
    gy = np.zeros_like(hgt)
    for sigma, weight in SCALES:
        hs = periodic_blur(hgt, sigma) if sigma > 1.0 else hgt
        gx += weight * (np.roll(hs, -1, axis=1) - np.roll(hs, 1, axis=1)) * 0.5
        gy += weight * (np.roll(hs, -1, axis=0) - np.roll(hs, 1, axis=0)) * 0.5
    sx, sy = gx * STRENGTH, gy * STRENGTH
    inv = 1.0 / np.sqrt(sx * sx + sy * sy + 1.0)
    nx, ny = -sx * inv, -sy * inv
    if spec is not None:
        gloss = 0.35 + 0.6 * spec.astype(np.float64) / 255.0
    else:
        mean = periodic_blur(hgt, 1.0)
        var = np.maximum(periodic_blur(hgt * hgt, 1.0) - mean * mean, 0.0)
        gloss = 1.0 - np.clip(np.sqrt(var) * 6.0, 0.0, 1.0)
    out = np.empty((h, w, 4), np.uint8)
    out[..., 0] = np.clip(np.round((nx * 0.5 + 0.5) * 255.0), 0, 255)
    out[..., 1] = np.clip(np.round((ny * 0.5 + 0.5) * 255.0), 0, 255)
    out[..., 2] = 255
    out[..., 3] = np.clip(np.round(gloss * 255.0), 0, 255)
    return out


def check_level(b):
    """(level, w, h): the mip normalmaps.cpp compares - the first no larger than 16 x 16, else the last."""
    lv = 0
    while lv + 1 < 16 and b.mipSizes[lv + 1] and (max(1, b.width >> lv) > 16 or max(1, b.height >> lv) > 16):
        lv += 1
    return lv, max(1, b.width >> lv), max(1, b.height >> lv)


def block_crc(b, lv, lw, lh):
    """CRC-32 of a DXT level's blocks, as the D3D texture holds them; 0 for other formats."""
    if b.compression != blplib.COMP_DXT:
        return 0
    bb = 8 if b.alphaType == blplib.DXT1 else 16
    n = ((lw + 3) // 4) * ((lh + 3) // 4) * bb
    off = b.mipOffsets[lv]
    chunk = b.data[off:off + n]
    return zlib.crc32(chunk) & 0xFFFFFFFF if len(chunk) == n else 0


def stormlib():
    dll = ctypes.WinDLL(os.path.join(TOOLS, 'WDBX', 'x64', 'StormLib.dll'))
    dll.SFileCreateArchive.argtypes = [ctypes.c_wchar_p, ctypes.c_uint, ctypes.c_uint, ctypes.POINTER(ctypes.c_void_p)]
    dll.SFileAddFileEx.argtypes = [ctypes.c_void_p, ctypes.c_wchar_p, ctypes.c_char_p, ctypes.c_uint, ctypes.c_uint,
                                   ctypes.c_uint]
    dll.SFileCloseArchive.argtypes = [ctypes.c_void_p]
    dll.SFileCreateArchive.restype = dll.SFileAddFileEx.restype = dll.SFileCloseArchive.restype = ctypes.c_bool
    return dll


def build_mpq(path, files):
    """files: [(archived name, local path)] -> an MPQ v1 with a listfile, zlib-compressed."""
    MPQ_CREATE_LISTFILE, MPQ_CREATE_ARCHIVE_V1 = 0x00100000, 0x00000000
    MPQ_FILE_COMPRESS, MPQ_FILE_REPLACEEXISTING = 0x00000200, 0x80000000
    MPQ_COMPRESSION_ZLIB, MPQ_COMPRESSION_NEXT_SAME = 0x02, 0xFFFFFFFF
    if os.path.exists(path):
        os.remove(path)
    dll = stormlib()
    h = ctypes.c_void_p()
    count = 1
    while count < len(files) + 16:
        count *= 2
    if not dll.SFileCreateArchive(path, MPQ_CREATE_LISTFILE | MPQ_CREATE_ARCHIVE_V1, count, ctypes.byref(h)):
        raise RuntimeError('SFileCreateArchive failed (%d)' % ctypes.GetLastError())
    try:
        for name, local in files:
            if not dll.SFileAddFileEx(h, local, name.encode('ascii'), MPQ_FILE_COMPRESS | MPQ_FILE_REPLACEEXISTING,
                                      MPQ_COMPRESSION_ZLIB, MPQ_COMPRESSION_NEXT_SAME):
                raise RuntimeError('SFileAddFileEx %s failed (%d)' % (name, ctypes.GetLastError()))
    finally:
        dll.SFileCloseArchive(h)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--data', default=os.path.join(WOW, 'clients', 'centurion', 'Data'))
    ap.add_argument('--out', default=os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'out',
                                                  'normalpack'))
    ap.add_argument('--max-size', type=int, default=256)
    ap.add_argument('--limit', type=int, default=0)
    ap.add_argument('--only', default='')
    a = ap.parse_args()
    out = os.path.abspath(a.out)
    os.makedirs(os.path.join(out, 'maps'), exist_ok=True)
    files = Files(a.data)
    print('archives: %s' % ', '.join(n for n, _ in files.order))
    names = files.names('tileset\\')
    diffuse = sorted(k for k in names if k.endswith('.blp') and not re.search(r'_(s|h|n)\.blp$', k))
    if a.only:
        diffuse = [k for k in diffuse if a.only.lower() in k]
    if a.limit:
        diffuse = diffuse[:a.limit]
    print('%d tileset textures' % len(diffuse))
    made, skipped, t0 = [], 0, time.time()
    for i, key in enumerate(diffuse):
        name = names[key]
        data = files.read(name)
        if not data or data[:4] != b'BLP2':
            skipped += 1
            continue
        try:
            b = blplib.Blp(data)
            rgba = np.asarray(b.image(0).convert('RGBA'))
            spec_name = name[:-4] + '_s.blp'
            sdata = files.read(spec_name) if spec_name.lower() in names else None
            sb = blplib.Blp(sdata) if sdata and sdata[:4] == b'BLP2' else None
            spec = None
            if sb is not None and (sb.width, sb.height) == (b.width, b.height):
                spec = np.asarray(sb.image(0).convert('RGBA'))[..., 3]
            im = Image.fromarray(make_map(rgba, spec), 'RGBA')
            while max(im.size) > a.max_size and min(im.size) >= 8:
                im = im.resize((im.width // 2, im.height // 2), Image.BOX)
            body = blplib.write_dxt(im, blplib.DXT5)
            lv, lw, lh = check_level(b)
            c0 = block_crc(b, lv, lw, lh)
            c1 = 0
            if sb is not None and (sb.width, sb.height) == (b.width, b.height):
                slv, slw, slh = check_level(sb)
                if (slw, slh) == (lw, lh):
                    c1 = block_crc(sb, slv, lw, lh)
            trailer = b'CNM1' + struct.pack('<HHHHII', b.width, b.height, lw, lh, c0, c1)
        except Exception as e:
            print('  %s: %s' % (name, e))
            skipped += 1
            continue
        mname = name[:-4] + '_n.blp'
        local = os.path.join(out, 'maps', *mname.split('\\'))
        os.makedirs(os.path.dirname(local), exist_ok=True)
        with open(local, 'wb') as f:
            f.write(body + trailer)
        made.append((mname, local))
        if (i + 1) % 100 == 0:
            print('  %d / %d (%.0f s)' % (i + 1, len(diffuse), time.time() - t0))
    print('made %d maps, skipped %d, %.0f s' % (len(made), skipped, time.time() - t0))
    mpq = os.path.join(out, 'patch-P.MPQ')
    build_mpq(mpq, made)
    zpath = os.path.join(out, 'normal-maps.zip')
    with zipfile.ZipFile(zpath, 'w', zipfile.ZIP_DEFLATED) as z:
        z.write(mpq, 'patch-P.MPQ')
    print('%s: %.1f MB; %s: %.1f MB' % (mpq, os.path.getsize(mpq) / 1e6, zpath, os.path.getsize(zpath) / 1e6))


if __name__ == '__main__':
    main()
