"""Read-only MQ-Pro preflight and optional UART transcript check."""
import argparse
from pathlib import Path
import re
import struct
import sys

ROOT = Path(__file__).resolve().parents[1]
BOARD = "MangoPi MQ-Pro"
ENTRY = 0x40200000


def check_image(image, elf):
    if (len(elf) < 64 or elf[:6] != b"\x7fELF\x02\x01" or
            struct.unpack_from("<H", elf, 18)[0] != 243 or
            struct.unpack_from("<Q", elf, 24)[0] != ENTRY):
        raise ValueError("Expected a little-endian RV64 ELF at 0x40200000")
    if (len(image) < 64 or image[48:56] != b"RISCV\0\0\0" or
            image[56:60] != b"RSC\x05" or
            struct.unpack_from("<IIQQQI", image) != (0x0400006f, 0, 0x200000, len(image), 0, 2)):
        raise ValueError("Unexpected Image header or length")
    phoff = struct.unpack_from("<Q", elf, 32)[0]
    stride, count = struct.unpack_from("<HH", elf, 54)
    end = 0
    for i in range(count):
        kind, _, pos, va, pa, size, mem, _ = struct.unpack_from("<II6Q", elf, phoff+i*stride)
        if kind != 1:
            continue
        off = pa - ENTRY
        if (va != pa or off < 0 or size > mem or off+mem > len(image) or
                image[off:off+size] != elf[pos:pos+size] or any(image[off+size:off+mem])):
            raise ValueError("Image and ELF load segments disagree")
        end = max(end, off+mem)
    version = re.search(r'#define VERSION "([^"]+)"', (ROOT/"include/console.h").read_text())
    banner = f"Vantcore {version[1]} | RV64 | {BOARD}"
    if end != len(image) or banner.encode() not in image:
        raise ValueError("Wrong board, version or memory layout")
    return banner


def check_log(text, banner):
    # Report the last complete milestone of the most recent kernel boot.
    text = re.sub(r"\x1b\[[0-9;]*m", "", text.replace("\r", ""))
    start = text.rfind(banner)
    if start < 0:
        raise ValueError(f"No matching kernel banner. Check UART and U-Boot. Expected {banner}")
    rest = text[start:]
    last = banner
    for marker in ("hart 0 | BSS OK | DTB magic OK", "Breakpoint resumed", "Timer: 100 ticks",
                   "Physical pages: OK", "Sv39: translation OK", "U-mode: OK",
                   "Disk: unavailable", "vantcore>"):
        before, found, rest = rest.partition(marker)
        if not found or "Fatal trap" in before:
            raise ValueError(f"Last confirmed: {last}. Next expected: {marker}")
        last = marker
    if "Fatal trap" in rest or "Task test failed" in rest:
        raise ValueError("Error after entering the shell. Inspect the UART log.")
    print("UART milestones through the shell prompt found. Storage was unavailable.")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--log", type=Path, help="saved UART log from the same build")
    args = parser.parse_args()
    image = (ROOT/"vantcore-mqpro.Image").read_bytes()
    banner = check_image(image, (ROOT/"vantcore-mqpro.elf").read_bytes())
    print(banner)
    print(f"ELF and Image match: {len(image)} bytes at {ENTRY:#x}..{ENTRY+len(image)-1:#x}")
    if args.log:
        check_log(args.log.read_text(encoding="utf-8", errors="replace"), banner)
    else:
        print("Static checks only. Physical boot not tested.")


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, struct.error) as error:
        sys.exit(f"mqpro: {error}")
