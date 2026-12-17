# <a href="assets/vantcore-light.png#gh-light-mode-only"><img src="assets/vantcore-light.png#gh-light-mode-only" width="80" align="absmiddle" alt=""></a><a href="assets/vantcore.png#gh-dark-mode-only"><img src="assets/vantcore.png#gh-dark-mode-only" width="80" align="absmiddle" alt=""></a> Vantcore

An operating system kernel for RISC-V single-board computers, written in C and assembly.

**0.6.9.5** · RV64 · one hardware thread (hart) · [BSD-2-Clause](LICENSE)

Vantcore is a standalone kernel for low-power boards. Version 0.6.9.5 [improves deep directory handling](docs/review-0.6.9.5.md), protects open files from deletion and reports peak memory use. [VantFS v6](#filesystem) supports volumes up to 8 GiB and files up to 1 GiB. See the [serial console](#serial-console), [stress and recovery tests](#stress-and-recovery-tests), and [space comparison with ext4](#vantfs-and-ext4-space-usage).

The kernel mounts up to four VantFS volumes on one MBR or GPT disk. Existing v5 and v6 images work without conversion. The default launcher still uses v5. [Migration to v6](#verification-and-migration) is optional.

[Testing on hardware](#how-to-contribute) · [Performance and memory measurements](#repeated-read-performance) · [Roadmap](docs/roadmap.md) · [Version history](docs/history.md)

**Vantcore Desktop** is the planned official distribution based on the kernel. It will include a bootloader, a minimal set of packages, and a tiling desktop with keyboard controls and workspaces for boards with 512 MiB of RAM. The choice of bootloader remains open.

## Getting started

On Windows, run [run.cmd](run.cmd) from the project directory. You will need MinGW Make, RISC-V GCC, QEMU, and Python 3. On Linux, use GNU Make and run `make run`. The first run creates a 4 MiB disk image named `vantcore-v5.img`. Subsequent runs reuse the same disk. Git ignores disk images.

If you have `vantcore-v4.img` from 0.6.3.x, `vantcore-v3.img` from 0.6.2, or `vantcore-v2.img` from 0.6.1, the first run checks the old disk and creates a separate v5 image. It prefers v4, then v3, then v2. The original disk stays intact. For a damaged volume or a `vantcore.img` from version 0.6, see [Verification and migration](#verification-and-migration).

<details>
<summary>Check file persistence and repeated reads</summary>

On a fresh volume, wait for `vantcore:/>` and enter these commands one at a time.

```sh
mkdir notes
cd notes
write hello.txt Hello Vantcore
append hello.txt Second line
cp hello.txt /backup.txt
cache clear
cat hello.txt
cache
cat hello.txt
cache
ls /
df
```

After `cd notes`, the prompt should show `vantcore:/notes>`. After the second read, `hits` should increase while `misses` stays the same. Wait for the prompt, press Ctrl+A, then X. Start the kernel again from the same directory. Both `cat /notes/hello.txt` and `cat /backup.txt` should print both lines.

</details>

## Platforms

| Platform | Status in 0.6.9.5 | Checks performed |
| --- | --- | --- |
| QEMU `virt` · RV64 | Working | QEMU 8.2.2 with the default OpenSBI firmware, one hart, ELF with 8 and 512 MiB, Image with 128 MiB. All three configurations passed page allocation, Sv39, task preemption, and access fault handling checks and reached the shell. With 8 MiB, four volumes on each of two temporary disks (MBR and GPT) retained their files after reboot. See [partition tests](#partitions-and-mount-points). |
| MangoPi MQ-Pro · Allwinner D1 | Experimental build | The header and entry address were checked, and the Image matched the loadable ELF segments. A physical board boot is still unverified. There is no microSD driver yet. |

[First boot on the MQ-Pro](boards/mqpro/README.md) · Run `make check-mqpro` to build and verify the kernel file for U-Boot. A complete microSD image is not available yet.

## How to contribute

See the [contributing guide](CONTRIBUTING.md) for build instructions, tests, and how to submit a patch or add support for a board.

If you have a MangoPi MQ-Pro, try [booting Vantcore on your board](boards/mqpro/README.md) and [report the result in GitHub Issues](https://github.com/vetrelin/vantcore/issues/new?template=board-test.md). If you have ported the kernel to another RISC-V board, we would like to hear about that too.

Successful boots and failed attempts are both useful. Include the board model and revision, the kernel version, and how you booted it. Attach the UART log if available. These reports help us keep the compatibility table accurate and identify what each board still needs.

If you are interested in Vantcore, consider giving the repository a **Star** on GitHub. It helps other developers and RISC-V board owners discover the project and join the testing effort.

## How the kernel works

### Boot

In QEMU, OpenSBI passes the hart ID and the device tree blob (DTB) address to the kernel. The [startup code](arch/riscv/start.S) sets up the stack, clears `.bss`, fills the stack with a measurement pattern and calls [kmain](kernel/main.c). The kernel checks the hart ID, the initial boot counter value, and the first four bytes of the DTB. It reads the memory layout from the device tree at boot.

### Serial console

The [UART driver](boards/virt/console.c) waits for the transmitter to become ready before writing each character. On the MQ-Pro, the [UART0 driver](boards/mqpro/console.c) uses the port configured by the bootloader. The port carries boot messages and exception diagnostics. The [shell](kernel/shell.c) accepts lines of up to 1023 bytes over UART. Use Backspace to correct input. The `cp` command runs in U-mode. The other commands are shell built-ins.

The prompt shows the current directory, for example `vantcore:/home/vetrelin>` or `vantcore:/p2/src>`. The [VFS](fs/vfs.c) follows parent links to obtain the physical path, so following a symbolic link shows its target. It caches the visible path until a directory change, a directory rename on the same volume, or a remount. A failed `cd` keeps the previous path. Paths longer than 64 characters show `...` and the last 61 characters. Use `pwd` for the full path. Without a mounted volume the prompt is `vantcore>`.

Both UART drivers carry the same ANSI sequences. The shell uses cyan for the kernel name and symbolic links, green for directories, and red for errors. It resets the color before accepting input. If your terminal displays escape sequences literally, enter `color off`.

| Command | Action |
| --- | --- |
| `ls [path]`, `pwd`, `cd [path]` | List a directory, print the current path, or change directories |
| `mkdir path`, `rmdir path` | Create a directory or remove an empty one |
| `touch path`, `cat path`, `rm path` | Create a file without overwriting an existing one, read a file, or remove it |
| `write path text`, `append path text` | Replace the file contents with a line or append a line |
| `cp source destination` | Copy a file to an unused path. If space runs out, discard the incomplete copy |
| `stat path` | Show type, node number, size, permissions, UID, GID, and modification time. For a symbolic link, show the link itself |
| `chmod 640 path`, `chown UID GID path` | Change permissions or set the owner and group. Follow the final symbolic link |
| `mv source destination` | Move to an unused path without overwriting. To move into a directory, supply the full destination name |
| `ln -s target path`, `readlink path` | Create a symbolic link or display its stored target |
| `id`, `as UID GID command` | Display the current IDs or test one filesystem command with the specified credentials |
| `cache` | For the current volume, show the read cache mode, page count, hits, misses, and evictions |
| `cache on`, `cache off`, `cache clear` | Enable, disable, or keep the current mode. All three release buffers and reset counters on the current volume only. Requires UID 0 |
| `bench path` | Open a file 16 times and read up to 64 KiB from the start each time. Report total bytes, elapsed counter ticks, and counter frequency |
| `mounts` | List mounted partition numbers and paths, or `raw /` for an unpartitioned volume |
| `df` | For the current volume, show the VantFS generation, free sectors, and file and directory count. Displays `read-only` after recovery |
| `demo` | Run two U-mode tasks that take turns printing A and B |
| `help` | List commands |
| `color off`, `color on` | Disable or enable ANSI output for this session. Colors are on at boot |
| `clear` | Clear the ANSI terminal screen or scroll by 24 lines in plain text mode |
| [`fetch`](kernel/fetch.c) | Display the ASCII logo and system information |

`RAM` sums the sizes of all memory banks listed in the DTB, including occupied regions. It shows `unknown` if the data is unavailable. `Kernel` reports the kernel address range including the stack. Firmware supplies the `Hart ID`. `Ticks` counts timer interrupts handled at a target rate of 100 Hz. `Clock` shows seconds from the hardware counter. The kernel [parses the DTB](kernel/hardware.c) before starting the timer. `Model` comes from the root of the tree. `ISA` shows the part of hart 0's ISA string before the first underscore. `Harts` counts available CPU nodes. The kernel targets RV64 and uses only hart 0. The model in the banner identifies the build target.

`Timebase` shows the system counter frequency from `/cpus/timebase-frequency`. The kernel uses it for the timer, clock, and disk timeout. When the DTB lacks this value, the command displays `unknown` and the kernel uses the board's fallback frequency. UART and VirtIO addresses are still set at build time.

### Partitions and mount points

At boot, the [partition scanner](fs/partition.c) checks one VirtIO disk with 512-byte logical sectors. It accepts a raw VantFS v5 or v6 image, up to four primary MBR partitions, or a protective MBR with GPT 1.0, 92-byte headers and 128 entries of 128 bytes each. It checks bounds and overlaps across all entries before mounting anything. GPT requires valid header CRCs, matching primary and backup arrays, and a valid array CRC. Extended and hybrid MBR layouts and automatic GPT repair are unsupported.

The first eligible VantFS volume in table order mounts at `/`. Up to three more appear as `/pN`, where N is the original one-based partition number. The kernel checks the VantFS roots and volume size instead of relying on a partition type to identify the filesystem. It skips GPT entries with attribute bits 1, 60, 62, or 63 set. If an entry named `pN` already exists in the root directory, it stays visible and that partition is skipped. Check `mounts` before writing, especially if a partition was damaged or skipped. Mounts are fixed until reboot.

The [VFS](fs/vfs.c) tracks a volume for each open descriptor and the working directory. From a mounted root, `cd ..` returns to `/`. Use `cp` to copy between volumes. A cross-volume `mv` is rejected. Each [VantFS instance](fs/vantfs.c) has its own allocation maps, directory index, generation, recovery state, and read cache. The single-hart kernel serializes filesystem calls. Simultaneous filesystem calls on multiple harts are unsupported.

<details>
<summary>Try two volumes without changing the default image</summary>

The [image builder](tools/mkparts.py) creates a new file and refuses to overwrite an existing one. Supply one to four volume sizes in 512-byte sectors. Choose either example.

```sh
python3 tools/mkparts.py vantcore-gpt.img gpt 8192 4096
make run DISK=vantcore-gpt.img

python3 tools/mkparts.py vantcore-mbr.img mbr 8192 4096
make run DISK=vantcore-mbr.img
```

At the shell, check that `mounts` lists `p1 /` and `p2 /p2`. Then run the following commands.

```sh
write /note first
cp /note /p2/copy
cd /p2
cat copy
df
cache
cd ..
pwd
```

The copy should contain `first`, `df` should report 4,096 sectors, and `pwd` should print `/`. Boot the same image again to check that both files persist.

</details>

The [partition tests](tests/partitions.py) ran in QEMU with one RV64 hart and 8 MiB of guest RAM. For both MBR and GPT, the tests mounted three v5 volumes and one v6 volume, checked independent caches, copied files in both directions, rebooted, verified each extracted volume, and confirmed that bytes outside the volumes were unchanged. They also checked GPT slot 128, a mount name collision, read-only recovery on one volume while another remained writable, and raw image recovery. Six malformed tables were rejected without writes.

### Filesystem

The [VFS](fs/vfs.c) resolves absolute and relative paths, including `.` and `..`, and tracks the read/write offset for each descriptor. Each task can have up to eight open files across all mounted volumes. Names are case-sensitive and may contain up to 255 printable ASCII characters excluding spaces and `/`. `pwd` prints the full path, even when the prompt shows only its suffix. It keeps 128 directory IDs on the stack and requests a temporary 4 KiB page for each additional 2,044 IDs. An individual input path is still limited to 1,023 bytes.

Each file table inherits the caller's working directory, volume, UID and GID. Relative opens use that table's context. Removing an open file, a working directory or a directory with a pending copy returns `BUSY`. A rename preserves the node number. Filesystem operations still run one at a time on one hart.

[VantFS](fs/vantfs.c) stores up to 58,368 files, symbolic links, and directories in addition to the root. Volumes range from 4 KiB to 1 GiB on v5 and 8 GiB on v6. Both formats use 512-byte sectors. `df` identifies the mounted version. The kernel selects a storage layout based on file size and changes it as the file grows.

| File size | Data layout |
| --- | --- |
| Up to 248 B | Inline in the inode alongside the length and permissions |
| Up to 15.5 KiB | Separate sectors addressed by direct references |
| Up to 992 KiB | One level of indexes |
| Up to 62 MiB | Two levels of indexes. This is the v5 file limit |
| Up to 1 GiB | Three levels of indexes on v6, subject to free space for data and metadata |

On a test disk with 1,920 files of 6 bytes each, data and metadata occupied 7,740 sectors in v2 and 1,980 in v3 and v4. With short names, v5 needs 1,981 sectors. The two root sectors are counted separately. Since v4, names of 216–255 bytes occupy one extra sector. The [format specification](docs/vantfs.md) describes the field layout and write order.

The [read cache](fs/vantfs.c) stores data, index, and metadata sectors after CRC32 verification. A hit requires both the sector number and the expected CRC to match. Before attempting to write to a reallocated sector, the kernel invalidates its old cache entry. There is no write-back caching. At mount time, the kernel releases the buffers and checks the volume directly on the device. It does not track external changes to an already mounted disk.

The kernel allocates buffers in 4 KiB pages for up to 32 sectors of 512 bytes each. The cache stops growing when 16 or fewer free pages remain. If the first page cannot be allocated, reads go directly to the device. When the cache is full, the Clock algorithm skips recently used entries for one pass. Removing the last node releases the buffers. The [diagnostic commands](kernel/files.c) count accesses after mounting. The counters cover only this cache and exclude the root sectors and the separate directory cache.

On modification, the kernel writes new copies of affected sectors and indexes. The rest of the file stays in place. After flushing data to disk, the kernel writes the new root and its generation number to one of the two root sectors and requests a second flush. Only then can it reuse old blocks. A single write is limited to 4 KiB and requires free space for new blocks and metadata.

At mount time, the kernel verifies CRC32 checksums across the entire reachable tree, checks names and directory relationships, and looks for duplicate sector references. If the current tree is corrupt, it tries the previous one. If either header is damaged or the kernel falls back to the previous generation, the volume mounts read-only. If neither tree is valid, the shell starts without a volume. The more data the volume contains, the longer the boot check takes.

Both generations may reference the same sectors. Damage to a shared block can affect both generations. Keep backups on separate storage.

The [VirtIO Block driver](boards/virt/disk.c) uses modern VirtIO MMIO in QEMU and waits for each request to complete. Reads and writes have a two-second timeout. A flush can take up to ten seconds before the driver resets the device and reports a timeout. The [image builder](tools/mkfs.py) syncs the new file before boot so the first guest write does not have to flush the initial allocation. Other boards need a driver implementing the same [block device interface](include/block.h).

### Ownership and paths

The shell starts with UID and GID 0. The `as` command temporarily sets these IDs for one filesystem command, except `cd`. It is a permission testing tool. The kernel has no user accounts, passwords, or supplementary groups yet. Tasks receive a copy of the IDs when their descriptor table is created.

The [VFS](fs/vfs.c) selects the permission bits for the owner, primary group, or others. UID 0 bypasses permission bit checks. On directories, `x` allows traversal, `r` allows listing names, and `w` together with `x` allows creating, deleting, and moving entries. Files retain the `x` bit for a future application loader. New files get mode `0644` and directories get `0755`. The root has fixed permissions. The owner and UID 0 can change the mode. Only UID 0 can change ownership.

`ls` marks symbolic links with `@`. Relative targets resolve from the link's directory and absolute targets from the global root `/`. Resolving a single path can follow up to 16 links. The `rm` and `mv` commands operate on the link itself.

In QEMU, the [timer](arch/riscv/trap.c) reads the Goldfish clock at boot and tracks elapsed time with the hardware counter. In `stat`, `mtime` records data writes and `ctime` records changes to data or attributes, both in Unix seconds. The kernel does not track access times or changes to the parent directory's contents. If the clock is unavailable or an older file's timestamp is unknown, the command displays `unknown`.

<details>
<summary>Test permissions and symbolic links in the shell</summary>

```sh
mkdir work
chown 1000 50 work
as 1000 50 write work/note hello
as 1000 50 chmod 640 work/note
ln -s work/note current
as 42 50 cat current
as 42 50 append current denied
mv work/note work/saved
readlink current
stat work/saved
```

A member of group 50 can read `hello`. Trying to append a line returns `Permission denied`. After the move, `readlink` still prints `work/note`. The file is accessible at its new path and retains its owner and mode.

</details>

### Physical memory

The [page allocator](kernel/memory.c) hands out zeroed 4 KiB pages. It uses a contiguous region of a memory bank after the kernel stack, ending at the first reserved region, the DTB, or the end of the bank, whichever comes first. The allocation bitmap uses one bit per page, with its total size rounded up to 4 KiB. Other banks and regions beyond the first boundary are currently unused.

In `fetch`, `Free` shows the free pages in this region and `In use` counts pages allocated through `page_alloc`. Both counts exclude the kernel reservation and the bitmap itself. In QEMU with a 4 MiB disk and one small file, the 128 MiB configuration had 31,719 free pages after clearing the cache. The 512 MiB configuration had 130,019 free pages after reading the file.

### Virtual memory

The [Sv39 implementation](arch/riscv/sv39.c) builds three-level page tables. Code and constants have read and execute permissions. Data, the stack, free memory, and UART have read and write permissions. The kernel uses 4 KiB pages and 2 MiB superpages in aligned regions.

During boot, the kernel temporarily maps one page at two addresses, writes a value through one address, and checks it through the other. It then removes the temporary mapping and frees the page.

### User tasks

The [scheduler](kernel/tasks.c) runs two instances of the [demo program](user/demo.c) on one hart. On each timer tick, the [context switch code](arch/riscv/switch.S) saves the integer registers and the address at which to resume. The next ready task gets the CPU. The programs do not yield voluntarily.

The tasks share a code page with read and execute permissions only. Each has a separate 4 KiB stack. In the shared Sv39 page table, the kernel exposes only the current stack and program code to U-mode. The `ecall` instruction provides access to the [system calls](include/syscall.h) `open`, `read`, `write`, `commit`, `close`, and `exit`. The kernel checks buffer bounds within the task's stack. The shell waits for the tasks to finish. Loading external applications and running background processes are still unsupported.

The second boot test deliberately makes A try to read kernel memory. The kernel stops A while B continues printing. Both stacks are released after each run.

The [`cp` program](user/demo.c) opens a new file with `OPEN_STAGED` and copies data in 1,024-byte chunks. Until `commit`, the file is accessible only through its write descriptor. The kernel discards the incomplete copy on a read error, insufficient space, or exit before `commit`. If a failure occurs during commit, the file will either be absent or complete after reboot. The command never overwrites an existing file.

### Exceptions

During startup, the kernel executes `ebreak`. The [trap handler](arch/riscv/trap.S) saves the registers and passes the cause and instruction address to C. For the test breakpoint, the kernel prints the address and resumes at the next instruction. For an unexpected kernel-mode exception, it prints the cause (`scause`) and address (`sepc`), then halts.

### Timer and idle time

The [system timer](arch/riscv/trap.c) requests an interrupt from OpenSBI every 10 ms. The handler increments the counter and schedules the next deadline. After 100 interrupts, the kernel checks page allocation and release, then proceeds to the shell prompt. Between interrupts, the CPU executes `wfi` to wait for an event. The timer continues running after boot.

## Memory and system load

We measure the kernel from the start of its code to the top of its stack. This static memory layout includes alignment padding. The table uses the [Linux CI build](.github/workflows/storage.yml) with GCC 13.2.0 and `-Os`. Compiler versions can change the layout.

| Region, bytes | QEMU virt | MQ-Pro |
| --- | ---: | ---: |
| Code and Image header | 29,236 | 28,246 |
| Constants and strings | 4,000 | 3,944 |
| demo and cp code | 270 | 270 |
| Global data | 4,016 | 3,948 |
| Stack reservation | 16,384 | 16,384 |
| Alignment padding | 7,454 | 4,408 |
| **Total** | **61,360** | **57,200** |

`fetch` reports the deepest observed overwrite of the supervisor stack's boot pattern (`Stack watermark`) and the most pages allocated at once since boot (`Peak allocation`). In an 8 MiB QEMU guest, creating 129 nested directories, copying a file and running `demo` reached 6,944 bytes of stack and 16 allocated pages (64 KiB). Growing a v6 file past 62 MiB in a separate boot reached 7,632 bytes and 16 pages. Untouched slots and matching bytes can hide stack use. See the [review](docs/review-0.6.9.5.md) for the test conditions.

The Sv39 page tables and physical page bitmap sit outside this range. In QEMU with 128 or 512 MiB, the tables use 6 pages (24 KiB) and the VirtIO queue uses one page. On a 4 MiB volume with one file, VantFS allocates two pages for the sector bitmap and directory cache. Before the read cache fills, `In use` shows a total of 9 pages (36 KiB). With 512 MiB, reading a small file brings this to 10 pages (40 KiB). The read cache adds 0 to 16 KiB per volume.

The partition scanner temporarily uses one 4 KiB scratch page. The first volume's state is in the static kernel reservation. Each additional mounted volume uses one 4 KiB state page plus its own maps and caches. With 8 MiB of guest RAM and four volumes of 512, 1,024, 256, and 128 sectors, `fetch` reported 10 pages (40 KiB) in use immediately after mounting and 22 pages (88 KiB) after writing and reading one small file per volume. Both MBR and GPT gave the same counts. These totals include page tables and the VirtIO queue.

The sector bitmap uses one page for each 16 MiB disk region in use, up to 64 pages on v5 or 512 pages (2 MiB) on v6. Accessing allocated sectors beyond the first GiB needs one extra 4 KiB pointer page. Empty regions do not allocate bitmap pages at mount. Large, populated volumes take longer to verify and can exhaust memory on small boards. The directory cache uses up to 228 pages. At 64 entries, the kernel tries to build a name index. If memory is insufficient, it keeps using linear search. On a 4 MiB volume with 1,920 files, VantFS uses 40 KiB of dynamic memory immediately after mounting. The `cp` command temporarily needs another 4 KiB for the stack and 4 KiB for the pending copy's metadata.

The separate physical page bitmap takes 4 KiB with 128 MiB of RAM and 16 KiB with 512 MiB. During `demo`, the two stacks temporarily use another 8 KiB.

The earlier OpenSBI 1.7 build reported a separate firmware size of 317 KB. The device tree also lies outside the kernel range. The kernel booted successfully with 8 MiB. The minimum memory requirement remains unknown.

CPU load, power consumption, and the QEMU process's memory usage on the host have yet to be measured. No measurements are available for Vantcore Desktop.

### VantFS on small boards

The [driver](fs/vantfs.c) allocates bitmap pages when it first marks sectors in each 16 MiB region. Mounting an empty volume saves one 4 KiB page. Bitmap pages stay allocated until unmount. On an 8 MiB QEMU guest with four empty partitions, total allocated pages fell from 14 to 10. After writing and reading one small file per partition both versions used 22 pages.

The kernel and `fsck` now reuse checked directory ancestry. In a chain of 1,024 directories the kernel visits each directory once to detect cycles and once to finish it, with no additional pages or device reads. Mount validation skips 256 slots at a time when their directory page is absent. It still checks every referenced sector. In one Windows run with native GCC at `-O2` and a simulated 4 MiB memory disk, 10,000 consecutive empty mounts took 0.834 s on 0.6.7 and 0.131 s on 0.6.8 using `clock()`. This measures the driver loop, excluding device latency and boot.

For an in-place file update, VantFS compares incoming bytes with the verified sector before allocating a replacement. It reuses unchanged data and index sectors. The [driver test](tests/storage.c) overwrote a 4 KiB file with the same bytes and counted three sector writes instead of eleven. Changing one byte in the same 4 KiB request took four writes. Both operations still write the inode, directory group and root, with two flushes. Truncating replacements, including the shell's `write` command, use a fresh data tree. Physical flash wear has yet to be measured.

### Stress and recovery tests

The [native tests](tests/storage.c) link the kernel's VFS and VantFS driver to a simulated 4 MiB disk. The [storage workflow](.github/workflows/storage.yml) runs them with GCC on Linux. Two deterministic workloads ran with the read cache both enabled and disabled. All four runs of 10,000 mixed operations passed. Every 47 iterations and at the end of each run, the test remounted the volume and checked all 20 names, file lengths, and contents against independent byte arrays. Deleting the remaining files and remounting left only the two root sectors allocated.

The driver also passed 65 injected errors during writes, 215 during staged copies, and 30 during renames. A separate power loss test recorded the 14 writes and flushes needed to append 4 KiB to a 15.5 KiB file as it switched to indexed storage. At each step it replayed four scenarios for pending writes. The simulated disk retained all of them, lost all of them, kept alternating sectors, or wrote only the first seven bytes of the last sector. All 56 cases recovered either the old file or the complete update, with the neighboring file intact. A torn root caused a read-only mount. These checks assume the device honors completed flushes. Physical power loss remains untested.

### VantFS and ext4 space usage

The [comparison](tests/compare.py) used fresh 32 MiB images with identical file names and contents on [Ubuntu 24.04 with e2fsprogs 1.47.0](https://github.com/vetrelin/vantcore/actions/runs/50039813493). Each row is a separate image pair. Used space includes filesystem metadata. Growth subtracts the empty image of the same format.

| Files | Bytes per file | VantFS used (KiB) | VantFS growth (KiB) | ext4 used (KiB) | ext4 growth (KiB) |
| ---: | ---: | ---: | ---: | ---: | ---: |
| 0 | 0 | 1 | 0 | 5,172 | 0 |
| 1,024 | 6 | 529 | 528 | 9,288 | 4,116 |
| 256 | 4,096 | 1,157 | 1,156 | 6,200 | 1,028 |
| 8 | 131,072 | 1,045.5 | 1,044.5 | 6,196 | 1,024 |

The [VantFS builder](tools/fsck.py) packs live 512-byte sectors consecutively. The test counts those sectors, including both roots, and reads back both generations. The ext4 image uses a journal, 4 KiB blocks, 4,096 inodes of 256 bytes each, no reserved percentage, and no inline data. The test reads block counts with `dumpe2fs`, runs `e2fsck`, and extracts the files with `debugfs` to check every byte.

VantFS stored the six-byte payloads inside their inodes. In this ext4 configuration each required a separate block. The two larger workloads each held 1 MiB of data and grew less on ext4, which had already allocated its inode table. These offline measurements depend on format settings. They do not measure write latency, throughput, or the temporary space needed for a running filesystem to commit an update.

### Repeated read performance

The [benchmark](tests/fs.py) ran on Vantcore 0.6.7 under Windows with QEMU 11.0.1 `virt`, an ELF kernel, one RV64 hart, 8 MiB of guest RAM, VirtIO Block, and a temporary 4 MiB image. The benchmark ran five pairs of tests, clearing the VantFS cache before each measurement. Each timed interval covered 16 cycles of opening, reading, and closing the same 4 KiB file in 512-byte chunks, totaling 64 KiB. Timing used `rdtime` at 10 MHz with no UART output during the interval.

| Read cache | Median time | Throughput | Hits / misses | Buffers | Total pages allocated |
| --- | ---: | ---: | ---: | ---: | ---: |
| Disabled | 24.500 ms | 2.55 MiB/s | 0 / 288 | 0 | 9 |
| Enabled | 2.089 ms | 29.92 MiB/s | 279 / 9 | 8 KiB | 11 |

A second series of five pairs under the same conditions yielded medians of 31.000 ms with the cache disabled and 2.074 ms with it enabled. Hit and miss counts matched the first series.

The cache holds all eight data sectors and the inode sector. Clearing it brings the count back to 9 pages in use. The host cache was left intact. These results cover repeated reads of a small file in the emulator. The test did not measure writes, sequential reads of large files, or microSD performance.

## Verification and migration

For a partitioned disk, first extract the individual volume to a separate file. The tools below operate on raw volumes only.

The [fsck utility](tools/fsck.py) checks both generations without writing to the source disk. The `--copy` option extracts the latest valid generation to a new file. It preserves v6 and converts older formats to v5. It never overwrites existing files. Migration from v1–v3 assigns files and directories UID and GID 0, default permissions, and unknown timestamps. In VantFS v1, the checksum covers only the directory, so verify file contents after migration.

<details>
<summary>Create a v6 disk or migrate a healthy v5 volume</summary>

Stop QEMU first. Choose one of the first two commands. Each creates a new 128 MiB image. Omit `--sectors` during migration to retain the original capacity. The source must have two readable generations. Only the newest is copied. Keep your original disk and use a 64-bit host with enough RAM for the checker to hold file contents and rebuild the image.

```sh
python3 tools/mkfs.py vantcore-v6.img --version 6 --sectors 262144
python3 tools/fsck.py vantcore-v5.img --to-v6 vantcore-v6.img --sectors 262144

python3 tools/fsck.py vantcore-v6.img
make run DISK=vantcore-v6.img
```

In QEMU with 8 MiB RAM, the [migration test](tests/fs.py) copied a directory, file and symbolic link, appended through the link, rebooted and checked read-only fallback. The [native tests](tests/storage.py) model an 8 GiB disk using a populated prefix and a separate last sector. They check a file growing past 62 MiB and a synthetic 1 GiB file, including its last byte and refusal to append past the limit. These capacity tests do not establish physical board performance.

</details>

<details>
<summary>Check an image or migrate data from earlier versions</summary>

Close QEMU. Each command below is independent.

```sh
# Check the current image
python3 tools/fsck.py vantcore-v5.img

# Migrate data from 0.6 if the new disk does not exist yet
python3 tools/fsck.py vantcore.img --copy vantcore-v5.img

# Manually repeat the automatic upgrade of a healthy 0.6.3 disk
python3 tools/fsck.py vantcore-v4.img --upgrade vantcore-v5.img

# Recover the latest readable generation to a separate file
python3 tools/fsck.py vantcore-v5.img --copy recovered.img
```

`make run` uses `vantcore-v5.img`. If the file already exists, migration is skipped. Automatic migration stops if either generation of the source volume is damaged. Keep the old image and check it with `python3 tools/fsck.py vantcore-v4.img`, substituting the actual filename. To extract a readable generation, use `--copy` with a new filename.

</details>

<details>
<summary>Reproduce the checks</summary>

The 0.6.9.5 checks use Ubuntu 24.04, GCC 13.2.0 for riscv64-unknown-elf with `-Os`, GNU Make and QEMU 8.2.2. Earlier Windows tests used GCC 15.1.0 and QEMU 11.0.1. On Windows with MinGW, substitute `mingw32-make` for `make`.

```sh
make
riscv64-unknown-elf-size -A vantcore.elf
riscv64-unknown-elf-readelf -lW vantcore.elf
make test
make test-storage
make test-partitions
# Linux with e2fsprogs, no mount or root access required
python3 tests/compare.py
# After building, run only the cache checks and five pairs of measurements
python3 tests/fs.py --cache
make run
```

The [integration test](tests/fs.py) uses temporary images and restarts QEMU between runs. It checks prompt updates after moving a parent directory, following a symbolic link, entering a long path, or failing to change directories. It also checks the UART output with colors enabled and disabled. It checks persistence, copying through system calls, handling of insufficient space, recovery from the previous directory, and booting without a disk. It requires Python 3.9 or later. On Windows with the Python Launcher installed, run `py -3 tests/fs.py` after building. The test also covers migration from VantFS v1–v3, recovery to a new file, permissions, symbolic links, timestamps, and retrying a copy after freeing space.

The [driver test](tests/storage.c) builds with the host's standard GCC. See [stress and recovery tests](#stress-and-recovery-tests) for the fault counts and workload. The tests covered cache hits, eviction, stopping cache growth under memory pressure, and uncached reads. Separate checks covered the three v5 storage layout transitions and cache release. On a disk with 906 files, the test deleted every other file, grew the first to 1 MiB, and checked the remaining files after remounting. The driver was also tested with 4,096 files. In QEMU with 8 MiB of RAM, the tests read the last sector of a 1 GiB volume, appended data, rebooted, and deleted the file.

The kernel range starts at the address of the first LOAD segment and ends at the address of the last LOAD segment plus its MemSiz. Debug sections are never loaded into guest RAM.

After the OpenSBI messages, expect the following output. The address varies by build.

```text
Vantcore 0.6.9.5 | RV64 | QEMU virt
hart 0 | BSS OK | DTB magic OK
Breakpoint at 0x0000000080205fac
Breakpoint resumed
Timer: 100 ticks
Physical pages: OK
Sv39: translation OK
Round robin: A B A B A B
Isolation: B B B
U-mode: OK
VantFS mounted at /
Type help for commands.
vantcore:/>
```

To exit, press Ctrl+A, then X.

</details>
