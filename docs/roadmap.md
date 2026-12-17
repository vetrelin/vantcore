# Vantcore roadmap

The current version is 0.6.9.5. See the [version history](history.md) for earlier milestones. We test on physical boards as hardware becomes available.

| Version | Work |
| --- | --- |
| 0.6.5 | Implemented a VantFS read cache of up to 16 KiB and [measured memory usage and repeated read performance](../README.md#repeated-read-performance) in QEMU |
| 0.6.6 | Implemented [GPT and MBR support](../README.md#partitions-and-mount-points) and verified four mounted volumes with independent caches in QEMU |
| 0.6.7 | Added [a path prompt and optional colors](../README.md#serial-console), tested [VantFS under load and after simulated power loss](../README.md#stress-and-recovery-tests), and [compared space usage with ext4](../README.md#vantfs-and-ext4-space-usage) |
| 0.6.8 | [Reduced memory use on empty volumes, mount work and redundant sector writes](../README.md#vantfs-on-small-boards) |
| 0.6.9 | Added VantFS v6, 8 GiB volumes, 1 GiB files and [migration from v5](../README.md#verification-and-migration) |
| **0.6.9.5** | [Reviewed scaling limits and sector ownership](review-0.6.9.5.md), removed repeated ancestry walks, fixed deep `pwd`, isolated file tables and measured stack and page use |
| 0.6.10 | Implement persistent read-only snapshots and file recovery, including mount-time ownership checks, a memory budget and safe deletion on full volumes |
| 0.6.11 | Explore rollback, reflinks and sparse files |
| 0.6.12 | Evaluate optional compression and flash write reduction |
| 0.6.13 | Test integrity, recovery and performance against ext4 under comparable workloads |
| 0.7 | Load external `.vnt` applications |
| 0.8 | Implement a general-purpose scheduler, processes and address spaces. Synchronize file operations and test concurrent removal |
| 0.9 | Develop drivers for physical hardware, including the microSD controller, and test on the MQ-Pro |
| 1.0 | Stabilize the kernel and its programming interface |
| 1.1–1.2 | Goals still to be agreed on |

The kernel prioritizes low memory usage, reliable storage, and support for building different distributions. Vantcore Desktop is a separate development effort.

## Goals for 1.0

The goal is a general-purpose kernel with capabilities comparable to Linux 1.0 and a small memory footprint. We propose running the following end-to-end checks on the same build.

- Boot on a physical board, mount a disk, and run an external program.
- Run several independent processes, pass data through a pipe, wait for the processes to exit, and reclaim their memory. Verify that a failure in one process leaves the others running.
- Test file access as different users, data integrity when the disk fills up, and recovery after an interrupted write.
- Test network communication through sockets and TCP/IP. Networking still needs a dedicated milestone and a choice of device.
- Record memory usage, latency, throughput, and test conditions. Use the same workload and comparable hardware for the ext4 comparison.

These are proposed readiness criteria. Completing the current milestones alone will not establish that the kernel meets them. [VantFS snapshots](vantfs.md#snapshot-design) are planned for 0.6.10. Future milestones are provisional.
