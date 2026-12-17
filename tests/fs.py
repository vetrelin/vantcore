"""Integration test: fresh raw disk, separate QEMU processes, no user image."""
import contextlib
import os
import pathlib
import queue
import re
import threading
import uuid
import struct
import subprocess
import sys
import tempfile
import time
import zlib

ROOT = pathlib.Path(__file__).resolve().parents[1]
SGR = re.compile(rb"\x1b\[[0-9;]*m")
PROMPT = re.compile(rb"(?m)^(?:\x1b\[2J\x1b\[H)?((?:\x1b\[[0-9;]*m)?vantcore"
                    rb"(?::(?:\x1b\[[0-9;]*m)?[!-~]+)?(?:\x1b\[[0-9;]*m)?> )\Z")


@contextlib.contextmanager
def boot(disk, memory=128, kernel="vantcore.elf", status="VantFS mounted at /", dtb=None,
         boot_timeout=30):
    name = "vantcore-" + uuid.uuid4().hex
    backend = "pipe:"+name if sys.platform == "win32" else "stdio"
    cmd = ["qemu-system-riscv64", "-M", "virt", "-m", f"{memory}M",
           "-smp", "1", "-bios", "default", "-kernel", kernel,
           "-display", "none", "-monitor", "none", "-serial", backend]
    if dtb:
        cmd += ["-dtb", str(dtb)]
    if disk:
        cmd += ["-global", "virtio-mmio.force-legacy=false",
                "-drive", f"file={disk},format=raw,if=none,id=disk0",
                "-device", "virtio-blk-device,drive=disk0"]
    with subprocess.Popen(cmd, cwd=ROOT, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                          stderr=subprocess.STDOUT, bufsize=0) as vm:
        # QEMU's Windows stdio backend drops pasted input. Use a private duplex pipe.
        rx, tx = vm.stdout, vm.stdin
        if backend != "stdio":
            try:
                for _ in range(500):
                    if vm.poll() is not None:
                        raise RuntimeError(vm.stdout.read())
                    try:
                        rx = tx = open("\\\\.\\pipe\\"+name, "r+b", buffering=0)
                        break
                    except FileNotFoundError:
                        time.sleep(.02)
                else:
                    raise TimeoutError(name)
            except BaseException:
                vm.kill()
                raise
        output = queue.Queue()

        def receive():
            data = bytearray()
            while not (data.endswith(b"> ") and PROMPT.search(data)):
                chunk = rx.read(4096)
                if not chunk:
                    break
                data.extend(chunk)
            output.put(data)

        def run(line=None):
            if line is not None:
                tx.write((line+"\r").encode())
            # Windows serial pipes serialize reads and writes on one handle.
            reader = threading.Thread(target=receive, daemon=True)
            reader.start()
            try:
                data = output.get(timeout=boot_timeout if line is None else 30)
            except queue.Empty:
                raise TimeoutError(line) from None
            match = PROMPT.search(data)
            assert match, (line, data[-700:])
            run.raw = bytes(data)
            run.prompt = SGR.sub(b"", match[1]).decode()
            text = SGR.sub(b"", data[:match.start(1)]).decode().replace("\r", "")
            if line is None:
                return text
            assert text.startswith(line + "\n"), text
            return text[len(line)+1:]

        try:
            log = run()
            assert "U-mode: OK" in log and status in log, log
            print(memory, kernel, status, flush=True)
            assert "Vantcore 0.6.9.5 | RV64 | QEMU virt" in log
            if memory == 8 and "Breakpoint at" in log:
                print(next(x for x in log.splitlines() if "Breakpoint at" in x), flush=True)
            yield run
        finally:
            vm.kill()
            vm.wait()
            rx.close()


def create(path):
    subprocess.run([sys.executable, ROOT/"tools/mkfs.py", path], check=True)


def fsck(src, *options, succeeds=True):
    proc = subprocess.run([sys.executable, ROOT/"tools/fsck.py", src, *options],
                          capture_output=True, text=True)
    assert (proc.returncode == 0) == succeeds, (proc.stdout, proc.stderr)
    return proc.stdout


def migrate(tmp):
    old, new = tmp/"v1.img", tmp/"v4.img"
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
        assert "6209/8192 sectors free" in info and "1920/58368" in info
        assert "In use    17 pages" in run("fetch")
        for i in (0, 31, 32, 63, 64, 1024, 1919):
            assert run(f"cat item{i}") == "hello\n"
        assert not run("touch beyond")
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


def metadata(tmp):
    disk, restored = tmp/"meta.img", tmp/"restored.img"
    create(disk)
    long = "L"*255
    target = "x"*255 + "/gone"
    with boot(disk, 8) as run:
        assert not run("mkdir home") and not run("chown 1000 50 home")
        assert "Permission denied" in run("as 7 50 write home/file no")
        assert not run("as 1000 50 write home/file yes")
        assert not run("as 1000 50 chmod 640 home/file")
        assert "Permission denied" in run("as 88 50 chmod 777 home/file")
        assert "Permission denied" in run("as 88 50 append home/file no")
        assert not run("ln -s home/file current")
        assert run("as 88 50 cat current") == "yes\n"
        assert "Permission denied" in run("as 88 90 cat current")
        assert "Permission denied" in run("as 88 90 cp current home/bad")
        assert not run("as 1000 50 cp current home/copied")
        assert "UID 1000  GID 50" in run("stat home/copied")
        assert "Already exists" in run("mv current home/copied")
        assert not run("mv home/file home/new")
        assert "Not found" in run("cat current")
        assert not run("rm current") and not run("ln -s new home/current")
        assert run("cat home/current") == "yes\n"
        assert not run("ln -s loop loop")
        assert "Too many symbolic links" in run("cat loop")
        assert not run("ln -s " + target + " " + long)
        assert not run("chmod 700 home")
        assert "Permission denied" in run("as 88 50 cat home/current")
        assert "Invalid" in run("chmod 888 home")
        assert "Invalid" in run("chown 4294967296 1 home")
        info = run("stat home/new")
        assert "Mode 0640  UID 1000  GID 50" in info
        assert abs(time.time()-int(info.split("mtime ")[1].split()[0])) < 120, info
    fsck(disk)
    fsck(disk, "--copy", restored)
    for check_disk in (disk, restored):
        with boot(check_disk) as run:
            assert run("stat home/new") == info
            assert run("cat home/current") == "yes\n"
            assert run("readlink " + long) == target+"\n"
            assert not run("mv " + long + " short")
            assert run("readlink short") == target+"\n"
            assert "Too many symbolic links" in run("cat loop")
            assert run("id") == "UID 0  GID 0\n"
        fsck(check_disk)


def upgrade_v3(tmp):
    # v3 used all 256 name bytes and had no owner or timestamp fields.
    old, new = tmp/"legacy-v3.img", tmp/"new-v4.img"
    name = b"q"*255
    node = struct.pack("<256sII248s", name, 5, 0, b"test\n")
    slots = struct.pack("<HHIII496x", 0, 1, zlib.crc32(name), 2, zlib.crc32(node))
    root = bytearray(struct.pack("<4sIII16xII472x", b"VFS3", 0, 4, 16, 3, zlib.crc32(slots)))
    struct.pack_into("<I", root, 4, zlib.crc32(root))
    original = (root*2 + node + slots).ljust(16*512, b"\0")
    old.write_bytes(original)
    fsck(old, "--upgrade", new)
    assert old.read_bytes() == original
    with boot(new) as run:
        assert run("cat " + name.decode()) == "test\n"
        info = run("stat " + name.decode())
        assert "Mode 0644  UID 0  GID 0" in info and "mtime unknown" in info
        assert not run("mv " + name.decode() + " restored")
    fsck(new)


def hardware(tmp):
    tree = tmp/"probe.dtb"
    subprocess.run(["qemu-system-riscv64", "-M", "virt,dumpdtb=probe.dtb",
                    "-m", "128M", "-smp", "1", "-display", "none"], cwd=tmp, check=True)
    raw = tree.read_bytes()
    model = b"riscv-virtio,qemu"
    assert model in raw
    tree.write_bytes(raw.replace(model, b"test-board".ljust(len(model), b"\0")))
    with boot(None, status="Disk: unavailable", dtb=tree) as run:
        info = run("fetch")
        assert "Model     test-board" in info and "ISA       rv64" in info, info
        assert "Harts 1" in info and "Timebase  10000000 Hz" in info
    tree.write_bytes(raw.replace(model, bytes(len(model))))
    with boot(None, status="Disk: unavailable", dtb=tree) as run:
        assert "Model     unknown" in run("fetch")


def last_sector(tmp):
    # A v4 fixture with a single inline file. Move its group and inode to
    # the last branch and sector of a 1 GiB v5 image without filling the disk.
    raw, big = tmp/"old4.img", tmp/"last.img"
    name = b"edge"
    inode = struct.pack("<224s4I2QII248s", name, 12, 45, 0o640, 0, 0, 0, 3, 0, b"ok\n")
    def ref(b, payload):
        return struct.pack("<II", b, zlib.crc32(payload))

    def header(version, sectors, refs):
        root = bytearray(struct.pack("<4sIII16x", version, 0, 0, sectors)+refs)
        struct.pack_into("<I", root, 4, zlib.crc32(root))
        return root*2

    slot = struct.pack("<HHI", 0, 1, zlib.crc32(name))
    group = slot + ref(3, inode) + bytes(496)
    raw.write_bytes(header(b"VFS4", 8, ref(2, group)+bytes(472))+group+inode+bytes(2048))
    fsck(raw, "--upgrade", big)
    fsck(big)
    with boot(big, 8) as run:
        assert "UID 12  GID 45" in run("stat edge")
    group = bytes(496)+slot+ref(2097151, inode)
    page = bytes(504)+ref(3, group)
    with big.open("wb") as disk:
        disk.write(header(b"VFS5", 2097152, bytes(472)+ref(2, page))+page+group)
        disk.seek(2097151*512)
        disk.write(inode)
        disk.flush()
        os.fsync(disk.fileno())
    fsck(big)
    with boot(big, 8) as run:
        assert "inode 58368" in run("stat edge")
        assert run("cat edge") == "ok\n"
        result = run("append edge more")
        assert not result, result
    with boot(big, 8) as run:
        assert run("cat edge") == "ok\nmore\n"
        assert not run("rm edge")
        assert "2097150/2097152" in run("df")
    fsck(big)


def cache_test(tmp):
    disk = tmp/"cache.img"
    sys.path.insert(0, str(ROOT/"tools"))
    from fsck import default_attrs, rebuild, save_new
    sys.path.pop(0)
    nodes = {1: (0, 1, b"sample", b"x"*4096, default_attrs(1))}
    save_new(disk, *rebuild(nodes, 4*1024*1024), nodes)
    with boot(disk, 8) as run:
        assert "Permission denied" in run("as 7 7 cache off")
        assert "Invalid" in run("cache wrong")
        assert "Not found" in run("bench missing")
        samples = {"off": [], "on": []}
        for mode in ("off", "on") * 5:
            assert "pages 0 hits 0 misses 0" in run("cache "+mode)
            sample = run("bench sample")
            assert sample.startswith("65536 bytes in "), sample
            stats = run("cache")
            _, _, _, ticks, _, _, hz, _ = sample.split()
            samples[mode].append(int(ticks)/int(hz))
            print(mode, sample.strip(), stats.strip(), flush=True)
            if mode == "on":
                assert "on pages 2 hits 279 misses 9 evictions 0" in stats, stats
                run("bench sample")
                assert " misses 9 " in run("cache")
            else:
                assert "off pages 0 hits 0 misses 288 evictions 0" in stats, stats
        for mode, times in samples.items():
            seconds = sorted(times)[2]
            print(f"{mode}: median {seconds*1000:.3f} ms, {1/16/seconds:.2f} MiB/s")
        assert "In use    11 pages" in run("fetch")
        assert "on pages 0 hits 0 misses 0" in run("cache clear")
        assert "In use    9 pages" in run("fetch")
        assert not run("write sample replaced")
        assert run("cat sample") == "replaced\n"
    fsck(disk)


def console_test(tmp):
    disk = tmp/"shell.img"
    create(disk)
    with boot(disk, 8) as run:
        assert run.prompt == "vantcore:/> "
        assert b"\x1b[1;36mvantcore:\x1b[1;32m/\x1b[0m> " in run.raw
        assert not run("mkdir home") and run("cd hom") == "Not found\n"
        assert b"\x1b[1;31mNot found\x1b[0m" in run.raw and run.prompt == "vantcore:/> "
        assert not run("cd home") and run.prompt == "vantcore:/home> "
        assert not run("mkdir vetrelin") and not run("cd vetrelin")
        assert run.prompt == "vantcore:/home/vetrelin> "
        print(run.prompt + "pwd", run("pwd").strip(), flush=True)
        assert not run("write hello.txt Hello from Vantcore!")
        assert not run("append hello.txt My first operating system")
        assert run("cat hello.txt") == "Hello from Vantcore!\nMy first operating system\n"
        assert "pages 0 hits 0 misses 0" in run("cache clear")
        assert "pages 0 hits 0 misses 0" in run("cache")
        assert not run("mv /home /users")
        assert run.prompt == "vantcore:/users/vetrelin> "
        assert not run("ln -s /users/vetrelin /alias")
        assert not run("cd ..") and run.prompt == "vantcore:/users> "
        assert not run("cd /alias") and run.prompt == "vantcore:/users/vetrelin> "
        assert "users/" in run("ls /") and b"\x1b[1;32musers/\x1b[0m" in run.raw
        assert b"\x1b[1;36malias@\x1b[0m" in run.raw
        for line in ("color off", "ls /", "cd missing", "fetch", "clear", "unknown"):
            run(line)
            assert b"\x1b" not in run.raw and run.prompt == "vantcore:/users/vetrelin> "
        assert not run("color on") and run.raw.endswith(b"\x1b[0m> ")
        assert not run("cd") and run.prompt == "vantcore:/> "
        name = "x"*255
        assert not run("mkdir " + name) and not run("cd " + name)
        assert run.prompt == "vantcore:..." + name[-61:] + "> "
        assert run("pwd") == "/" + name + "\n"
        assert not run("cd /") and run.prompt == "vantcore:/> "
    fsck(disk)


def migration_v6(tmp):
    old, new = tmp/"source.img", tmp/"target.img"
    create(old)
    with boot(old, 8) as run:
        assert not run("mkdir work") and not run("write work/note original")
        assert not run("ln -s work/note ref")
    original = old.read_bytes()
    fsck(old, "--to-v6", new, "--sectors", "8", succeeds=False)
    assert not new.exists()
    fsck(old, "--to-v6", new, "--sectors", "16384")
    assert new.stat().st_size == 16384*512
    fsck(old, "--to-v6", new, succeeds=False)
    assert old.read_bytes() == original
    with boot(new, 8) as run:
        assert "VantFS v6" in run("df") and run("cat ref") == "original\n"
        assert not run("append ref updated")
    fsck(new)
    with boot(new, 8) as run:
        assert run("cat ref") == "original\nupdated\n"
    raw = bytearray(new.read_bytes())
    # Use a valid v5 header of the same size, not a damaged v6 header.
    sys.path.insert(0, str(ROOT/"tools"))
    from mkfs import empty_root
    sys.path.pop(0)
    mixed = empty_root(16384) + raw[512:]
    new.write_bytes(mixed)
    fsck(new, succeeds=False)
    with boot(new, 8, status="Disk: invalid VantFS") as run:
        assert "No filesystem" in run("touch blocked")
    assert new.read_bytes() == mixed
    raw[3] = ord("5")
    new.write_bytes(raw)
    fsck(new, "--copy", tmp/"recovered6.img")
    with boot(new, 8) as run:
        assert "read-only" in run("df") and run("cat ref") == "original\nupdated\n"
    assert old.read_bytes() == original
    fresh = tmp/"fresh6.img"
    subprocess.run([sys.executable, ROOT/"tools/mkfs.py", fresh, "--version", "6"], check=True)
    fsck(fresh)
    with boot(fresh, 8) as run:
        assert "VantFS v6" in run("df") and not run("write file ok")
    fsck(fresh)
    print("v5 to v6 migration, persistence and recovery passed", flush=True)


def check_peak(run):
    info = run("fetch")
    print(info, flush=True)
    peak = int(re.search(r"Stack watermark (\d+) B", info)[1])
    pages = int(re.search(r"Peak allocation (\d+) pages", info)[1])
    current = int(re.search(r"In use +(\d+) pages", info)[1])
    assert 0 < peak < 16384 and current <= pages < 2048


def third_index(tmp):
    # Crossing the v5 size limit exercises the deepest v6 edit and read.
    sys.path.insert(0, str(ROOT/"tools"))
    from fsck import default_attrs, rebuild, v6
    sys.path.pop(0)
    disk = tmp/"third.img"
    limit = 62 << 20
    nodes = {1: (0, 1, b"large", b"A"*limit, default_attrs(1))}
    data, size = rebuild(nodes, 64 << 20, 6)
    with disk.open("xb") as out:
        out.write(data)
        out.truncate(size)
    del data
    with boot(disk, 8, boot_timeout=180) as run:
        assert not run("append large end")
        assert "1048576" in run("bench large")
        check_peak(run)
    generation, files = v6(disk.read_bytes(), 1)
    assert generation == 1 and files[1][3] == nodes[1][3]+b"end\n"


def depth_test(tmp):
    disk = tmp/"deep.img"
    create(disk)
    with boot(disk, 8) as run:
        for i in range(1, 130):
            assert not run("mkdir d") and not run("cd d")
            if i in (64, 65, 128, 129):
                assert run("pwd") == "/d"*i+"\n"
        assert not run("write note retained")
        assert not run("cp note /copy")
        assert run("cat /copy") == "retained\n"
        assert "Both tasks exited" in run("demo")
        check_peak(run)
    with boot(disk, 8) as run:
        assert run("cat " + "/d"*129 + "/note") == "retained\n"
    fsck(disk)


def check(tmp):
    depth_test(tmp)
    third_index(tmp)
    migration_v6(tmp)
    console_test(tmp)
    cache_test(tmp)
    last_sector(tmp)
    hardware(tmp)
    big = tmp/"big.img"
    subprocess.run([sys.executable, ROOT/"tools/mkfs.py", big, "--sectors", "2097152"], check=True)
    with boot(big, 8) as run:
        assert "2097150/2097152" in run("df")
        result = run("write hello large")
        assert not result, result
    with boot(big, 8) as run:
        assert run("cat hello") == "large\n"
    fsck(big)
    disk = tmp/"test.img"
    create(disk)
    lines = [f"{i:02} " + "x"*100 for i in range(13)]
    data = "".join(line + "\n" for line in lines)
    with boot(disk, 8) as run:
        assert run("pwd") == "/\n"
        assert "VantFS v5" in run("df")
        assert run("mounts") == "raw /\n"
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
        assert "pages 0 " in run("cache clear")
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
    with boot(None, 512, status="Disk: unavailable") as run:
        assert run.prompt == "vantcore> "
        assert "No filesystem" in run("ls")
        assert not run("color off") and run.raw.endswith(b"\nvantcore> ")
        assert not run("color on") and run.raw.endswith(b"\x1b[0m> ")
        assert "No filesystem" in run("stat /")
        assert "RAM       512 MiB" in run("fetch")
        assert "Both tasks exited" in run("demo")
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
        assert "70/58368" in run("df")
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
    upgrade_v3(tmp)
    metadata(tmp)
    print("VantFS tests passed")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        if sys.argv[1:] == ["--cache"]:
            cache_test(pathlib.Path(tmp))
        else:
            check(pathlib.Path(tmp))
