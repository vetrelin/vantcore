# Contributing to Vantcore

You can help by testing a board, reproducing a bug, improving the documentation, or submitting a patch. The [roadmap](docs/roadmap.md) lists planned work and the [platform table](README.md#platforms) shows what has been tested.

## Report a result

For physical hardware, use the [board test template](https://github.com/vetrelin/vantcore/issues/new?template=board-test.md). Successful boots are useful too. Include the board revision, kernel commit, bootloader, and the last message you saw. Remove private information from UART logs before posting.

For a QEMU issue, [search existing reports](https://github.com/vetrelin/vantcore/issues) first. Include the QEMU version, machine, RAM size, kernel format (ELF or Image), steps to reproduce, and expected and actual output. For storage bugs, say whether you used a fresh image or migrated an older one.

## Build and test

Use GNU Make, the `riscv64-unknown-elf-` GCC toolchain with binutils, `qemu-system-riscv64`, and Python 3.9 or later. The storage tests also need a native C compiler. On Windows with MinGW, use `mingw32-make` in place of `make`.

<details>
<summary>Build and boot in QEMU</summary>

Run these commands from the repository root.

```sh
make
make run
```

Wait for `vantcore:/>`, then try `fetch` and `df`. Use `color off` if your terminal shows escape sequences. Without a mounted volume the prompt is `vantcore>`. Press Ctrl+A, then X to quit. The interactive launcher reuses its disk image. Use the automated tests below for experiments that need disposable disks.

</details>

<details>
<summary>Run the checks relevant to your change</summary>

```sh
make test
make test-storage
make test-partitions
make check-mqpro
# Linux with e2fsprogs
python3 tests/compare.py
```

- [Integration tests](tests/fs.py) boot QEMU with temporary images and check persistence, migration, and recovery. The `test` target also runs the MQ-Pro build check.
- [Storage tests](tests/storage.c) run the filesystem driver on the host with a simulated block device. They exercise interrupted writes, power loss between flushes, cache behavior, and allocation under load.
- The [space comparison](tests/compare.py) builds disposable VantFS and ext4 images and verifies their contents. It runs without root privileges. Use `--vantfs-only` for a local check without e2fsprogs. The [Linux workflow](.github/workflows/storage.yml) runs both formats.
- [Partition tests](tests/partitions.py) run on disposable MBR and GPT disks in QEMU. They cover volume isolation, cross-volume copies, and malformed tables.
- [MQ-Pro checks](tools/mqpro.py) compare the ELF and Image files. A physical boot requires a separate [hardware test](boards/mqpro/README.md).

</details>

## Add a board port

Start with the board-specific files in [boards/virt](boards/virt) and [boards/mqpro](boards/mqpro). Keep the memory layout, UART setup, and disk driver in the board directory. Register the target in the [Makefile](Makefile). Document the bootloader, device tree, load addresses, and how to capture serial output. Mark the port as experimental until a physical boot has been verified.

## Submit a pull request

1. Fork the repository and create a branch from `main`. Keep each patch focused on one change.
2. Follow the surrounding code style. Write comments, documentation, and commit messages in English. Include a regression test for bug fixes when possible.
3. For kernel changes, repeat the [memory measurements](README.md#memory-and-system-load). Distinguish reserved memory from allocated pages and report guest RAM, firmware, and emulator overhead separately. State the workload and measurement interval for performance results.
4. Open a pull request against `main`. Explain the problem, what changed, and how you tested it. Separate emulator results from physical board results and mention any checks you could not run. Leave generated binaries, disk images, and local logs out of the patch.
