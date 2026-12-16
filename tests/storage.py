"""Build the native storage tests separately from the RV64 kernel."""
import os
import pathlib
import subprocess
import sys
import tempfile

root = pathlib.Path(__file__).resolve().parents[1]
with tempfile.TemporaryDirectory() as tmp:
    exe = pathlib.Path(tmp)/"storage.exe"
    disk = pathlib.Path(tmp)/"empty.img"
    subprocess.run([sys.executable, root/"tools/mkfs.py", disk], check=True)
    subprocess.run([os.environ.get("HOSTCC", "gcc"), "-std=c11", "-O2",
                    "-ffreestanding", "-Wall", "-Wextra", "-Werror", "-Iinclude", "tests/storage.c",
                    "fs/vantfs.c", "fs/vfs.c", "fs/partition.c", "lib/string.c", "-o", exe], cwd=root, check=True)
    subprocess.run([exe, disk], check=True)
