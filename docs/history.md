# Vantcore from first boot to 0.6.9.5

| Milestone | What changed | Scope and limitations |
| --- | --- | --- |
| First boot | [RV64 startup](../arch/riscv/start.S), stack setup, BSS clearing, handoff from OpenSBI, [UART](../boards/virt/console.c), and a boot banner check | QEMU virt, one hart |
| 0.2 | [Exceptions and timer](../arch/riscv/trap.c), resuming after a test breakpoint, and waiting for interrupts | Target frequency of 100 Hz |
| 0.3-dev | [MQ-Pro build](../boards/mqpro/README.md), ELF and Image boot paths, [interactive shell](../kernel/shell.c), [fetch](../kernel/fetch.c), and a Windows launcher | Only the build artifacts were checked for the MQ-Pro |
| 0.4-dev and 0.4 | [Physical pages](../kernel/memory.c), memory accounting, [Sv39](../arch/riscv/sv39.c), and a test mapping one page at two addresses | One contiguous memory region and a shared page table |
| 0.5 | [Task preemption](../kernel/tasks.c), U-mode execution, system calls, and stopping a task on an access fault | Two built-in tasks with separate stacks |
| 0.6 | [VirtIO Block](../boards/virt/disk.c), [VFS](../fs/vfs.c), VantFS, directories, file descriptors, copying, and persistent files across boots | One root volume |
| 0.6.1 | VantFS v2, checksums, [recovery](../tools/fsck.py), [fault injection](../tests/storage.c), and the BSD-2-Clause license | Recovery depends on the integrity of the remaining blocks |
| 0.6.2 | VantFS v3, inline storage for small files, and [making a copy visible](../user/demo.c) only after successful completion | The destination name must be unused |
| 0.6.3 | VantFS v4, UID, GID, permissions, timestamps, symbolic links, atomic moves, and [MQ-Pro checks](../tools/mqpro.py) | The shell can test permissions. User login is still pending |
| 0.6.3.1 | [DTB parsing](../kernel/hardware.c), model, ISA, hart count, and counter frequency | UART and VirtIO addresses are set at build time |
| 0.6.4 | [VantFS v5](vantfs.md), on-demand bitmaps and indexes, and up to 58,368 nodes | Volumes up to 1 GiB and files up to 62 MiB |
| 0.6.5 | [Read cache](../fs/vantfs.c), [diagnostics](../kernel/files.c), and [cache benchmarks](../tests/fs.py) | Up to 16 KiB of buffers, synchronous writes, and the same v5 disk format |
| 0.6.6 | [MBR and GPT scanning](../fs/partition.c), [mount points](../fs/vfs.c), per-volume caches, and [cross-volume tests](../tests/partitions.py) | One disk, up to four mounted VantFS volumes, no live remounts |
| 0.6.7 | [Working directory and colors over UART](../README.md#serial-console), [stress and power loss tests](../tests/storage.c), and an [ext4 space comparison](../README.md#vantfs-and-ext4-space-usage) | Offline image comparison and simulated failures. The disk format remains v5 |
| 0.6.8 | [Lazy sector bitmaps, faster empty mounts and reuse of unchanged sectors](../README.md#vantfs-on-small-boards) | VantFS v5, measured on a simulated disk and in QEMU |
| 0.6.9 | [VantFS v6](vantfs.md), a third file index level, on-demand bitmap pointers and [v5 migration](../tools/fsck.py) | 8 GiB volumes and 1 GiB files. The launcher defaults to v5 |
| 0.6.9.5 | [Code review and fixes](review-0.6.9.5.md), linear directory ancestry checks, full `pwd` output, per-task file contexts, open-file protection and peak memory diagnostics | Disk formats are unchanged. Retained blocks are modeled in native tests only |

[Test conditions and resource usage](../README.md#memory-and-system-load) · [Roadmap](roadmap.md)
