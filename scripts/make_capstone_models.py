"""Create Centurion's Wall of Faith and continuous Tidal Wave model variants."""

from argparse import ArgumentParser
from io import BytesIO
from math import exp, sin, tau
from pathlib import Path
import struct
import sys

from PIL import Image


WALL = r"WORLD\GENERIC\QUILBOAR\ACTIVEDOODADS\DOORS\RAZORFENFORCEFIELD01"
WAVE = r"Spells\Missile_Wave_Water"
CLIENT_DIR = r"World\Custom\Centurion"


def array(data, offset):
    return struct.unpack_from("<2I", data, offset)


def append_texture(model, record, name):
    name = name.encode("ascii") + b"\0"
    struct.pack_into("<2I", model, record + 8, len(name), len(model))
    model.extend(name)


def curtain_texture(accent=False, blank=False):
    """Write the gold curtain and trim as mipmapped DXT5 textures."""
    size = 128
    data = bytearray(struct.pack("<4sI4B2I", b"BLP2", 1, 2, 8, 7, 1, size, size))
    data.extend(bytes(16 * 4 * 2 + 256 * 4))
    offsets, lengths = [0] * 16, [0] * 16
    for level in range(8):
        width = size >> level
        offsets[level] = len(data)
        pixels = []
        for y in range(width):
            v = (y + 0.5) / width
            for x in range(width):
                u = (x + 0.5) / width
                edge = min(1, 28 * min(u, 1 - u)) * min(1, 22 * min(v, 1 - v))
                rails = exp(-((v - 0.10) / 0.038) ** 2) + exp(-((v - 0.90) / 0.038) ** 2)
                pillars = sum(exp(-((u - line) / 0.032) ** 2) for line in (0.08, 0.29, 0.5, 0.71, 0.92))
                folds = (1 + sin(tau * (7 * u + 0.10 * v))) * 0.5
                light = min(1, 0.85 * rails + 0.7 * pillars)
                opacity = 0.35 * light if accent else min(0.98, 0.59 + 0.12 * folds + 0.42 * light)
                color = (255, int(160 + 80 * light), int(55 + 145 * light))
                pixels.append((*color, 0 if blank else int(255 * edge * opacity)))
        mip = Image.new("RGBA", (width, width))
        mip.putdata(pixels)
        if width < 4:
            mip = mip.resize((4, 4), Image.Resampling.NEAREST)
        stream = BytesIO()
        mip.save(stream, format="DDS", pixel_format="DXT5")
        data.extend(stream.getvalue()[128:])
        lengths[level] = len(data) - offsets[level]
    struct.pack_into("<16I", data, 20, *offsets)
    struct.pack_into("<16I", data, 84, *lengths)
    return data


def paint_wall(source):
    model = bytearray(source)
    assert model[:4] == b"MD20"
    texture_count, textures = array(model, 0x50)
    assert texture_count == 4
    for i, name in enumerate(("WallOfFaith.blp", "WallOfFaithTrim.blp", "WallOfFaithBlank.blp", "WallOfFaithBlank.blp")):
        append_texture(model, textures + i * 16, CLIENT_DIR + "\\" + name)
    material_count, materials = array(model, 0x70)
    assert material_count == 3
    struct.pack_into("<H", model, materials + 2, 2)  # alpha-blend the main gold field against bright terrain
    struct.pack_into("<H", model, materials + 2 * 4 + 2, 2)  # let the blank accent use its alpha

    # Keep the collision mesh and stock skin. Remove the quillboar spark emitters
    # and rotating texture lookup so the gold field stays in the wall's plane.
    transform_count, transforms = array(model, 0x98)
    for i in range(transform_count):
        struct.pack_into("<h", model, transforms + 2 * i, -1)
    struct.pack_into("<2I", model, 0x128, 0, 0)
    return model


def sustain_wave(source):
    model = bytearray(source)
    assert model[:4] == b"MD20"
    count, sequences = array(model, 0x1C)
    assert count == 2
    for i in range(count):
        offset = sequences + 64 * i
        assert struct.unpack_from("<I", model, offset + 4)[0] == 2000
        # Keep the last pose and particle emission for the full ground traverse.
        # The original projectile's two-second animation can reset mid-wave.
        struct.pack_into("<I", model, offset + 4, 12000)
    return model


def main():
    parser = ArgumentParser(description=__doc__)
    parser.add_argument("--data", type=Path, required=True, help="Local 3.3.5 client Data directory")
    parser.add_argument("--mpq-tools", type=Path, required=True, help="Directory containing mpqread.py")
    parser.add_argument("--out", type=Path, required=True, help="Root directory to stage for the client MPQ")
    args = parser.parse_args()
    sys.path.insert(0, str(args.mpq_tools))
    from mpqread import MPQ

    output = args.out / Path(CLIENT_DIR.replace("\\", "/"))
    output.mkdir(parents=True, exist_ok=True)
    common = MPQ(str(args.data / "common-2.MPQ"))
    patch = MPQ(str(args.data / "patch-2.MPQ"))
    (output / "WallOfFaith.m2").write_bytes(paint_wall(common.extract(WALL + ".m2")))
    (output / "WallOfFaith00.skin").write_bytes(common.extract(WALL + "00.skin"))
    (output / "WallOfFaith.blp").write_bytes(curtain_texture())
    (output / "WallOfFaithTrim.blp").write_bytes(curtain_texture(accent=True))
    (output / "WallOfFaithBlank.blp").write_bytes(curtain_texture(blank=True))
    (output / "TidalWave.m2").write_bytes(sustain_wave(patch.extract(WAVE + ".m2")))
    (output / "TidalWave00.skin").write_bytes(patch.extract(WAVE + "00.skin"))


if __name__ == "__main__":
    main()
