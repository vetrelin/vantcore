"""Create a new partitioned test disk containing empty VantFS v5 volumes."""
import argparse
import struct
import uuid
import zlib

from mkfs import empty_root

SECTOR = 512
ALIGN = 2048
TYPE = uuid.UUID("576c297b-df9a-47ef-adbe-2358b46976e2").bytes_le


def create_disk(path, layout, sizes):
    if layout not in ("mbr", "gpt") or not 1 <= len(sizes) <= 4:
        raise ValueError("choose mbr or gpt and one to four volume sizes")
    roots = [empty_root(size) for size in sizes]
    starts = []
    end = ALIGN
    for size in sizes:
        starts.append(end)
        end += (size + ALIGN - 1) // ALIGN * ALIGN
    sectors = end + (ALIGN if layout == "gpt" else 0)
    mbr = bytearray(SECTOR)
    mbr[510:] = b"\x55\xaa"

    def entry(slot, kind, start, length):
        struct.pack_into("<B3sB3sII", mbr, 446 + 16*slot, 0, b"\x00\x02\x00",
                         kind, b"\xff\xff\xff", start, length)

    if layout == "mbr":
        for i, (start, size) in enumerate(zip(starts, sizes)):
            entry(i, 0x83, start, size)
    else:
        entry(0, 0xee, 1, sectors-1)
        array = bytearray(128*128)
        guid = uuid.uuid4().bytes_le
        for i, (start, size) in enumerate(zip(starts, sizes)):
            struct.pack_into("<16s16sQQQ72s", array, 128*i, TYPE, uuid.uuid4().bytes_le,
                             start, start+size-1, 0, f"VantFS {i+1}".encode("utf-16le"))

        def header(here, other, entries):
            data = bytearray(SECTOR)
            struct.pack_into("<8sIIIIQQQQ16sQIII", data, 0, b"EFI PART", 0x10000, 92,
                             0, 0, here, other, 34, sectors-34, guid, entries, 128, 128,
                             zlib.crc32(array))
            struct.pack_into("<I", data, 16, zlib.crc32(data[:92]))
            return data

    with open(path, "xb") as disk:
        disk.truncate(sectors * SECTOR)
        disk.write(mbr)
        if layout == "gpt":
            disk.write(header(1, sectors-1, 2))
            disk.write(array)
            disk.seek((sectors-33)*SECTOR)
            disk.write(array)
            disk.write(header(sectors-1, 1, sectors-33))
        for start, root in zip(starts, roots):
            disk.seek(start*SECTOR)
            disk.write(root * 2)
    return starts


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("path")
    cli.add_argument("layout", choices=["mbr", "gpt"])
    cli.add_argument("sectors", type=int, nargs="+", help="volume sizes in 512-byte sectors")
    args = cli.parse_args()
    try:
        create_disk(args.path, args.layout, args.sectors)
    except (OSError, ValueError) as error:
        cli.error(str(error))
