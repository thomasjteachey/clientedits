"""Create Centurion's stone Wall of Faith and continuous Tidal Wave variants."""

from argparse import ArgumentParser
from math import dist
from pathlib import Path
import struct
import sys


WALL = r"World\EXPANSION01\DOODADS\GENERIC\DRAENEI\Wall\Draenei_AncientWall01"
COLLISION = r"World\GENERIC\QuilBoar\ActiveDoodads\Doors\RazorfenForceField01"
WAVE = r"Spells\Missile_Wave_Water"
CLIENT_DIR = Path("World/Custom/Centurion")


def array(data, offset):
    return struct.unpack_from("<2I", data, offset)


def make_wall(source, stock_skin, collision):
    model = bytearray(source)
    skin = bytearray(stock_skin)
    assert model[:8] == b"MD20\x08\x01\x00\x00" and skin[:4] == b"SKIN"
    assert array(model, 0x2c)[0] == 1 and array(model, 0x1c)[0] == 1

    collision_lower, collision_upper = (struct.unpack_from("<3f", collision, i) for i in (0xbc, 0xc8))
    # Match the existing collision width and base thickness. A low crest keeps
    # the 12-yard span visually distinct from a gate and clear above the ground.
    lower = (*collision_lower[:2], -0.35)
    upper = (*collision_upper[:2], 4.0)
    old_lower, old_upper = (struct.unpack_from("<3f", model, i) for i in (0xa0, 0xac))
    scale = tuple((b - a) / (d - c) for a, b, c, d in zip(lower, upper, old_lower, old_upper))

    def fit(point):
        return tuple(origin + (v - old) * factor for v, origin, old, factor in zip(point, lower, old_lower, scale))

    vertex_count, vertices = array(model, 0x3c)
    for i in range(vertex_count):
        offset = vertices + 48 * i
        struct.pack_into("<3f", model, offset, *fit(struct.unpack_from("<3f", model, offset)))
        normal = tuple(n / factor for n, factor in zip(struct.unpack_from("<3f", model, offset + 20), scale))
        length = dist(normal, (0, 0, 0))
        if length:
            struct.pack_into("<3f", model, offset + 20, *(n / length for n in normal))

    radius = dist(lower, upper) / 2
    struct.pack_into("<7f", model, 0xa0, *lower, *upper, radius)
    _, sequence = array(model, 0x1c)
    struct.pack_into("<7f", model, sequence + 32, *lower, *upper, radius)
    _, bone = array(model, 0x2c)
    struct.pack_into("<3f", model, bone + 76, *fit(struct.unpack_from("<3f", model, bone + 76)))

    section_count, sections = array(skin, 0x1c)
    for i in range(section_count):
        centers = sections + 48 * i + 20
        for center in (centers, centers + 12):
            struct.pack_into("<3f", skin, center, *fit(struct.unpack_from("<3f", skin, center)))
        struct.pack_into("<f", skin, centers + 24, radius)

    # Keep the original opaque material, texture, batches, and index buffers.
    # The separate collision mesh remains identical to the installed server model.
    model[0xbc:0xd8] = collision[0xbc:0xd8]
    for header, stride in ((0xd8, 2), (0xe0, 12), (0xe8, 12)):
        count, offset = array(collision, header)
        struct.pack_into("<2I", model, header, count, len(model))
        model.extend(collision[offset:offset + count * stride])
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

    output = args.out / CLIENT_DIR
    output.mkdir(parents=True, exist_ok=True)
    common = MPQ(str(args.data / "common-2.MPQ"))
    expansion = MPQ(str(args.data / "expansion.MPQ"))
    patch = MPQ(str(args.data / "patch-2.MPQ"))
    model, skin = make_wall(expansion.extract(WALL + ".m2"), expansion.extract(WALL + "00.skin"),
                            common.extract(COLLISION + ".m2"))
    (output / "WallOfFaith.m2").write_bytes(model)
    (output / "WallOfFaith00.skin").write_bytes(skin)
    (output / "TidalWave.m2").write_bytes(sustain_wave(patch.extract(WAVE + ".m2")))
    (output / "TidalWave00.skin").write_bytes(patch.extract(WAVE + "00.skin"))


if __name__ == "__main__":
    main()
