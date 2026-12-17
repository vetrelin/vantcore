# First boot of Vantcore on the MangoPi MQ-Pro

This experimental port targets the Allwinner D1. It still needs testing on a physical board.

## Preparation

From the project root, run `mingw32-make check-mqpro` on Windows or `make check-mqpro` on Linux. The `vantcore-mqpro.Image` file contains the [RISC-V Image header](https://docs.kernel.org/arch/riscv/boot-image-header.html) and the kernel. Copy it as a regular file to a partition that U-Boot can read. Writing it over the entire card will destroy the existing partition layout.

Start with a board that already boots with OpenSBI and U-Boot in S-mode, supports the [booti](https://docs.u-boot.org/en/latest/usage/cmd/booti.html) command, and has a working UART0 console. The kernel uses the existing port settings. Use a DTB for the MQ-Pro from a working system. The kernel does not use HDMI yet.

## Serial console on the host

First, check the board revision and the [connector schematic](https://mangopi.org/_media/mq-pro-sch-v12.pdf). UART0 requires a USB-to-UART adapter with **3.3 V** logic levels. With power disconnected, wire the pins according to the [MQ-Pro pinout](https://nerves-system-mangopi-mq-pro.hexdocs.pm/readme.html).

| MQ-Pro physical pin | Adapter |
| --- | --- |
| 8, TX0 | RX |
| 10, RX0 | TX |
| 9, GND | GND |

Leave the adapter's VCC wire disconnected. Power the board separately through its normal power connector. Do not use 5 V or RS-232 signal levels. Open the adapter's COM port in a serial terminal. Start with 115200 bit/s, 8N1, and no flow control. The baud rate must match U-Boot. On Windows, run `[System.IO.Ports.SerialPort]::GetPortNames()` in PowerShell to list the ports.

For the first test, use a spare card with a bootable system. Before starting your own kernel, make sure you can see the OpenSBI log and interrupt U-Boot's automatic boot sequence. This test requires no changes to saved variables or board firmware.

## Trial boot

Interrupt autoboot at the U-Boot console and check the environment.

```text
version
help booti
bdinfo
printenv kernel_addr_r fdt_addr_r
mmc list
ls mmc 0:1 /
```

The example below assumes the card appears as `mmc 0:1` and both files are in the partition's root directory. Adjust the device number, partition, and paths to match the output. Both `kernel_addr_r` and `fdt_addr_r` must be set and point to free, non-overlapping RAM regions. Keep the DTB outside the range printed by `make check-mqpro` for your own build. The 0.6.9.5 CI build occupies 0x40200000–0x4020df6f. Stop if the memory map differs or any command fails.

```text
load mmc 0:1 ${kernel_addr_r} /vantcore-mqpro.Image
load mmc 0:1 ${fdt_addr_r} /sun20i-d1-mangopi-mq-pro.dtb
booti ${kernel_addr_r} - ${fdt_addr_r}
```

U-Boot should place the kernel 2 MiB above the start of RAM (0x40000000). The kernel expects hart ID 0 in `a0` and a pointer to the DTB in `a1`. The timer uses the frequency from the DTB with a 24 MHz fallback. UART0 uses address 0x02500000 with a register stride of 4 bytes.

A successful boot starts with `Vantcore 0.6.9.5 | RV64 | MangoPi MQ-Pro`. About a second after `Breakpoint resumed`, expect `Timer: 100 ticks`, `Physical pages: OK`, `Sv39: translation OK`, `U-mode: OK`, `Disk: unavailable`, and `vantcore>`. The kernel has no microSD driver yet. U-Boot reads the card only during boot. The commands above leave the saved U-Boot environment unchanged.

## First checks on the board

The [shell](../../kernel/shell.c) sends ANSI colors over the existing serial connection. Use `color off` for a plain text log and `color on` to restore colors. The prompt will include a working directory once a filesystem is mounted.

Capture the UART log from power-on. When the prompt appears, run `fetch`, `demo`, `fetch`, and `df` in that order. Check that the reported memory matches your board and that `Ticks` increases. After `Both tasks exited`, the `In use` page count should return to its initial value. For this build, `df` should report `No filesystem mounted`. Reboot the board to return to the usual system.

| Last line or event | What to check next |
| --- | --- |
| No output, even from U-Boot | Check the UART wiring, baud rate, and boot process with a known working card |
| U-Boot handed over control but no kernel banner appeared | Check the Image filename, load addresses, and whether the UART0 settings were preserved |
| `Breakpoint resumed` | Check SBI timer and interrupt availability |
| `Timer: 100 ticks` | Check the DTB path, RAM map, and reserved regions |
| `Physical pages: OK` | Check the switch to Sv39 and the UART mapping |
| `Sv39: translation OK` | Check task switching and the return from U-mode |
| `Fatal trap` | Save `scause` and `sepc` along with the ELF file for this build |

The [verification tool](../../tools/mqpro.py) compares the ELF file with the Image header and loadable segments. With `--log`, it also checks the message sequence up to the prompt and reports the last successful stage. Keep the build artifacts for the exact version you booted on the board so you can check the log.

```sh
python3 tools/mqpro.py --log mqpro.log
```

An image check without a log runs on the host and cannot confirm that the kernel booted on a physical board.
