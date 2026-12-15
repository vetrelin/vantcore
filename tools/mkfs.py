"""Create a new, empty 4 MiB VantFS v1 disk. Never overwrite an existing file."""
import sys

with open(sys.argv[1], "xb") as disk:
    disk.truncate(4 * 1024 * 1024)
    for position in (0, 4096):
        disk.seek(position)
        disk.write(b"VFS1")
