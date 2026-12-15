"""Integration test: fresh raw disk, separate QEMU processes, no user image."""
import contextlib
import pathlib
import queue
import struct
import subprocess
import sys
import tempfile
import threading
import time

ROOT = pathlib.Path(__file__).resolve().parents[1]


@contextlib.contextmanager
def boot(disk, memory=128, kernel="vantcore.elf", status="VantFS mounted at /"):
    cmd = ["qemu-system-riscv64", "-M", "virt", "-m", f"{memory}M",
           "-smp", "1", "-bios", "default", "-kernel", kernel,
           "-display", "none", "-monitor", "none", "-serial", "stdio"]
    if disk:
        cmd += ["-global", "virtio-mmio.force-legacy=false",
                "-drive", f"file={disk},format=raw,if=none,id=disk0",
                "-device", "virtio-blk-device,drive=disk0"]
    with subprocess.Popen(cmd, cwd=ROOT, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                          stderr=subprocess.STDOUT, bufsize=0) as vm:
        output = queue.Queue()

        def reader():
            while data := vm.stdout.read(4096):
                output.put(data)

        threading.Thread(target=reader, daemon=True).start()

        def run(line=None):
            if line is not None:
                for ch in line + "\r":
                    vm.stdin.write(ch.encode())
                    if sys.platform == "win32":
                        time.sleep(.015)
            data = b""
            deadline = time.monotonic() + 10
            while not data.endswith(b"vantcore> "):
                try:
                    data += output.get(timeout=max(0, deadline-time.monotonic()))
                except queue.Empty:
                    raise AssertionError((line, data[-700:]))
            text = data.decode().replace("\r", "").removesuffix("vantcore> ")
            if line is None:
                return text
            assert text.startswith(line + "\n"), text
            return text[len(line)+1:]

        try:
            log = run()
            assert "U-mode: OK" in log and status in log, log
            print(memory, kernel, status, flush=True)
            yield run
        finally:
            vm.kill()
            vm.wait()


def create(path):
    subprocess.run([sys.executable, ROOT/"tools/mkfs.py", path], check=True)


def check(tmp):
    disk = tmp/"test.img"
    create(disk)
    lines = [f"{i:02} " + "x"*100 for i in range(13)]
    data = "".join(line + "\n" for line in lines)
    with boot(disk, 8) as run:
        assert run("pwd") == "/\n"
        assert not run("mkdir docs")
        assert "Already exists" in run("mkdir docs")
        assert not run("cd docs")
        assert not run("touch note")
        assert run("cat note") == ""
        for line in lines:
            assert not run("append note " + line)
        assert not run("touch note")
        assert run("cat ./note") == data
        assert not run("cp note /copy")
        assert "Already exists" in run("cp note /copy")
        assert "Not a directory" in run("cd note")
        assert "Invalid" in run("touch " + "x"*48)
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
        assert "RAM       128 MiB" in info and "In use    8 pages" in info, info
        print(info)
    with boot(disk, 512) as run:
        assert run("cat copy") == "second\n"
        assert run("ls") == "copy\n"
        assert "Both tasks exited" in run("demo")
        print(run("fetch"))
    raw = bytearray(disk.read_bytes())
    latest = max((0,4096), key=lambda i: struct.unpack_from("<I",raw,i+8)[0])
    raw[latest+128] ^= 1
    disk.write_bytes(raw)
    with boot(disk) as run:
        assert run("cat copy") == "first\n"
    raw[4096-latest+128] ^= 1
    disk.write_bytes(raw)
    with boot(disk, status="Disk: invalid VantFS") as run:
        assert "No filesystem" in run("touch x")
    assert disk.read_bytes() == raw
    with boot(None, status="Disk: unavailable") as run:
        assert "No filesystem" in run("ls")
    small = tmp/"small.img"
    create(small)
    with small.open("r+b") as f:
        f.truncate(17*512)
    with boot(small) as run:
        assert not run("write a kept")
        assert "No space" in run("write a replaced")
        assert run("cat a") == "kept\n"
    with boot(small) as run:
        assert run("cat a") == "kept\n"
        for i in range(62):
            assert not run(f"touch f{i}")
        assert "No space" in run("touch extra")
        assert not run("rm f0")
        assert not run("touch extra")
    print("VantFS tests passed")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        check(pathlib.Path(tmp))
