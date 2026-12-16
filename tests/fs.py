"""Integration test: fresh raw disk, separate QEMU processes, no user image."""
import contextlib
import pathlib
import socket
import struct
import subprocess
import sys
import tempfile
import time
import zlib

ROOT = pathlib.Path(__file__).resolve().parents[1]


@contextlib.contextmanager
def boot(disk, memory=128, kernel="vantcore.elf", status="VantFS mounted at /"):
    listener = socket.create_server(("127.0.0.1", 0))
    listener.settimeout(10)
    cmd = ["qemu-system-riscv64", "-M", "virt", "-m", f"{memory}M",
           "-smp", "1", "-bios", "default", "-kernel", kernel,
           "-display", "none", "-monitor", "none", "-serial", f"tcp:127.0.0.1:{listener.getsockname()[1]}"]
    if disk:
        cmd += ["-global", "virtio-mmio.force-legacy=false",
                "-drive", f"file={disk},format=raw,if=none,id=disk0",
                "-device", "virtio-blk-device,drive=disk0"]
    with subprocess.Popen(cmd, cwd=ROOT, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                          stderr=subprocess.STDOUT, bufsize=0) as vm:
        serial, _ = listener.accept()
        listener.close()
        serial.settimeout(10)

        def run(line=None):
            if line is not None:
                serial.sendall((line+"\r").encode())
            data = b""
            deadline = time.monotonic() + 30
            while not data.endswith(b"vantcore> "):
                chunk = serial.recv(4096)
                assert chunk and time.monotonic() < deadline, (line, data[-700:])
                data += chunk
            text = data.decode().replace("\r", "").removesuffix("vantcore> ")
            if line is None:
                return text
            assert text.startswith(line + "\n"), text
            return text[len(line)+1:]

        try:
            log = run()
            assert "U-mode: OK" in log and status in log, log
            print(memory, kernel, status, flush=True)
            assert "Vantcore 0.6.2 | RV64 | QEMU virt" in log
            yield run
        finally:
            serial.close()
            vm.kill()
            vm.wait()


def create(path):
    subprocess.run([sys.executable, ROOT/"tools/mkfs.py", path], check=True)


def fsck(src, *options, succeeds=True):
    proc = subprocess.run([sys.executable, ROOT/"tools/fsck.py", src, *options],
                          capture_output=True, text=True)
    assert (proc.returncode == 0) == succeeds, (proc.stdout, proc.stderr)
    return proc.stdout


def migrate(tmp):
    old, new = tmp/"v1.img", tmp/"v3.img"
    content = b"legacy contents\n"*2100
    catalog = bytearray(4096)
    catalog[:4] = b"VFS1"
    struct.pack_into("<4I48s", catalog, 64, 2, 0, 0, 0, b"folder")
    struct.pack_into("<4I48s", catalog, 128, 1, 1, 16, len(content), b"message")
    h = 0
    for byte in catalog[8:]:
        h = ((h ^ byte) * 16777619) & 0xffffffff
    struct.pack_into("<I", catalog, 4, h)
    raw = bytes(catalog*2) + content.ljust(512*100, b"\0")
    old.write_bytes(raw)
    fsck(old, "--copy", new)
    assert old.read_bytes() == raw
    saved = new.read_bytes()
    fsck(old, "--copy", new, succeeds=False)
    assert saved == new.read_bytes()
    with boot(new) as run:
        assert run("cat folder/message") == content.decode()
        assert not run("write folder/message updated")
    fsck(new)


def legacy_volume():
    # Build a v2 image independently of the current mkfs and repair utility.
    image = bytearray(1024)

    def sector(data):
        b = len(image)//512
        payload = data.ljust(512, b"\0")
        image.extend(payload)
        return struct.pack("<II", b, zlib.crc32(payload))

    groups = bytearray()
    for group in range(60):
        slots = bytearray()
        for i in range(32):
            name = f"item{32*group+i}".encode()
            refs = sector(sector(sector(b"hello\n")))
            node = sector(struct.pack("<256sII", name, 6, 0) + refs)
            slots.extend(struct.pack("<HHI", 0, 1, zlib.crc32(name)) + node)
        groups.extend(sector(slots))
    root = bytearray(struct.pack("<4sIII16x", b"VFS2", 0, 41, 8192) + groups)
    struct.pack_into("<I", root, 4, zlib.crc32(root))
    image[:1024] = root*2
    assert len(image) == 7742*512
    return image.ljust(8192*512, b"\0")


def upgrade(tmp):
    old, new = tmp/"v2.img", tmp/"upgraded.img"
    raw = legacy_volume()
    old.write_bytes(raw)
    fsck(old, "--upgrade", new)
    assert raw == old.read_bytes()
    converted = new.read_bytes()
    fsck(old, "--upgrade", new, succeeds=False)
    assert new.read_bytes() == converted
    fsck(new)
    with boot(new) as run:
        info = run("df")
        print(info, flush=True)
        assert "6210/8192 sectors free" in info and "1920/1920" in info
        assert "In use    17 pages" in run("fetch")
        for i in (0, 31, 32, 63, 64, 1024, 1919):
            assert run(f"cat item{i}") == "hello\n"
        assert "No space" in run("touch extra")
        assert not run("rm item900")
        assert not run("cp item1919 extra")
    with boot(new) as run:
        assert run("cat extra") == "hello\n"
        assert "Not found" in run("cat item900")
    raw[4] ^= 1
    old.write_bytes(raw)
    dest = tmp/"refused.img"
    fsck(old, "--upgrade", dest, succeeds=False)
    assert not dest.exists() and old.read_bytes() == raw


def copy_full(tmp):
    # Three data sectors. With a filler the second write fits but publishing
    # the complete copy requires one sector more than the disk has left.
    disk = tmp/"full.img"
    subprocess.run([sys.executable, ROOT/"tools/mkfs.py", disk, "--sectors", "12"], check=True)
    line = "x"*512
    data = (line+"\n")*2
    with boot(disk) as run:
        assert not run("write note " + line)
        assert not run("append note " + line)
        assert not run("touch filler")
        before = run("df")
        assert "4/12 sectors free" in before, before
        for _ in range(2):
            assert "No space" in run("cp note copy")
            assert run("df") == before
            assert "Not found" in run("cat copy")
        assert run("cat note") == data
    with boot(disk) as run:
        assert run("df") == before and "Not found" in run("cat copy")
        assert not run("rm filler")
        assert not run("cp note copy")
        assert run("cat copy") == data
        assert "Already exists" in run("cp note copy")
    with boot(disk) as run:
        assert run("cat copy") == run("cat note") == data
    fsck(disk)


def check(tmp):
    disk = tmp/"test.img"
    create(disk)
    lines = [f"{i:02} " + "x"*100 for i in range(13)]
    data = "".join(line + "\n" for line in lines)
    with boot(disk, 8) as run:
        assert run("pwd") == "/\n"
        assert "VantFS v3" in run("df")
        assert not run("touch empty")
        assert not run("cp empty other")
        assert run("cat other") == ""
        assert not run("rm empty") and not run("rm other")
        assert "In use    8 pages" in run("fetch")
        assert not run("mkdir docs")
        assert "Already exists" in run("mkdir docs")
        assert not run("cd docs")
        assert not run("touch note")
        assert run("cat note") == ""
        for line in lines:
            assert not run("append note " + line)
        assert not run("touch note")
        assert run("cat ./note") == data
        before = int(run("df").splitlines()[0].split()[-1])
        assert not run("cp note /copy")
        assert int(run("df").splitlines()[0].split()[-1]) == before + 1
        assert "Already exists" in run("cp note /copy")
        assert "Not a directory" in run("cd note")
        long = "x"*255
        assert not run("write " + long + " long")
        assert "Invalid" in run("touch " + long + "x")
        assert run("cat " + long) == "long\n"
        assert not run("rm " + long)
        assert "Is a directory" in run("write / nope")
        assert "Not found" in run("cat ../missing")
        assert not run("cd ..")
        assert "docs/" in run("ls")
        assert "not empty" in run("rmdir docs")
    with boot(disk, 128, "vantcore.Image") as run:
        assert run("cat /docs/note") == run("cat copy") == data
        assert not run("rm docs/note")
        assert not run("rmdir docs")
        assert not run("write copy first")
        assert not run("write copy second")
        assert run("cat copy") == "second\n"
        info = run("fetch")
        assert "RAM       128 MiB" in info and "In use    9 pages" in info, info
        print(info)
    with boot(disk, 512) as run:
        assert run("cat copy") == "second\n"
        assert run("ls") == "copy\n"
        assert "Both tasks exited" in run("demo")
        print(run("fetch"))
        print(run("df"))
    fsck(disk)
    raw = bytearray(disk.read_bytes())
    latest = max((0,512), key=lambda i: struct.unpack_from("<I",raw,i+8)[0])
    raw[latest+128] ^= 1
    disk.write_bytes(raw)
    with boot(disk) as run:
        assert run("cat copy") == "first\n"
        assert "read-only" in run("df")
        assert "read-only" in run("write copy nope")
    assert disk.read_bytes() == raw
    raw[512-latest+128] ^= 1
    disk.write_bytes(raw)
    fsck(disk, succeeds=False)
    with boot(disk, status="Disk: invalid VantFS") as run:
        assert "No filesystem" in run("touch x")
    assert disk.read_bytes() == raw
    with boot(None, status="Disk: unavailable") as run:
        assert "No filesystem" in run("ls")
    small = tmp/"small.img"
    subprocess.run([sys.executable, ROOT/"tools/mkfs.py", small, "--sectors", "8"], check=True)
    with boot(small) as run:
        assert not run("write a kept")
        for name in ("b1", "b2", "b3"):
            assert not run("touch " + name)
        assert "No space" in run("write a replaced")
        assert "No space" in run("write b new")
        assert "Not found" in run("cat b")
        assert run("cat a") == "kept\n"
    with boot(small) as run:
        assert run("cat a") == "kept\n"
        assert not run("rm a")
        assert not run("write b reused")
    copy_full(tmp)
    large = tmp/"many.img"
    create(large)
    with boot(large) as run:
        for i in range(70):
            assert not run(f"touch f{i}")
        assert "70/1920" in run("df")
        assert not run("write f69 old-data")
        assert not run("write f69 new-data")
    with boot(large) as run:
        assert run("cat f69") == "new-data\n"
        assert len(run("ls").splitlines()) == 70
    raw = bytearray(large.read_bytes())
    raw[raw.index(b"new-data")] ^= 1
    large.write_bytes(raw)
    with boot(large) as run:
        assert "read-only" in run("df")
        assert run("cat f69") == "old-data\n"
    assert large.read_bytes() == raw
    assert "bad CRC" in fsck(large, succeeds=False)
    recovered = tmp/"recovered.img"
    fsck(large, "--copy", recovered)
    fsck(recovered)
    with boot(recovered) as run:
        assert run("cat f69") == "old-data\n"
        assert not run("write f69 repaired")
    migrate(tmp)
    upgrade(tmp)
    print("VantFS tests passed")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        check(pathlib.Path(tmp))
