#!/usr/bin/env python3
"""
make_skillshot_arrow.py - draw the skillshot arrow textures for src/skillshot.cpp.

Writes, under clientedits/art/skillshot/ (published into patch-enUS-A at the same
internal path; NOT a loose file - the texture loader did not find a loose copy):
    Interface/SpellShadow/SkillShot-Arrow-Acceptable.blp    (icy blue)
    Interface/SpellShadow/SkillShot-Arrow-Unacceptable.blp  (red: out of range)
and PNG previews when --preview DIR is given. 512x512 DXT5 with a full mip
chain down to 1x1 (levels under 4x4 are one padded DXT block, as Blizzard's are).

Layout contract with src/skillshot_math.h: 512x512, the arrow runs left to right
along v = 0.5, tail at u = kArrowU0 = 0.16, tip at u = kArrowU1 = 0.84, and the
image covers LENGTH / 0.68 yards. Everything outside the arrow is alpha 0.

The shape follows Snowball (spell_mage.cpp npc_mage_snowball): the pickup
radius is 1.85 * scale + 1 yd, scale 0.5 at the start and 0.95 after 30 yd with
nothing picked up, so the band widens from ~1.9 to ~2.8 yd half-width. The tail
is round (the ball), the head is a wide chevron where the ball crashes.
"""
import argparse
import os
import sys

from PIL import Image, ImageDraw, ImageFilter

sys.path.insert(0, r"C:\Projects\Gamedev\wow\tools\recolor")
import blp  # noqa: E402

SIZE = 512
SS = 4                      # supersampling for clean edges
U0, U1 = 0.16, 0.84
LENGTH = 30.0               # yards, = [SkillShot] Spells 81600:30
PX_PER_YD = (U1 - U0) * SIZE / LENGTH

HW_TAIL = 1.9               # half-widths in yards
HW_NECK = 2.6
HW_HEAD = 4.0
HEAD_LEN = 4.5              # yards from the head's base to the tip

COLORS = {
    # fill RGB, edge RGB
    "Acceptable":   ((120, 200, 255), (225, 248, 255)),
    "Unacceptable": ((255, 70, 50),   (255, 190, 170)),
}


def outline(scale):
    """Arrow polygon (and the tail circle) in pixel coords at `scale`."""
    s = scale
    y = SIZE / 2 * s
    x0 = U0 * SIZE * s
    x1 = U1 * SIZE * s
    xn = x1 - HEAD_LEN * PX_PER_YD * s
    t, n, h = (v * PX_PER_YD * s for v in (HW_TAIL, HW_NECK, HW_HEAD))
    # The round tail ENDS at u0 (the caster), it does not stick out behind it:
    # the decal box only reaches ~0.52 * LENGTH from the arrow's midpoint.
    xt = x0 + t
    poly = [(xt, y - t), (xn, y - n), (xn, y - h), (x1, y),
            (xn, y + h), (xn, y + n), (xt, y + t)]
    return poly, (xt, y, t)


def mask(scale, inset=0.0):
    """Filled arrow mask, optionally shrunk by `inset` pixels (at 1x)."""
    m = Image.new("L", (SIZE * scale, SIZE * scale), 0)
    d = ImageDraw.Draw(m)
    poly, (cx, cy, r) = outline(scale)
    d.polygon(poly, fill=255)
    d.ellipse((cx - r, cy - r, cx + r, cy + r), fill=255)
    if inset > 0:
        k = int(inset * scale) * 2 + 1
        m = m.filter(ImageFilter.MinFilter(k))
    return m


def draw(fill_rgb, edge_rgb):
    S = SIZE * SS
    full = mask(SS)
    inner = mask(SS, inset=4.0)

    # fill: alpha ramps up toward the tip, so the direction reads at a glance
    ramp = Image.new("L", (S, S), 0)
    rd = ImageDraw.Draw(ramp)
    x0, x1 = int(U0 * S), int(U1 * S)
    for x in range(S):
        f = min(max((x - x0) / max(1, x1 - x0), 0.0), 1.0)
        rd.line([(x, 0), (x, S)], fill=int(70 + 80 * f))

    # three faint chevrons in the band, pointing at the tip
    chev = Image.new("L", (S, S), 0)
    cd = ImageDraw.Draw(chev)
    y = S / 2
    for k in range(3):
        xc = (U0 + (U1 - U0) * (0.30 + 0.17 * k)) * S
        w = 1.6 * PX_PER_YD * SS
        cd.line([(xc - w, y - 1.6 * w), (xc, y), (xc - w, y + 1.6 * w)],
                fill=90, width=int(3 * SS), joint="curve")

    fill_a = Image.composite(ramp, Image.new("L", (S, S), 0), inner)
    chev_a = Image.composite(chev, Image.new("L", (S, S), 0), inner)
    edge_a = Image.composite(Image.new("L", (S, S), 235), Image.new("L", (S, S), 0), full)
    edge_a = Image.composite(Image.new("L", (S, S), 0), edge_a, inner)

    def layer(rgb, a):
        im = Image.new("RGBA", (S, S), rgb + (0,))
        im.putalpha(a)
        return im

    out = Image.new("RGBA", (S, S), fill_rgb + (0,))
    out = Image.alpha_composite(out, layer(fill_rgb, fill_a))
    out = Image.alpha_composite(out, layer(edge_rgb, chev_a))
    out = Image.alpha_composite(out, layer(edge_rgb, edge_a))
    out = out.resize((SIZE, SIZE), Image.LANCZOS)

    # transparent texels keep the fill colour, so mip/bilinear edges don't go dark
    px = out.load()
    for yy in range(SIZE):
        for xx in range(SIZE):
            r, g, b, a = px[xx, yy]
            if a == 0:
                px[xx, yy] = fill_rgb + (0,)
    return out


def write_dxt5_full(im):
    """blp.write_dxt stops at 4x4; add the 2x2 and 1x1 levels as padded blocks."""
    import io
    import struct
    data = bytearray(blp.write_dxt(im, blp.DXT5))
    offs = list(struct.unpack_from("<16I", data, 20))
    sizes = list(struct.unpack_from("<16I", data, 84))
    level, w = 0, im.width
    while level < 16 and sizes[level]:
        level, w = level + 1, max(1, w // 2)
    while w >= 1 and level < 16:
        small = im.resize((w, w), Image.LANCZOS).resize((4, 4), Image.NEAREST)
        buf = io.BytesIO()
        small.save(buf, format="DDS", pixel_format="DXT5")
        block = buf.getvalue()[128:]
        offs[level], sizes[level] = len(data), len(block)
        data += block
        if w == 1:
            break
        level, w = level + 1, w // 2
    struct.pack_into("<16I", data, 20, *offs)
    struct.pack_into("<16I", data, 84, *sizes)
    return bytes(data)


def main():
    ap = argparse.ArgumentParser()
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    ap.add_argument("--out", default=os.path.join(root, "art", "skillshot"))
    ap.add_argument("--preview", help="also write PNGs here")
    a = ap.parse_args()

    dest = os.path.join(a.out, "Interface", "SpellShadow")
    os.makedirs(dest, exist_ok=True)
    for name, (fill_rgb, edge_rgb) in COLORS.items():
        im = draw(fill_rgb, edge_rgb)
        path = os.path.join(dest, "SkillShot-Arrow-%s.blp" % name)
        data = write_dxt5_full(im)
        with open(path, "wb") as f:
            f.write(data)
        back = blp.Blp(data)
        print("%s  %d bytes  %r" % (path, len(data), back))
        if a.preview:
            os.makedirs(a.preview, exist_ok=True)
            im.save(os.path.join(a.preview, "SkillShot-Arrow-%s.png" % name))


if __name__ == "__main__":
    main()
