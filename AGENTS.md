# Vantcore

When changing the version, keep README.md, the kernel banner, and the boot test in sync. Use clear, concise English for repository documentation, code comments, GitHub templates, project updates, and commit messages. Avoid promotional language and decorative icons.

- Keep the short introduction, version, platform table, feature descriptions, and resource section. Put commands for reproducing checks inside `<details>` blocks.
- For each feature, explain what the kernel does, how it works, and its current limits. Link to the relevant source files.
- Distinguish emulators, tested physical boards, and planned ports. Report the conditions and outcome of each run.
- Measure memory again after kernel changes. Report reserved memory, actual usage, firmware, guest RAM, and emulator overhead separately. For load measurements, state the environment and measurement interval. Identify any missing data.
- Vantcore is a standalone kernel. Vantcore Desktop is the planned official distribution with a bootloader, a minimal set of packages, and a desktop for boards with 512 MiB of RAM. The choice of bootloader remains open. Track kernel and distribution resource usage separately.

- The planned desktop will use a minimalist tiling window manager inspired by i3. Prioritize keyboard controls, workspaces, and low memory usage.

- Publish commits only under the `vetrelin` account. Verify both the author and the committer before updating the branch. Describe only project changes in commit messages. Do not include co-author credits or references to AI.
