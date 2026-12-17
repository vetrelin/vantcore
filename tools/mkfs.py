"""Create a new VantFS v5 volume without opening existing files for writing."""
import argparse
import os
import struct
import zlib


def empty_root(sectors):
    if not 8 <= sectors <= 2097152:
        raise ValueError("VantFS v5 needs 8..2097152 sectors")
    root = bytearray(512)
    struct.pack_into("<4sIII", root, 0, b"VFS5", 0, 0, sectors)
    struct.pack_into("<I", root, 4, zlib.crc32(root))
    return root


def format_disk(path, sectors):
    root = empty_root(sectors)
    with open(path, "xb") as disk:
        disk.truncate(sectors * 512)
        disk.write(root * 2)
        # Finish allocating the host file before the guest's first flush.
        disk.flush()
        os.fsync(disk.fileno())


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("path")
    parser.add_argument("--sectors", type=int, default=8192)
    args = parser.parse_args()
    format_disk(args.path, args.sectors)
