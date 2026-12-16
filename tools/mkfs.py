"""Create a new VantFS v3 volume without opening existing files for writing."""
import argparse
import struct
import zlib


def format_disk(path, sectors):
    if not 8 <= sectors <= 131072:
        raise ValueError("VantFS v3 needs 8..131072 sectors")
    root = bytearray(512)
    struct.pack_into("<4sIII", root, 0, b"VFS3", 0, 0, sectors)
    struct.pack_into("<I", root, 4, zlib.crc32(root))
    with open(path, "xb") as disk:
        disk.truncate(sectors * 512)
        disk.write(root * 2)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("path")
    parser.add_argument("--sectors", type=int, default=8192)
    args = parser.parse_args()
    format_disk(args.path, args.sectors)
