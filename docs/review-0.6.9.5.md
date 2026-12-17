# 0.6.9.5 code review

[Roadmap](roadmap.md) · [Source under review](https://github.com/vetrelin/vantcore/tree/075495bbb513e797c8d964991a7e5b28edb8187c)

**Status:** Initial findings against 0.6.9. The review milestone is open. The kernel and disk formats are unchanged.

The block device interface lets the same driver run in the native tests and in QEMU. Keep that boundary and the existing commit order. The first change needed for snapshots is a rule for when a sector may be reused. A second root alone cannot preserve a file.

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

## Findings and acceptance checks

### Before snapshots — sector lifetime

[Retiring replaced blocks](https://github.com/vetrelin/vantcore/blob/075495bbb513e797c8d964991a7e5b28edb8187c/fs/vantfs.c#L522-L528), [truncating files](https://github.com/vetrelin/vantcore/blob/075495bbb513e797c8d964991a7e5b28edb8187c/fs/vantfs.c#L734-L749) and [removing nodes](https://github.com/vetrelin/vantcore/blob/075495bbb513e797c8d964991a7e5b28edb8187c/fs/vantfs.c#L866-L883) can all return sectors to the allocator. This is correct for a single live tree. A snapshot would need to retain data, indexes, names and directory metadata across all of these paths.

- [ ] Trace every release path, including failed staged copies. Distinguish unpublished allocations from blocks reachable through a committed root.
- [ ] Test overwrite, truncate, rename and unlink followed by forced sector reuse. Verify the retained tree byte for byte after remount. Repeat with failed flushes and insufficient free space.
- [ ] Budget memory before choosing a snapshot representation. A second full bitmap for an 8 GiB volume could require another 2 MiB plus pointers. Measure peak usage on an 8 MiB guest and test allocation failure without changing the source disk.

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

- [ ] Add permanent tests at depths 64 and 65. Make the path behavior consistent without an unbounded kernel stack or invalidating existing disks.
- [ ] Avoid rechecking validated ancestors. Retain tests for cycles, missing parents and non-directory parents. Report both step counts and extra pages.

### Before external applications and background tasks

The [VFS](https://github.com/vetrelin/vantcore/blob/075495bbb513e797c8d964991a7e5b28edb8187c/fs/vfs.c#L5-L14) shares the current directory and selected volume. [Removal](https://github.com/vetrelin/vantcore/blob/075495bbb513e797c8d964991a7e5b28edb8187c/fs/vfs.c#L453-L466) assumes no live user handles. The [task runner](https://github.com/vetrelin/vantcore/blob/075495bbb513e797c8d964991a7e5b28edb8187c/kernel/tasks.c#L51-L77) runs two built-in tasks, and [address translation](https://github.com/vetrelin/vantcore/blob/075495bbb513e797c8d964991a7e5b28edb8187c/arch/riscv/sv39.c#L35-L39) switches a single user stack mapping. These assumptions fit the foreground shell.

- [ ] Give each process a working directory and identity. Test two tasks using identical relative paths on different volumes.
- [ ] Define how open handles survive deletion and node reuse before exposing concurrent removal. An old descriptor must never silently refer to a replacement file.
- [ ] Check stack high-water usage on the deepest file and trap paths. The 16 KiB stack reservation alone cannot establish headroom.
- [ ] Record physical UART, timer, memory and task results separately from QEMU. The MQ-Pro still needs a storage driver for on-board filesystem tests.

Close this milestone after recording test results and decisions for the open items. Track work that depends on later features under its target version. Physical hardware results remain pending until a board is available.
