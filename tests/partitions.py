"""Boot disposable disks, check namespace isolation and verify each raw volume."""
import pathlib
import struct
import sys
import tempfile
import zlib

from fs import ROOT, boot, fsck

sys.path.insert(0, str(ROOT/"tools"))
from mkparts import create_disk
from mkfs import empty_root


def exercise(tmp, layout):
    image = tmp/(layout+".img")
    sizes = [512, 1024, 256, 128]
    starts = create_disk(image, layout, sizes)
    with image.open("r+b") as disk:
        disk.seek(starts[1]*512)
        disk.write(empty_root(sizes[1], 6)*2)
    original = image.read_bytes()
    try:
        create_disk(image, layout, sizes)
        raise AssertionError("existing image overwritten")
    except FileExistsError:
        pass
    with boot(image, 8) as run:
        assert run("mounts") == "p1 /\np2 /p2\np3 /p3\np4 /p4\n"
        assert run("ls /") == "p2/\np3/\np4/\n"
        assert "In use    10 pages" in run("fetch")
        for i, size in enumerate(sizes, 1):
            assert not run("cd " + ("/" if i == 1 else f"/p{i}"))
            info = run("df")
            assert f"/{size} sectors free" in info
            assert ("VantFS v6" if i == 2 else "VantFS v5") in info
            assert not run(f"write item value{i}")
            assert run("cat item") == f"value{i}\n"
        print(next(line for line in run("fetch").splitlines() if "In use" in line))
        assert "In use    22 pages" in run("fetch")
        assert not run("cd ..") and run.prompt == "vantcore:/> " and run("pwd") == "/\n"
        assert "off pages 0" in run("cache off")
        assert not run("cd p2")
        assert "on pages 1" in run("cache")
        assert run("cat /item") == "value1\n"
        assert run("cat item") == "value2\n"
        assert not run("mkdir sub") and not run("cd sub")
        assert run.prompt == "vantcore:/p2/sub> "
        assert run("pwd") == "/p2/sub\n"
        assert not run("ln -s ../../item ref")
        assert run("cat ref") == "value1\n"
        assert not run("ln -s /p3/item abs")
        assert run("cat abs") == "value3\n"
        assert run.prompt == "vantcore:/p2/sub> "
        assert not run("cp /item /p2/copy")
        assert not run("cp /p2/item /back")
        assert "Cross-volume" in run("mv /item /p2/moved")
        assert "Cross-volume" in run("mv /item /p2/item")
        assert "busy" in run("rmdir /p2")
        assert not run("cd /") and "off pages 0" in run("cache")
        assert not run("mv /p4/item /p4/local")
        assert not run("chmod 600 /p3/item")
        assert "Permission denied" in run("as 7 7 cat /p3/item")
        assert run("as 7 7 cat /item") == "value1\n"
    with boot(image, 8) as run:
        assert run("cat /p2/copy") == run("cat /item") == "value1\n"
        assert run("cat /back") == run("cat /p2/item") == "value2\n"
        assert run("cat /p2/sub/abs") == "value3\n"
        assert run("cat /p4/local") == "value4\n"
    after = image.read_bytes()
    pos = 0
    for start, size in zip(starts, sizes):
        begin, end = start*512, (start+size)*512
        assert after[pos:begin] == original[pos:begin]
        raw = tmp/"partition.img"
        raw.write_bytes(after[begin:end])
        fsck(raw)
        pos = end
    assert after[pos:] == original[pos:]
    print(layout, "four volumes, isolated caches, remount and guard sectors passed", flush=True)


def edit_arrays(data, change):
    for h, entries in [(512, 1024), (len(data)-512, len(data)-33*512)]:
        array = memoryview(data)[entries:entries+16384]
        change(array)
        struct.pack_into("<I", data, h+88, zlib.crc32(array))
        struct.pack_into("<I", data, h+16, 0)
        struct.pack_into("<I", data, h+16, zlib.crc32(data[h:h+92]))


def mixed(tmp):
    image = tmp/"mixed.img"
    starts = create_disk(image, "gpt", [128]*4)
    data = bytearray(image.read_bytes())

    def sparse(array):
        # Skip p1, leave p2 as the root, and move p4 to the last GPT slot.
        struct.pack_into("<Q", array, 48, 1 << 60)
        array[-128:] = array[384:512]
        array[384:512] = bytes(128)

    edit_arrays(data, sparse)
    data[starts[2]*512+4] ^= 1  # p3 can mount only in recovery mode
    image.write_bytes(data)
    with boot(image, 8) as run:
        assert run("mounts") == "p2 /\np3 /p3\np128 /p128\n"
        assert not run("cd p3")
        assert "read-only" in run("df")
        assert "read-only" in run("write file bad")
        assert not run("write /file good")
        assert not run("cp /file /p128/file")
        assert run("cat /p128/file") == "good\n"
    after = image.read_bytes()
    for i in (0, 2):
        pos = starts[i]*512
        assert data[pos:pos+128*512] == after[pos:pos+128*512]

    image = tmp/"collision.img"
    create_disk(image, "mbr", [128, 128])
    data = bytearray(image.read_bytes())
    # Initially hide the second partition, then restore its table entry.
    entry = data[462:478]
    data[462:478] = bytes(16)
    image.write_bytes(data)
    with boot(image, 8) as run:
        assert not run("write p2 original")
    with image.open("r+b") as disk:
        disk.seek(462)
        disk.write(entry)
    with boot(image, 8) as run:
        assert run("mounts") == "p1 /\n"
        assert run("cat p2") == "original\n"

    from mkfs import format_disk
    image = tmp/"raw.img"
    format_disk(image, 128)
    data = bytearray(image.read_bytes())
    data[0] ^= 1
    data[510:512] = b"\x55\xaa"
    image.write_bytes(data)
    with boot(image, 8) as run:
        assert run("mounts") == "raw /\n"
        assert "read-only" in run("df")
    print("sparse GPT, isolated recovery, name collision and raw fallback passed")


def malformed(tmp):
    for case in ("overlap", "bounds", "header", "array", "backup", "gpt-overlap"):
        image = tmp/(case+".img")
        layout = "mbr" if case in ("overlap", "bounds") else "gpt"
        create_disk(image, layout, [128, 128])
        data = bytearray(image.read_bytes())
        if case == "overlap":
            struct.pack_into("<I", data, 462+8, 2050)
        elif case == "bounds":
            struct.pack_into("<I", data, 462+12, 0xffffffff)
        elif case == "gpt-overlap":
            # Keep both CRCs valid so only the extent check can reject the disk.
            edit_arrays(data, lambda a: struct.pack_into("<QQ", a, 128+32, 2050, 2177))
        else:
            data[{"header": 528, "array": 1100, "backup": -496}[case]] ^= 1
        image.write_bytes(data)
        with boot(image, 8, status="Disk: invalid VantFS") as run:
            assert "No filesystem" in run("write test blocked")
        assert image.read_bytes() == data
    print("malformed partition tables rejected without writes")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as folder:
        tmp = pathlib.Path(folder)
        exercise(tmp, "mbr")
        exercise(tmp, "gpt")
        mixed(tmp)
        malformed(tmp)
