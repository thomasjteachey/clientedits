"""Create Centurion's Wall of Faith and continuous Tidal Wave model variants."""

from argparse import ArgumentParser
from io import BytesIO
from math import dist, exp, sin, tau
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


def curtain_texture():
    """Write the gold curtain as a mipmapped DXT5 texture."""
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
                opacity = min(0.98, 0.59 + 0.12 * folds + 0.42 * light)
                color = (255, int(160 + 80 * light), int(55 + 145 * light))
                pixels.append((*color, int(255 * edge * opacity)))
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


def make_wall(source, stock_skin):
    model = bytearray(source)
    assert model[:8] == b"MD20\x08\x01\x00\x00"
    assert stock_skin[:4] == b"SKIN"
    collision_count, collision_offset = array(model, 0xe0)
    assert collision_count == 8
    collision = list(struct.iter_unpack("<3f", model[collision_offset:collision_offset + collision_count * 12]))
    lower = tuple(map(min, zip(*collision)))
    upper = tuple(map(max, zip(*collision)))
    x0, y0, z0 = lower
    x1, y1, z1 = upper

    # A closed slab shows its gold ends and top even when the broad faces are edge-on.
    # Use the collision extents and a single static bone for every face.
    faces = (
        ((1, 0, 0), ((x1, y0, z0), (x1, y1, z0), (x1, y1, z1), (x1, y0, z1))),
        ((-1, 0, 0), ((x0, y1, z0), (x0, y0, z0), (x0, y0, z1), (x0, y1, z1))),
        ((0, 1, 0), ((x1, y1, z0), (x0, y1, z0), (x0, y1, z1), (x1, y1, z1))),
        ((0, -1, 0), ((x0, y0, z0), (x1, y0, z0), (x1, y0, z1), (x0, y0, z1))),
        ((0, 0, 1), ((x0, y0, z1), (x1, y0, z1), (x1, y1, z1), (x0, y1, z1))),
        ((0, 0, -1), ((x0, y1, z0), (x1, y1, z0), (x1, y0, z0), (x0, y0, z0))),
    )
    _, bone_lookup = array(model, 0x78)
    static_bone_combo = 2
    static_bone = 3
    assert struct.unpack_from("<H", model, bone_lookup + static_bone_combo * 2)[0] == static_bone
    vertex_count, vertices = array(model, 0x3c)
    assert vertex_count >= 4 * len(faces)
    indices = []
    for i, (normal, corners) in enumerate(faces):
        base = 4 * i
        for j, (point, uv) in enumerate(zip(corners, ((0, 1), (1, 1), (1, 0), (0, 0)))):
            struct.pack_into("<3f8B3f4f", model, vertices + 48 * (base + j),
                             *point, 255, 0, 0, 0, static_bone, 0, 0, 0, *normal, *uv, 0, 0)
        indices.extend(base + j for j in (0, 1, 2, 0, 2, 3))
    vertex_count = 4 * len(faces)
    struct.pack_into("<I", model, 0x3c, vertex_count)

    skin = bytearray(stock_skin)
    _, vertex_lookup = array(skin, 0x04)
    _, triangles = array(skin, 0x0c)
    _, bone_indices = array(skin, 0x14)
    _, sections = array(skin, 0x1c)
    for header, count in ((0x04, vertex_count), (0x0c, len(indices)), (0x14, vertex_count),
                          (0x1c, 1), (0x24, 1)):
        struct.pack_into("<I", skin, header, count)
    struct.pack_into(f"<{vertex_count}H", skin, vertex_lookup, *range(vertex_count))
    struct.pack_into(f"<{len(indices)}H", skin, triangles, *indices)
    skin[bone_indices:bone_indices + 4 * vertex_count] = bytes(4 * vertex_count)
    center = tuple((a + b) / 2 for a, b in zip(lower, upper))
    struct.pack_into("<10H7f", skin, sections, 0, 0, 0, vertex_count, 0, len(indices),
                     1, static_bone_combo, 1, static_bone, *center, *center, dist(lower, upper) / 2)

    texture_count, textures = array(model, 0x50)
    assert texture_count == 4
    append_texture(model, textures, CLIENT_DIR + "\\WallOfFaith.blp")
    material_count, materials = array(model, 0x70)
    assert material_count == 3
    struct.pack_into("<HH", model, materials, 0x05, 0)  # unlit, two-sided, opaque
    for header in (0x90, 0x98):  # skip the stock transparency and UV animation
        _, lookup = array(model, header)
        struct.pack_into("<h", model, lookup, -1)
    # Keep the stock collision mesh and remove the quillboar spark emitters.
    struct.pack_into("<2I", model, 0x128, 0, 0)
    return model, skin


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
    model, skin = make_wall(common.extract(WALL + ".m2"), common.extract(WALL + "00.skin"))
    (output / "WallOfFaith.m2").write_bytes(model)
    (output / "WallOfFaith00.skin").write_bytes(skin)
    (output / "WallOfFaith.blp").write_bytes(curtain_texture())
    (output / "TidalWave.m2").write_bytes(sustain_wave(patch.extract(WAVE + ".m2")))
    (output / "TidalWave00.skin").write_bytes(patch.extract(WAVE + "00.skin"))


if __name__ == "__main__":
    main()
