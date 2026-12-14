# Self-review: phase 13g, research for the Hyper-V and cloud sections

## 1. Header
- **Date:** 2026-12-13.
- **Task:** text-only groundwork for 13g's "Hyper-V, ahead of the real host" and "Clouds, ahead of the real instances": `research/vm-and-cloud-13g.md` and a row in `research/README.md`. No builds.
- **Plan item:** `plan/phase-13g-virtual-machines.md`, both sections. Nothing was ticked: this is groundwork, and the plan files were not mine to edit.
- **Branch:** `worktree-agent-a0b4d18535417db83`, commit `80f8d700`. The lead's note did not name the merge commit.
- **Lead's merge notes:** merged cleanly; docs_check and source_lint passed. The lead put every finding into 13g and 14: hypervisor-leaf discovery, the timer fallback, VMBus 5.x/6.0, vPCI before MANA, WireServer report-ready, the VHD check method, the AWS import path, the in-tree NAPI constants, the Graviton prerequisites, and the Secure Boot and boot-mode settings.

## 2. Process
- **Order of work:** I read the four documents named in the brief, then the vtr code the brief cited (`hal/x86_64` pvclock), then the local primary sources: the QEMU 11.1.4 source in `~/.local/src`, and the 7.0 kernel headers in `/usr/src`. Only after that did I go to the web (TLFS, AWS and Azure pages), and I ran the `qemu-img` probes last.
- **What paid off:** reading vtr's own code first, before any web source. The two highest-value findings came from setting that code against the QEMU source: the KVM leaves move to 0x40000100 under `hv-*`, and `setup_local_apic` panics without TSC-deadline. Web research alone would not have produced either.
- **What I would change:** check that the QEMU source tree and the newest kernel headers exist before planning any web fetches. I found `~/.local/src/qemu-11.1.4` by a `find` over `/`, which took about 20 s and could have been missed. `research/drivers-13f.md` names that path in its header, and I read that header only later.
- **When I checked:** the `qemu-img` probe ran after most of the image section was drafted in my head. It overturned an assumption I would have written: that `qemu-img check` validates VHD files. Probing a tool's claimed behaviour should come before drafting around it.

## 3. Inefficiency
- **Two oversized web fetches filled context for little gain:**
  - The AWS IMDS page returned about 15 KB of repeated curl/PowerShell examples.
  - The Azure IMDS page (90 KB) was persisted to a file, and I then grepped it three times.
  - A targeted prompt ("only the request rules, error table and network fields") on a smaller anchor would have done. The TLFS feature-discovery fetch also returned the whole Arm PMU event table.
- **`-cpu host,help` printed nothing** for the hv properties under this binary, so I fell back to grepping `target/i386/cpu.c`. That was one wasted call.
- **About four of my web fetches were confirmations** (OpenVMM's directory listing, the REST create-or-update page) that returned little. The REST page was useless and should have been skipped.

## 4. Rework
- **Wrong function name:** I wrote that "`setup_cpu` panics" on Hyper-V. The panic is in `setup_local_apic`, and I caught it while checking cited line numbers before committing. The cause was writing the finding from memory of an earlier grep instead of the function header. The fix was two Edits.
- **No other rework.** docs_check passed first time because I kept every Linux path out of backticks. The Linux `tools/hv/` would have collided with vtr's top-level `tools/`. I read the PATH rule in `docs_check.py`'s docstring before writing, which avoided a round of fixes.

## 5. The work product
- **The document is long** (about 560 lines) because it covers four areas. Splitting it into a Hyper-V note and a clouds note would match the two plan sections and let each worker read less. That is worth doing only if the lead finds workers reading the whole file. As it is, each section stands alone, and the README row says to read the item's section.
- **Leads versus verified facts:** some points are marked "a lead" that the next session could verify cheaply. Examples are the StorVSC protocol versions and the NAPI static-tracking kernel version (6.13?). A per-section "first five minutes" list of what to read would make the verification explicit. I put the unread pages near the top instead.
- **The simulated VMBus host design** is a proposal in prose. Its central idea is a "hypervisor port" concept, so that the driver code is identical over hypercalls and over the simulator. The decision record should settle this before any code.

## 6. Scripts and tools
- **Repeated ad-hoc work:** grepping large saved web pages for a few facts. I don't propose a script: the fix is better fetch prompts.
- **Proposed tool: `tools/qemu/qemu_caps.py --qemu PATH --device NAME... --cpu-props PREFIX`.** It would print the device list matches, each device's options, and the CPU properties for a prefix, read from QEMU's QMP `device-list-properties` and `qom-list-properties` (the `-cpu ... ,help` text lacked the hv ones). Output would be a few dozen lines. It would have saved three calls and the source grep, and it serves every board and VM item that asks "what does the pinned QEMU model".
- **Existing tools:** `tools/check.py list WORD` worked well for "do we have nvme/acpi/json/xml". It answers absence quickly ("nothing matches").

## 7. Instructions
- The brief said: "You may run ... `-cpu help` ... to confirm". `-cpu help` lists models, not `hv-*` properties, and `-cpu host,help` printed none of them under this binary. The brief should point at `docs/system/i386/hyperv.rst` and `target/i386/cpu.c` in the local QEMU source, or at QMP.
- The brief did not mention the local QEMU source tree (`~/.local/src/qemu-11.1.4`) or the 7.0 kernel headers. Both were the best primary sources available and need no network. A line in `.claude/rules/toolchain.md` or the research FORMAT naming the local source trees would help every research worker.
- FORMAT.md says "a path in backticks must exist". It does not say that a foreign source path starting with a vtr top-level directory name (Linux `tools/hv/`, QEMU's `tests/`) is checked as a vtr path. One sentence there would prevent the collision; I avoided it only by reading `docs_check.py`.

## 8. Recommendations
- **[prompt]** Research briefs on emulated devices should name the local QEMU source and kernel header trees, and the docs to read in them, instead of `-cpu help`.
- **[rule]** `research/FORMAT.md`: foreign paths whose first component is a vtr top-level directory go in plain text or are prefixed with their project (`linux:tools/hv/`).
- **[script]** `tools/qemu/qemu_caps.py` over QMP, as in section 6.
- **[skill/prompt]** For web research: fetch with narrow prompts, and skip API reference pages (REST specs) that are hundreds of KB.
- **[code]** Already planned by the lead: the hypervisor-leaf discovery in `hal/x86_64`. It is worth a test that runs the pvclock probe under `-cpu host,hv-time` to catch the regression.
