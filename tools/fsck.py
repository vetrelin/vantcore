"""Check both VantFS generations and optionally rebuild into a NEW v3 file."""
import argparse
import os
import tempfile
from pathlib import Path
import struct
import sys
from zlib import crc32


def require(condition, reason):
    if not condition:
        raise ValueError(reason)


def validate(nodes):
    names = set()
    for n, (parent, kind, name, data) in nodes.items():
        require(kind in (1, 2) and (kind == 1 or not data), "invalid node")
        require(name not in (b"", b".", b"..") and b"/" not in name
                and all(32 < c < 127 for c in name), "invalid name")
        require((parent, name) not in names, "duplicate name")
        names.add((parent, name))
        seen = {n}
        while parent:
            require(parent not in seen and parent in nodes and nodes[parent][1] == 2,
                    "invalid directory ancestry")
            seen.add(parent)
            parent = nodes[parent][0]


def v1(image, bank):
    catalog = image[bank*4096:bank*4096+4096]
    require(len(catalog) == 4096 and catalog[:4] == b"VFS1", "invalid v1 header")
    check, generation = struct.unpack_from("<II", catalog, 4)
    h = 0
    for byte in catalog[8:]:
        h = ((h ^ byte) * 16777619) & 0xffffffff
    require(h == check, "catalog checksum mismatch")
    nodes, used = {}, set(range(16))
    for n in range(1, 64):
        kind, parent, start, size, name = struct.unpack_from("<4I48s", catalog, n*64)
        if not kind:
            continue
        require(not name[-1] and (not size or start*512+size <= len(image)), "invalid extent")
        for b in range(start, start+(size+511)//512):
            require(b not in used, "overlapping extents")
            used.add(b)
        nodes[n] = parent, kind, name.split(b"\0")[0], image[start*512:start*512+size]
    validate(nodes)
    return generation, nodes


def levels(size):
    if size <= 248:
        return 0
    if size <= 31*512:
        return 1
    if size <= 31*64*512:
        return 2
    return 3


def indexed(image, bank, version):
    root = bytearray(image[bank*512:bank*512+512])
    magic, check, generation, sectors = struct.unpack_from("<4sIII", root)
    root[4:8] = bytes(4)
    require(magic == version and check == crc32(root) and not any(root[16:32])
            and sectors*512 == len(image), "invalid root")
    nodes, used = {}, {0, 1}

    def read(b, checksum):
        require(b < sectors and b not in used, f"invalid or reused sector {b}")
        used.add(b)
        data = image[b*512:b*512+512]
        require(crc32(data) == checksum, f"bad CRC at sector {b}")
        return data

    def walk(refs, length, span):
        for ref in struct.iter_unpack("<II", refs):
            if not length:
                require(ref == (0, 0), "reference beyond EOF")
                continue
            data = read(*ref)
            if span == 512:
                yield data[:length]
            else:
                yield from walk(data, min(length, span), span//64)
            length = max(0, length-span)
        require(not length, "file too large")

    for group, ref in enumerate(struct.iter_unpack("<II", root[32:])):
        if ref == (0, 0):
            continue
        for i, entry in enumerate(struct.iter_unpack("<HHIII", read(*ref))):
            if not any(entry):
                continue
            parent, kind, key, b, crc = entry
            node = read(b, crc)
            name = bytes(node[:256]).split(b"\0")[0]
            size, flags = struct.unpack_from("<II", node, 256)
            require(not flags and not node[255] and crc32(name) == key, "invalid inode")
            depth = 3 if version == b"VFS2" else levels(size)
            if depth:
                data = b"".join(walk(node[264:], size, 512*64**(depth-1)))
            else:
                require(not any(node[264+size:]), "nonzero inline padding")
                data = node[264:264+size]
            nodes[group*32+i+1] = parent, kind, name, data
    validate(nodes)
    return generation, nodes


def v2(image, bank):
    return indexed(image, bank, b"VFS2")


def v3(image, bank):
    return indexed(image, bank, b"VFS3")


def rebuild(nodes, size):
    image = bytearray(1024)
    groups = {}

    def add(payload):
        sector = payload.ljust(512, b"\0")
        ref = struct.pack("<II", len(image)//512, crc32(sector))
        image.extend(sector)
        return ref

    for n, (parent, kind, name, data) in nodes.items():
        group, index = divmod(n-1, 32)
        table = groups.setdefault(group, bytearray(512))
        refs = data
        require(len(data) <= 31*64*64*512, "file too large for v3")
        for _ in range(levels(len(data))):
            refs = b"".join(add(refs[i:i+512]) for i in range(0, len(refs), 512))
        inode = add(struct.pack("<256sII", name, len(data), 0) + refs)
        struct.pack_into("<HHI8s", table, index*16, parent, kind, crc32(name), inode)
    root = bytearray(512)
    for group, table in groups.items():
        root[32+group*8:40+group*8] = add(table)
    size = max(size, len(image)+512)
    require(size <= 64*1024*1024, "rebuilt image too large")
    struct.pack_into("<4sIII", root, 0, b"VFS3", 0, 0, size//512)
    struct.pack_into("<I", root, 4, crc32(root))
    image[:1024] = root*2
    image.extend(bytes(size-len(image)))
    require(v3(image, 0)[1] == nodes, "rebuilt data mismatch")
    return image


def save_new(dest, data):
    # Publish only a complete image, without replacing an existing path.
    tmp = tempfile.NamedTemporaryFile(dir=dest.parent, delete=False)
    try:
        with tmp:
            tmp.write(data)
            tmp.flush()
            os.fsync(tmp.fileno())
        if os.name == "nt":
            os.rename(tmp.name, dest)
        else:
            os.link(tmp.name, dest)
    finally:
        Path(tmp.name).unlink(missing_ok=True)


def check(path, dest, upgrade=False):
    size = path.stat().st_size
    require(4096 <= size <= 64*1024*1024 and size % 512 == 0, "unsupported disk size")
    image = path.read_bytes()
    headers = (image[:4], image[512:516])
    parser = v3 if b"VFS3" in headers else v2 if b"VFS2" in headers else v1
    if upgrade:
        require(parser is v2, "automatic upgrade expects a v2 disk")
    best, failures = None, 0
    for bank in (0, 1):
        try:
            gen, nodes = parser(image, bank)
        except ValueError as e:
            print(f"bank {bank}: {e}")
            failures += 1
            continue
        print(f"bank {bank}: {parser.__name__} generation {gen}, {len(nodes)} nodes")
        if best is None or 0 < (gen-best[0]) % (1 << 32) < (1 << 31):
            best = gen, nodes
    require(best is not None, "no valid generation")
    if parser is v1:
        print("V1 has no data checksums. Verify file contents separately.")
    if upgrade:
        require(not failures, "automatic upgrade stopped: inspect both banks and use --copy for recovery")
    if dest:
        data = rebuild(best[1], size)
        save_new(dest, data)
        print(f"copied generation {best[0]} to {dest}")
        return 0
    return int(bool(failures))


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("disk", type=Path)
    output = cli.add_mutually_exclusive_group()
    output.add_argument("--copy", type=Path, help="copy the newest valid generation to a new v3 file")
    output.add_argument("--upgrade", type=Path, help="upgrade a healthy v2 disk into a new v3 file")
    args = cli.parse_args()
    try:
        sys.exit(check(args.disk, args.copy or args.upgrade, args.upgrade is not None))
    except (OSError, ValueError) as error:
        sys.exit(f"fsck: {error}")
