"""Compare allocated space in fresh VantFS v5 and ext4 images without mounting them."""
import argparse
import hashlib
import os
from pathlib import Path
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import fsck

SIZE = 32 * 1024 * 1024
CASES = [(0, 0), (1024, 6), (256, 4096), (8, 131072)]


def vantfs(root, files):
    nodes = {n: (0, 1, name.encode(), data, fsck.default_attrs(1))
             for n, (name, data) in enumerate(files.items(), 1)}
    image, size = fsck.rebuild(nodes, SIZE)
    if size != SIZE:
        raise ValueError("VantFS grew beyond the test volume")
    # rebuild packs all live sectors consecutively, starting with both roots.
    path = root / "vantfs.img"
    fsck.save_new(path, image, size, nodes)
    with path.open("rb") as src:
        disk = src.read()
    for bank in (0, 1):
        if fsck.v5(disk, bank)[1] != nodes:
            raise ValueError(f"VantFS bank {bank} differs from the fixture")
    return len(image)


def run(*args):
    return subprocess.run(args, check=True, stdout=subprocess.PIPE, text=True,
                          env={**os.environ, "LC_ALL": "C"}).stdout


def ext4(root, files):
    src = root / "src"
    src.mkdir()
    for name, data in files.items():
        (src / name).write_bytes(data)
    image = root / "ext4.img"
    with image.open("xb") as dst:
        dst.truncate(SIZE)
    run("mke2fs", "-q", "-F", "-t", "ext4", "-b", "4096", "-I", "256",
        "-N", "4096", "-m", "0", "-O", "has_journal,^inline_data",
        "-E", "lazy_itable_init=0,lazy_journal_init=0", "-d", src, image)
    run("e2fsck", "-fn", image)
    out = root / "out"
    out.mkdir()
    run("debugfs", "-R", f'rdump / "{out}"', image)
    found = {p.name: p.read_bytes() for p in out.iterdir() if p.name != "lost+found"}
    if found != files:
        raise ValueError("ext4 contents differ from the fixture")
    stats = {}
    for line in run("dumpe2fs", "-h", image).splitlines():
        key, _, value = line.partition(":")
        stats[key] = value.strip()
    block = int(stats["Block size"])
    total = int(stats["Block count"])
    if block != 4096 or block * total != SIZE or int(stats["Inode count"]) != 4096:
        raise ValueError("unexpected ext4 geometry")
    return (total - int(stats["Free blocks"])) * block


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("--vantfs-only", action="store_true", help="skip the e2fsprogs checks")
    args = cli.parse_args()
    formats = {"VantFS": vantfs}
    if not args.vantfs_only:
        formats["ext4"] = ext4
    columns = ["Files", "Bytes per file"]
    for name in formats:
        columns += [name + " used (B)", name + " growth (B)"]
    print("| " + " | ".join(columns) + " |")
    print("|" + " ---: |" * len(columns))
    for count, length in CASES:
        files = {f"file{i:04d}": hashlib.shake_256(str(i).encode()).digest(length)
                 for i in range(count)}
        with tempfile.TemporaryDirectory() as tmp:
            used = [fmt(Path(tmp), files) for fmt in formats.values()]
        if not count:
            empty = used
        row = [count, length]
        for total, base in zip(used, empty):
            row += [total, total - base]
        print("| " + " | ".join(map(str, row)) + " |")


if __name__ == "__main__":
    main()
