---
name: Vantcore board test
about: Report a successful boot or a problem on a physical board
title: "[Board] "
---

<!-- Include the board model and outcome in the title, e.g. "MangoPi MQ-Pro — reached the shell prompt". -->

### Board and build

- Board model and revision, processor, and RAM size
- Vantcore version or commit hash and build target
- Bootloader name and version, and how you started the kernel

### Result

Did you reach the shell prompt (`vantcore>` without storage or `vantcore:/>` with a mounted volume)? If so, which commands did you try and what did they print? If boot stopped, include the last message you saw or mention that there was no output.

### Steps to reproduce

Include the build and boot commands or link to the instructions you followed. Describe any changes to the source code, configuration, or device tree.

### UART log, if available

Which serial terminal and settings did you use? If the colors looked wrong, did `color off` help?

<!-- Remove serial numbers, personal information, and secrets from the log before posting. -->

```text

```
