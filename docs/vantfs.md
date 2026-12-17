# VantFS v5 and v6 disk formats

Each sector holds 512 bytes. Integers are little-endian. Every reference consists of two 32-bit values, the sector number relative to the start of the volume and the CRC32 of all 512 bytes in that sector. A pair of zeros means there is no reference. CRC32 matches `zlib.crc32`.

## From the root to a file

Sectors 0 and 1 hold the roots of two generations. A volume contains at least 8 sectors. The upper limit is 2,097,152 sectors for v5 and 16,777,216 for v6. Both valid roots must agree on the format. The driver rejects mixed valid roots. The root addresses the first 32 groups directly and the next 1,792 through indexes. Each group holds 32 entries, for a total of 58,368 entries. The root directory has node number 0 and occupies no entry. Other node numbers follow the formula `1 + 32 * group + slot`, with both indexes starting at zero.

| Structure | Offset | Field |
| --- | ---: | --- |
| Root | 0 | Four bytes containing `VFS5` or `VFS6` |
| | 4 | Root CRC32. Set this field to zero when computing the checksum |
| | 8 | Generation number, 32 bits |
| | 12 | Disk size in sectors, 32 bits |
| | 16 | 16 zero bytes |
| | 32 | 32 direct group references |
| | 288 | 28 references to indexes, each containing 64 group references |
| Group index | 0 | 64 references of 8 bytes each |
| Group entry | 0 | Parent directory number, 16 bits |
| | 2 | Type, 16 bits. 1 for a file, 2 for a directory, 3 for a symbolic link |
| | 4 | CRC32 of the name excluding the null terminator |
| | 8 | Reference to the file or directory inode |
| Inode | 0 | 216 bytes for a null-terminated short name |
| | 216 | Reference to the long name sector, or a pair of zeros |
| | 224 | UID, 32 bits |
| | 228 | GID, 32 bits |
| | 232 | Permissions, 32 bits. Only the lowest 9 bits are used |
| | 236 | 4 zero bytes |
| | 240 | mtime, 64 bits |
| | 248 | ctime, 64 bits |
| | 256 | Length in bytes, 32 bits. Always 0 for directories |
| | 260 | 4 zero bytes reserved for flags |
| | 264 | 248 bytes of data or 31 references |

An unused group entry contains only zeros. Names are unique within a directory. When hashes match, the kernel compares the names themselves. The name lookup cache exists only in RAM.

Names of 216–255 bytes occupy a separate sector containing the full name and a null terminator. The short name field contains only zeros in this case. A symbolic link stores a target path of 1–1,023 bytes without a null terminator. The target may be missing.

Timestamps store Unix time in seconds. Zero means the time is unknown. Migration from v1–v3 assigns UID and GID 0, mode `0644` for files, and `0755` for directories. These entries initially have zero timestamps. The root directory always has UID and GID 0 and mode `0755`.

## Data layout

The file length fully determines how to interpret the last 248 bytes of the inode.

| Size in bytes | Field contents | Data per reference |
| ---: | --- | ---: |
| 0–248 | File contents padded with zeros | — |
| 249–15,872 | References to data sectors | 512 B |
| 15,873–1,015,808 | References to sectors containing 64 data references each | 32 KiB |
| 1,015,809–65,011,712 | References through two index levels with 64 references per index | 2 MiB |
| 65,011,713 to 1,073,741,824 (v6 only) | References through three index levels with 64 references per index | 128 MiB |

All references past the end of the file are zero. Files cannot contain holes, and a sector cannot have multiple owners within one generation. When a file crosses a layout threshold, the kernel moves the existing bytes or references to the start of a new sector. The remaining file blocks stay in place.

## Commit and recovery

1. The kernel reserves free sectors in the in-memory bitmap. It writes the data, affected indexes, inode, and group. Sectors belonging to the active generation remain allocated.
2. After a successful flush, the kernel writes the new root to the other slot and requests another flush.
3. Once the device confirms the write, the kernel switches to the new generation and releases the replaced sectors. If the outcome of the root write is uncertain, the volume becomes read-only until remounted.

Renaming preserves the node number. The group entry stores the parent and name hash. The inode or a separate sector holds the name itself. A single root switch makes all changed sectors visible. The kernel updates the in-memory name index only after the device confirms the write. Moving a directory into its own subtree and replacing another node are prohibited.

With `OPEN_STAGED`, intermediate writes belong only to the file descriptor and leave the root unchanged. The `commit` call checks again that the name is free and makes the file visible in a single generation change. Calling `close` without committing releases the reserved blocks. After a reboot, the kernel rebuilds the allocation bitmap by walking the selected tree.

Generation selection handles wraparound of the 32-bit counter. If the newer tree is corrupt, the kernel checks the previous one. Both generations can reference the same block, and old sectors can be reused. Keep a separate backup of important data.

[Driver](../fs/vantfs.c) · [Image checker](../tools/fsck.py) · [Failure tests](../tests/storage.c)

## Snapshot design

In v5 and v6, the two roots support commits and recovery. Old sectors become available for reuse after a successful write. A named snapshot would need to retain every block reachable from its root until the user deletes it.

The [0.6.9.5 tests](review-0.6.9.5.md) model retained sectors outside the disk format. The proposed first implementation would support one read-only snapshot. A user could take a snapshot before an update, replace several files, and copy an older file back from the snapshot if necessary. Full-volume rollback and writable clones could follow later.

1. In a new format version, store a reference to a separate, immutable, checksummed copy of the snapshot root. Commit snapshot creation and deletion with the same generation switch used for directory changes. The old driver must reject the new format.
2. Validate each tree separately at mount time. Allow shared blocks across trees while continuing to reject duplicate references within a tree. For a single snapshot, try a separate allocation bitmap that grows on demand. On a 1 GiB volume, the additional bitmap would take at most 256 KiB, excluding bookkeeping structures.
3. Retain snapshot blocks when modifying the live tree. Calculate free space from the union of the bitmaps. Reserve enough space to delete the snapshot even on a full volume. Release blocks unique to the snapshot only after the device confirms deletion.
4. Update the image checker and recovery tools to handle both trees. Test failures at every commit step, sector reuse, corruption of one tree, and low memory. Compare mount time and page usage with both v5 and v6.

A snapshot on the same device cannot protect against device failure. Keep a separate copy.
