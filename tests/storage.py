"""Build the native storage tests separately from the RV64 kernel."""
import os
import pathlib
import subprocess
import sys
import tempfile
import struct
import zlib

root = pathlib.Path(__file__).resolve().parents[1]
sys.path.insert(0, str(root/"tools"))
from fsck import default_attrs, rebuild, validate


def check_parents():
    def directory(parent):
        return parent, 2, b"d", b"", default_attrs(2)

    validate({i: directory(i-1) for i in range(2200, 0, -1)})
    for nodes in ({1: directory(2), 2: directory(1)}, {1: directory(2)},
                  {1: (0, 1, b"f", b"", default_attrs(1)), 2: directory(1)}):
        try:
            validate(nodes)
        except ValueError as error:
            assert "ancestry" in str(error)
        else:
            raise AssertionError("invalid ancestry accepted")


def large_fixture(path):
    # Store only the populated prefix of an 8 GiB device. The native
    # backend maps its last sector to a separate buffer.
    nodes = {1: (0, 1, b"large", b"A"*(62 << 20), default_attrs(1)),
             2: (0, 1, b"edge", b"end", default_attrs(1))}
    data, size = rebuild(nodes, 8 << 30, 6)
    group = struct.unpack_from("<I", data, 32)[0]*512
    inode = struct.unpack_from("<I", data, group+24)[0]*512
    struct.pack_into("<I", data, group+24, size//512-1)
    struct.pack_into("<I", data, 36, zlib.crc32(data[group:group+512]))
    struct.pack_into("<I", data, 4, 0)
    struct.pack_into("<I", data, 4, zlib.crc32(data[:512]))
    data[512:1024] = data[:512]
    with path.open("xb") as out:
        out.write(data[inode:inode+512])
        out.write(data)


def maximum_file(path):
    # All data sectors have distinct addresses but the same contents.
    # Generate only the three index levels and the directory metadata.
    image = bytearray(1024)

    def push(payload):
        sector = payload.ljust(512, b"\0")
        ref = struct.pack("<II", len(image)//512, zlib.crc32(sector))
        image.extend(sector)
        return ref

    crc = zlib.crc32(bytes(512))
    refs = bytearray()
    for block in range(65536, 65536+(1 << 21), 64):
        refs.extend(push(b"".join(struct.pack("<II", block+i, crc) for i in range(64))))
    for _ in range(2):
        refs = b"".join(push(refs[i:i+512]) for i in range(0, len(refs), 512))
    inode = push(struct.pack("<224s4I2QII", b"max", *default_attrs(1), 1 << 30, 0) + refs)
    group = push(struct.pack("<HHI", 0, 1, zlib.crc32(b"max")) + inode)
    root = bytearray(struct.pack("<4sIII16x", b"VFS6", 0, 1, 1 << 24) + group + bytes(472))
    struct.pack_into("<I", root, 4, zlib.crc32(root))
    image[:1024] = root*2
    assert len(image) < 65536*512
    path.write_bytes(image)


check_parents()
with tempfile.TemporaryDirectory() as tmp:
    exe = pathlib.Path(tmp)/"storage.exe"
    disk = pathlib.Path(tmp)/"empty.img"
    subprocess.run([sys.executable, root/"tools/mkfs.py", disk], check=True)
    subprocess.run([os.environ.get("HOSTCC", "gcc"), "-std=c11", "-O2",
                    "-DVANTFS_TEST", "-ffreestanding", "-Wall", "-Wextra", "-Werror", "-Iinclude", "tests/storage.c",
                    "fs/vantfs.c", "fs/vfs.c", "fs/partition.c", "lib/string.c", "-o", exe], cwd=root, check=True)
    large = pathlib.Path(tmp)/"prefix.bin"
    large_fixture(large)
    maximum = pathlib.Path(tmp)/"maximum.bin"
    maximum_file(maximum)
    subprocess.run([exe, disk, large, maximum], check=True)
