"""Create a new VantFS v5 or v6 volume without opening existing files for writing."""
import argparse
import os
import struct
import zlib


def empty_root(sectors, version=5):
    limit = {5: 2097152, 6: 16777216}[version]
    if not 8 <= sectors <= limit:
        raise ValueError(f"VantFS v{version} needs 8..{limit} sectors")
    root = bytearray(512)
    struct.pack_into("<4sIII", root, 0, f"VFS{version}".encode(), 0, 0, sectors)
    struct.pack_into("<I", root, 4, zlib.crc32(root))
    return root


def format_disk(path, sectors, version=5):
    root = empty_root(sectors, version)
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
    parser.add_argument("--version", type=int, choices=(5, 6), default=5)
    args = parser.parse_args()
    format_disk(args.path, args.sectors, args.version)
