# 0.6.9.5 code review

[Roadmap](roadmap.md) · [Source under review](https://github.com/vetrelin/vantcore/tree/075495bbb513e797c8d964991a7e5b28edb8187c)

**0.6.9.5 results** · The kernel now checks directory ancestry in linear time, handles deep working directories and keeps open files and working directories from being reused. VantFS v5 and v6 remain compatible. The walkthrough below describes the original 0.6.9 build. Its addresses and line links refer to that revision.

The block device interface lets the same driver run in native tests and in QEMU. The commit order has stayed the same. A snapshot needs an ownership rule for every sector reachable through the saved root. A second root alone cannot preserve a file.

## Follow one write

1. [Startup](https://github.com/vetrelin/vantcore/blob/075495bbb513e797c8d964991a7e5b28edb8187c/arch/riscv/start.S#L17-L28) sets the stack pointer, clears the zero-initialized data section and calls [kmain](https://github.com/vetrelin/vantcore/blob/075495bbb513e797c8d964991a7e5b28edb8187c/kernel/main.c#L19-L66). In the QEMU build the section spans `0x80209050` to `0x80209fa0`, excluding the end address. Each `sd` stores eight zero bytes, so this build executes 490 stores in the loop.
2. [Physical memory](https://github.com/vetrelin/vantcore/blob/075495bbb513e797c8d964991a7e5b28edb8187c/kernel/memory.c#L37-L59) supplies zeroed pages. [Sv39](https://github.com/vetrelin/vantcore/blob/075495bbb513e797c8d964991a7e5b28edb8187c/arch/riscv/sv39.c#L41-L81) sets up address translation and checks that two addresses reach the same page. The kernel runs the task checks, looks for a disk and starts the shell.
3. [UART input](https://github.com/vetrelin/vantcore/blob/075495bbb513e797c8d964991a7e5b28edb8187c/boards/virt/console.c#L11-L15) delivers characters to the [shell](https://github.com/vetrelin/vantcore/blob/075495bbb513e797c8d964991a7e5b28edb8187c/kernel/shell.c#L42-L102). For `write note ok`, [the command handler](https://github.com/vetrelin/vantcore/blob/075495bbb513e797c8d964991a7e5b28edb8187c/kernel/files.c#L183-L189) appends a newline. The [VFS](https://github.com/vetrelin/vantcore/blob/075495bbb513e797c8d964991a7e5b28edb8187c/fs/vfs.c#L467-L484) resolves the path, checks permissions and selects creation or replacement.
4. [VantFS](https://github.com/vetrelin/vantcore/blob/075495bbb513e797c8d964991a7e5b28edb8187c/fs/vantfs.c#L734-L749) fits all three bytes inside the inode. On replacement it writes a new inode and directory group, flushes them, writes the alternate root and flushes again. [Publication](https://github.com/vetrelin/vantcore/blob/075495bbb513e797c8d964991a7e5b28edb8187c/fs/vantfs.c#L539-L600) then releases replaced sectors. The [VirtIO driver](https://github.com/vetrelin/vantcore/blob/075495bbb513e797c8d964991a7e5b28edb8187c/boards/virt/disk.c#L31-L76) handles individual requests.

<details>
<summary>Reproduce the write on a disposable disk</summary>

Use a fresh filename. Stop if creation fails. The example uses QEMU virt with one hart and 8 MiB RAM.

```sh
python3 tools/mkfs.py review.img
make run DISK=review.img QEMU="qemu-system-riscv64 -M virt -m 8M -smp 1 -bios default -nographic"
```

Enter each command at the shell prompt.

```text
write note hi
df
write note ok
df
cat note
stat note
```

In a fresh 4 MiB v5 image, generation 1 became generation 2. Both reported 8,188 free sectors out of 8,192. The four live sectors were two roots, one group and one inode. The file contained `ok` followed by a newline. After shutdown, `python3 tools/fsck.py review.img` found generation 2 in bank 0 and generation 1 in bank 1. Future writes may reuse sectors still referenced by bank 1.

</details>

## Findings in 0.6.9 and results in 0.6.9.5

### Before snapshots — sector lifetime

[Retiring replaced blocks](https://github.com/vetrelin/vantcore/blob/075495bbb513e797c8d964991a7e5b28edb8187c/fs/vantfs.c#L522-L528), [truncating files](https://github.com/vetrelin/vantcore/blob/075495bbb513e797c8d964991a7e5b28edb8187c/fs/vantfs.c#L734-L749) and [removing nodes](https://github.com/vetrelin/vantcore/blob/075495bbb513e797c8d964991a7e5b28edb8187c/fs/vantfs.c#L866-L883) can all return sectors to the allocator. This is correct for a single live tree. A snapshot would need to retain data, indexes, names and directory metadata across all of these paths.

**Release rules in the [driver](../fs/vantfs.c)**

| Operation | When sectors become reusable |
| --- | --- |
| Cancel an unpublished transaction | `cancel` releases only the sectors allocated by that transaction. The old tree still owns its blocks. |
| Replace, move or remove an entry | After the second successful flush, `publish` retires replaced groups and indexes, including empty ones. `retire` releases replaced references. A long name that becomes short has a separate release in `update`. |
| Truncate or unlink | After publication, `tree` walks the old payload and indexes. Unlink also releases the inode and any external name. A traversal error makes the volume read-only. |
| Stage a copy | `append` can retire private intermediates. `finish` either publishes the inode or releases the unpublished tree on close, failed append or failed publication before the root switch. |
| Root write or final flush fails | The committed generation is uncertain. Stop writes and keep both sets of blocks until remount. |

**Retained-root experiment.** The [native harness](../tests/storage.c) saves the headers of a 128-sector disk and records the sectors read during mount validation. Only the test build keeps those sectors allocated when the live tree drops them. The simulated disk rejects any write to a retained sector. No second bitmap or snapshot command ships in the kernel.

The test overwrites part of a 20 KiB indexed file with a 239-byte name, truncates it, renames it and deletes it. It then forces the allocator to wrap around, fills the remaining space with a staged copy and checks that cancellation restores the free count. It repeats with each of the five write and flush boundaries of an inline replacement failing in turn. Every retained sector must still match. Restoring only the saved headers and remounting must recover the original name and all 20 KiB.

**Budget for 0.6.10.** A second full bitmap for 8 GiB costs 512 pages (2 MiB) plus pointers. Two full maps alone would need 1,024 pages. The 8 MiB test guest had 1,008 allocator pages in total. Require a space and memory check before publishing a snapshot. Test rebuilding both ownership sets after reboot, interrupted creation and deletion, recovery and low-memory refusal with an unchanged source. Persisting and recovering a snapshot remain open work for [0.6.10](roadmap.md).

### Directory depth — reproduced on the native driver

[Mount validation](https://github.com/vetrelin/vantcore/blob/075495bbb513e797c8d964991a7e5b28edb8187c/fs/vantfs.c#L462-L490) walks to the root independently for each node. A chain of N directories requires N(N−1)/2 parent steps. Each parent lookup uses the in-memory directory cache. The quadratic count measures CPU work.

| Nested directories | Parent steps | Device reads during mount |
| ---: | ---: | ---: |
| 256 | 32,640 | 266 |
| 512 | 130,816 | 530 |
| 1,024 | 523,776 | 1,058 |

<details>
<summary>Measurement method</summary>

A temporary build of the [native harness](https://github.com/vetrelin/vantcore/blob/075495bbb513e797c8d964991a7e5b28edb8187c/tests/storage.c) used GCC `-O2` on Windows with a 4 MiB v5 memory disk. Create one directory named `d` at each level using `vfs_mkdir` and `vfs_cd`. Reset the device read counter and count executions of `p = parent(p)` inside `validate` during a single remount. Remove the deepest half of the chain and repeat. No timing or physical device performance is inferred from these counts.

</details>

A second test found that `cd` entered level 65 but [pwd](https://github.com/vetrelin/vantcore/blob/075495bbb513e797c8d964991a7e5b28edb8187c/fs/vfs.c#L320-L342) returned `BAD_PATH` there. Level 64 succeeded. The displayed prompt already has a separate length limit.

**Directory checks in 0.6.9.5.** The [mount validator](../fs/vantfs.c) checks each immediate parent first. It then marks directories in the private mount cache while tracing chains, rejects cycles and marks completed chains. A second walk finishes each directory once. It restores all types before exposing the volume. This needs zero extra pages. The [offline checker](../tools/fsck.py) remembers completed ancestors in a set. Name lookup and payload verification have separate costs.

| Depth | First visits | Finishing visits | Device reads | Resident 4 KiB pages |
| ---: | ---: | ---: | ---: | ---: |
| 256 | 256 | 256 | 266 | 3 |
| 512 | 512 | 512 | 530 | 4 |
| 1,024 | 1,024 | 1,024 | 1,058 | 6 |
| 2,200 | 2,200 | 2,200 | 2,272 | 12 |

Run `make test-storage` to reproduce the first-visit, read and page counts. The finishing counts follow from one transition per visited directory. The harness uses one-character names in a repeating alphabet to check output order. It also checks a parent stored after its child, self-links, cycles, missing and out-of-range parents, and file parents with valid checksums.

[`pwd`](../fs/vfs.c) passes at depths 64, 65, 128, 129 and 2,200. Its 128 local IDs occupy 256 bytes. At 2,200 levels it uses two temporary pages. The harness checks cleanup after an I/O error and after refusing the second page. Refusing the first or second allocation during mount leaves the source unchanged and no pages allocated. The prompt still abbreviates long paths.

### Before external applications and background tasks

The [VFS](https://github.com/vetrelin/vantcore/blob/075495bbb513e797c8d964991a7e5b28edb8187c/fs/vfs.c#L5-L14) shares the current directory and selected volume. [Removal](https://github.com/vetrelin/vantcore/blob/075495bbb513e797c8d964991a7e5b28edb8187c/fs/vfs.c#L453-L466) assumes no live user handles. The [task runner](https://github.com/vetrelin/vantcore/blob/075495bbb513e797c8d964991a7e5b28edb8187c/kernel/tasks.c#L51-L77) runs two built-in tasks, and [address translation](https://github.com/vetrelin/vantcore/blob/075495bbb513e797c8d964991a7e5b28edb8187c/arch/riscv/sv39.c#L35-L39) switches a single user stack mapping. These assumptions fit the foreground shell.

**File contexts.** Each [task](../kernel/tasks.c) has a file table with a UID, GID, volume and working directory. `vfs_chdir` changes that table independently of the shell. The native test interleaves two tables opening the same relative path on different volumes, checks permission denial and reads distinct contents. It also closes one descriptor, deletes and recreates the file and verifies that the closed descriptor returns `BAD_FD` before reuse.

**Driver checks.** `load_inode` checks the node number, directory page and occupied slot before loading an inode. A missing slot returns `NOT_FOUND` and an out-of-range ID returns `BAD_PATH`. The native tests also call the driver directly with missing and invalid IDs and check that no writes occur.

**Deletion rule.** `vfs_remove` returns `BUSY` while a live table holds a file, uses a directory as its working directory or has an unpublished copy in that directory. Closing the table releases those references. This policy relies on serialized VFS calls and boot-time mounting. The kernel has no general-purpose concurrent processes yet. Revisit synchronization, address spaces and concurrent removal for 0.7–0.8.

**Memory measurements.** [The integration tests](../tests/fs.py) use disposable images and one RV64 hart. Startup fills the 16 KiB supervisor stack before calling C. `fetch` scans for the deepest changed word and reports the peak number of allocated 4 KiB pages since boot. A matching word or an untouched part of a frame can understate actual use. These observations cannot prove a worst-case stack bound.

| Workload in an 8 MiB QEMU guest | Stack watermark | Peak pages |
| --- | ---: | ---: |
| Create 129 nested directories, print the path, copy a file through U-mode and run two tasks | 6,944 B | 16 |
| Grow a 62 MiB v6 file into the third index level and read through that level | 7,632 B | 16 |

The [RV64 and storage jobs](https://github.com/vetrelin/vantcore/actions/runs/50179504522) ran on Ubuntu 24.04 with GCC 13.2.0 for RV64 and QEMU 8.2.2. Both boots exercise timer traps, a breakpoint, task switching and a deliberate U-mode access fault. The second test reads the resulting disk independently and checks the full file. Run `make test` and `make test-partitions` to repeat the QEMU checks.

**Hardware remains unverified.** `make check-mqpro` compares the ELF segments and Image and checks the banner and entry address. Record UART output, timer progress, memory and task results separately using the [board guide](../boards/mqpro/README.md). The MQ-Pro still needs a storage driver for on-board filesystem tests. Track that work under 0.9.
