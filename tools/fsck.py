"""Check both VantFS generations and optionally rebuild into a new v5 or v6 file."""
import argparse
import mmap
import os
import tempfile
from pathlib import Path
import struct
import sys
from zlib import crc32


def require(condition, reason):
    if not condition:
        raise ValueError(reason)


def default_attrs(kind):
    return (0, 0, 0o755 if kind == 2 else 0o644, 0, 0, 0)


def validate(nodes):
    names = set()
    checked = set()
    for n, (parent, kind, name, data, attrs) in nodes.items():
        require(kind in (1, 2, 3) and (kind != 2 or not data), "invalid node")
        require(attrs[2] <= 0o777 and attrs[3] == 0, "invalid attributes")
        if kind == 3:
            require(0 < len(data) < 1024 and all(32 < c < 127 for c in data),
                    "invalid symlink target")
        require(name not in (b"", b".", b"..") and b"/" not in name
                and all(32 < c < 127 for c in name), "invalid name")
        require((parent, name) not in names, "duplicate name")
        names.add((parent, name))
        seen = {n}
        while parent:
            require(parent not in seen and parent in nodes and nodes[parent][1] == 2,
                    "invalid directory ancestry")
            if parent in checked:
                break
            seen.add(parent)
            parent = nodes[parent][0]
        checked.update(seen)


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
        require(kind in (1, 2), "invalid v1 type")
        nodes[n] = (parent, kind, name.split(b"\0")[0], image[start*512:start*512+size],
                    default_attrs(kind))
    validate(nodes)
    return generation, nodes


def levels(size):
    if size <= 248:
        return 0
    if size <= 31*512:
        return 1
    if size <= 31*64*512:
        return 2
    return 3 if size <= 31*64*64*512 else 4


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

    def group_refs():
        for i, ref in enumerate(struct.iter_unpack("<II", root[32:])):
            if version not in (b"VFS5", b"VFS6") or i < 32:
                yield i, ref
            elif ref != (0, 0):
                for j, child in enumerate(struct.iter_unpack("<II", read(*ref))):
                    yield 32+(i-32)*64+j, child

    for group, ref in group_refs():
        if ref == (0, 0):
            continue
        for i, entry in enumerate(struct.iter_unpack("<HHIII", read(*ref))):
            if not any(entry):
                continue
            parent, kind, key, b, crc = entry
            node = read(b, crc)
            if version in (b"VFS4", b"VFS5", b"VFS6"):
                attrs = struct.unpack_from("<4I2Q", node, 224)
                long_name = struct.unpack_from("<II", node, 216)
                if long_name != (0, 0):
                    label = read(*long_name)
                    require(not any(node[:216]) and not label[255] and all(label[:216]),
                            "invalid long name")
                else:
                    require(not node[215], "invalid short name")
                    label = node[:216]
            else:
                require(kind in (1, 2) and not node[255], "invalid legacy node")
                attrs = default_attrs(kind)
                label = node[:256]
            name = bytes(label).split(b"\0")[0]
            size, flags = struct.unpack_from("<II", node, 256)
            require(not flags and crc32(name) == key, "invalid inode")
            require(size <= (1 << 30 if version == b"VFS6" else 31*64*64*512), "file too large")
            depth = 3 if version == b"VFS2" else levels(size)
            if depth:
                data = b"".join(walk(node[264:], size, 512*64**(depth-1)))
            else:
                require(not any(node[264+size:]), "nonzero inline padding")
                data = node[264:264+size]
            nodes[group*32+i+1] = parent, kind, name, data, attrs
    validate(nodes)
    return generation, nodes


def v2(image, bank):
    return indexed(image, bank, b"VFS2")


def v3(image, bank):
    return indexed(image, bank, b"VFS3")


def v4(image, bank):
    return indexed(image, bank, b"VFS4")


def v5(image, bank):
    return indexed(image, bank, b"VFS5")


def v6(image, bank):
    return indexed(image, bank, b"VFS6")


def rebuild(nodes, size, version=5):
    image = bytearray(1024)
    groups = {}

    def add(payload):
        sector = payload.ljust(512, b"\0")
        ref = struct.pack("<II", len(image)//512, crc32(sector))
        image.extend(sector)
        return ref

    for n, (parent, kind, name, data, attrs) in nodes.items():
        group, index = divmod(n-1, 32)
        table = groups.setdefault(group, bytearray(512))
        refs = data
        require(len(data) <= (1 << 30 if version == 6 else 31*64*64*512), "file too large")
        for _ in range(levels(len(data))):
            refs = b"".join(add(refs[i:i+512]) for i in range(0, len(refs), 512))
        label = name.ljust(224, b"\0") if len(name) < 216 else bytes(216)+add(name)
        inode = add(label + struct.pack("<4I2QII", *attrs, len(data), 0) + refs)
        struct.pack_into("<HHI8s", table, index*16, parent, kind, crc32(name), inode)
    root = bytearray(512)
    indexes = {}
    for group, table in groups.items():
        if group < 32:
            root[32+group*8:40+group*8] = add(table)
        else:
            i, j = divmod(group-32, 64)
            indexes.setdefault(i, bytearray(512))[8*j:8*j+8] = add(table)
    for i, sector in indexes.items():
        root[288+i*8:296+i*8] = add(sector)
    size = max(size, len(image)+1024)
    require(size <= (8 if version == 6 else 1) << 30, "rebuilt image too large")
    struct.pack_into("<4sIII", root, 0, f"VFS{version}".encode(), 0, 0, size//512)
    struct.pack_into("<I", root, 4, crc32(root))
    image[:1024] = root*2
    return image, size


def save_new(dest, data, size, nodes):
    # Publish only a complete image, without replacing an existing path.
    tmp = tempfile.NamedTemporaryFile(dir=dest.parent, delete=False)
    try:
        with tmp:
            tmp.write(data)
            tmp.truncate(size)
            tmp.flush()
            os.fsync(tmp.fileno())
        with open(tmp.name, "rb") as src, mmap.mmap(src.fileno(), 0, access=mmap.ACCESS_READ) as saved:
            parse = v6 if saved[:4] == b"VFS6" else v5
            require(parse(saved, 0)[1] == nodes, "rebuilt data mismatch")
        if os.name == "nt":
            os.rename(tmp.name, dest)
        else:
            os.link(tmp.name, dest)
    finally:
        Path(tmp.name).unlink(missing_ok=True)


def check(path, dest, upgrade=False, migrate=False, sectors=None):
    size = path.stat().st_size
    require(4096 <= size <= 8 << 30 and size % 512 == 0, "unsupported disk size")
    with path.open("rb") as src, mmap.mmap(src.fileno(), 0, access=mmap.ACCESS_READ) as image:
        return inspect(image, size, dest, upgrade, migrate, sectors)


def inspect(image, size, dest, upgrade, migrate=False, sectors=None):
    if sectors is not None:
        require(migrate and size//512 <= sectors <= 16777216,
                "--sectors requires --to-v6 and a size from the source length to 8 GiB")
    headers = (image[:4], image[512:516])
    if set(headers) == {b"VFS5", b"VFS6"}:
        valid = []
        for off in (0, 512):
            root = bytearray(image[off:off+512])
            checksum = struct.unpack_from("<I", root, 4)[0]
            root[4:8] = bytes(4)
            if crc32(root) == checksum:
                valid.append(bytes(root[:4]))
        require(len(valid) == 1, "conflicting root formats")
        headers = valid
    parser = next((read for magic, read in ((b"VFS6", v6), (b"VFS5", v5), (b"VFS4", v4), (b"VFS3", v3), (b"VFS2", v2))
                   if magic in headers), v1)
    require(parser is v6 or size <= 1 << 30, "legacy image too large")
    if migrate:
        require(parser is v5, "migration expects a healthy v5 volume")
    if upgrade:
        require(parser in (v2, v3, v4), "automatic upgrade expects a v2, v3 or v4 disk")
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
    if upgrade or migrate:
        require(not failures, "automatic upgrade stopped: inspect both banks and use --copy for recovery")
    if dest:
        data, length = rebuild(best[1], sectors*512 if sectors else size, 6 if migrate or parser is v6 else 5)
        save_new(dest, data, length, best[1])
        print(f"copied generation {best[0]} to {dest}")
        return 0
    return int(bool(failures))


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("disk", type=Path)
    output = cli.add_mutually_exclusive_group()
    output.add_argument("--copy", type=Path, help="copy the newest valid generation to a new file (v6 for v6 input, otherwise v5)")
    output.add_argument("--to-v6", type=Path, help="copy a healthy v5 volume into a new v6 image")
    output.add_argument("--upgrade", type=Path, help="upgrade a healthy v2, v3 or v4 disk into a new v5 file")
    cli.add_argument("--sectors", type=int, help="expand the new v6 image to this many sectors")
    args = cli.parse_args()
    try:
        sys.exit(check(args.disk, args.copy or args.upgrade or args.to_v6,
                       args.upgrade is not None, args.to_v6 is not None, args.sectors))
    except (OSError, ValueError) as error:
        sys.exit(f"fsck: {error}")
