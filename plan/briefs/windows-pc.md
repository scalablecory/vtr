# Brief: Hyper-V, the Windows I/O backends and the Raspberry Pi drivers on the Windows PC

For a Claude Code session on the owner's Windows PC, working alongside the lead session
on the Linux development machine (which is doing M5). Read this file first, then
`CLAUDE.md` and the phase file of each task. Written by the lead at the owner's request;
the owner chose this scope and the three workers (2026-12-22). It replaces the brief's
first version, whose general-heap task is merged and paused (below).

## The shape

The session on this PC is a lead of its own: it runs **three `vtr-worker` sub-agents at
once**, each in its own worktree, one per task below (the owner, 2026-12-22, for this
PC; the Linux machine keeps one). It briefs them, reviews their reports and diffs, has
each write a self-review after each batch, and pushes their branches. It does not build
itself. The `merge-worker` skill describes that loop; follow it, with the changes under
"How the work reaches main". Give each worker `nice`, and tell each that the machine is
shared with two others. If the load stays above the core count, hold one worker until
another finishes its builds.

## Task A: Hyper-V (phase 13g, M9), branch `hyperv`

Carry on with what phase 13g's Hyper-V sections have left, in their order: StorVSC's two
open sub-items, the Generation 2 image's open sub-item, then the `hyperv-x86_64`
composition, its twin and its footprint gate, and last the item under "On the owner's
Windows machine": the composition on a real Generation 2 VM on this PC, the authority for
Hyper-V behaviour. What the real host shows is fixed with a test that fails without the
fix.

The composition reuses the UEFI web host (`platforms/web-host/uefi/`), which the lead's
batches are changing: merge main into `hyperv` just before it starts, and keep its host
changes small.

## Task B: the Windows I/O backends (phase 13g, M9), branch `windows`

Phase 13g's items "The Windows toolchain", "Registered I/O (GAP-33), then Windows I/O
rings (GAP-34)" and, under "On the owner's Windows machine", "Windows (phase 11c)", as
**one batch** (the owner, 2026-12-22), in this order:

1. The decision record for the toolchain: clang with the Microsoft ABI and Microsoft's
   standard library, how the tree builds for it from WSL2, and how its tests run on
   Windows itself (this PC stands in for both Wine and the owner's VM that the phase
   names; say so in the record). Decision 0053 (I/O buffer sources) is the in-tree record
   that names Registered I/O; the gap review's
   `plan/reviews/2026-12-11-gaps/04-io-backends.md` holds GAP-32 to 34, and the probe the
   item names, "a socket into a file", is in its `06-streams.md` (look both up; don't read
   the review through).
2. The core libraries building and passing their tests with that toolchain: `core`,
   `coro`, `executor`, `async-io`, `allocators`. Where portable code assumed GCC or
   libstdc++, fix it portably; a libstdc++-only workaround stays libstdc++-only.
3. The IOCP backend (GAP-32) in hal/ (the decision record names the directory): stream,
   datagram, listener and timer, each passing the shared contract suite
   (`libraries/io/async-io/include/vtr/io/testing/`: `stream_contract.hpp`,
   `datagram_contract.hpp`, `clock_contract.hpp`, and the listener's). **The listener's
   contract and the accept loop are being rewritten by the lead's current batch**
   (the files io/accept_loop.hpp and io/testing/listener_contract.hpp in async-io).
   Build the stream, datagram and timer first, and the listener only once main has those
   two files: merge main then.
4. Registered I/O, then Windows I/O rings, each on the same contract suites, with the
   probe first.
5. The exit criterion "every upper layer (http, http2, tls, quic, dns, ntp) runs unchanged
   on IOCP": their existing tests over the Windows backend, without editing those
   libraries. A change one of them needs goes in the batch's self-review for the lead.

Pay-for-use and the three-implementations rule (`CLAUDE.md`) apply: an image or a Linux
program links none of it. Benchmarks against the Linux numbers come with the backend
(`vtr_benchmark`), measured with the machine quiet: pause the other two workers for them.

## Task C: the Raspberry Pi drivers (phases 13f and 13k, M8), branch `pi`

M8 (`plan/milestones.md`): 13f's sections on QEMU and register models, and 13k's
"Raspberry Pi" section, as far as QEMU and models reach, each model's unconfirmed points
listed under "To verify on hardware". Batches, each a few related items:

1. 13f, "BCM2837 on QEMU `raspi3b`": GPIO with pin mux and pads, clocks and power domains,
   thermal, OTP and the board revision, then the BCM DMA engine with its cache-maintenance
   tests, then the framebuffer, then SPI, AUX SPI, BSC I²C, PCM/I²S, PWM and GPCLK (each
   on its portable concept in `libraries/platform/`, with that concept's contract suite).
2. 13f, "Portable buses and protocols": PCIe enumeration on `virt`, xHCI on qemu-xhci,
   SDIO against a simulated function, SPI NOR on QEMU's flash.
3. 13f, "Carried from 13b": the SD, DWC2 and USB items, then the review findings.
4. 13f, "RP1 against register models (Pi 5)", then 13k's "Raspberry Pi" items.

Not in scope: "RP2350" and 13k's "Microcontrollers" (a later batch, once these land);
raw flash's filesystem (the littlefs item) beyond what SPI NOR needs.

M8 puts 13j's remaining items (the tree exception-first) before the drivers "so no driver
is written twice": write every new driver exception-first now (`.claude/rules/errors.md`),
so 13j has nothing to convert in it. The Pi 3B web image items under "Carried from 13b"
touch `examples/web-app/`, which the lead is not changing; the web host is the lead's.

## Paused: the general heap (phase 13i), branch `gheap`

Merged into main through its second round. Its remaining items wait until the lead says
so, after M5 is declared: "No-OS wiring" and "Pools and arenas that grow" change every
image's size and `default_pool`, which M5's numbers depend on; the rest (huge pages,
memory return, the shim's gaps, the page-frame allocator, the adversarial review) follow
them. Leave them open in the phase file.

## Setting up the PC

- **The tree's tools are Linux-only** (`tools/check.py`, `tools/ci.sh`, the pinned QEMU,
  KVM, `tools/kernel_vm.py`). Work inside WSL2 with Ubuntu, with nested virtualization
  on so that KVM works there (`ls /dev/kvm`). Install the compilers `CLAUDE.md` names
  (`g++-14`, `clang++-20` and their tools) and the pinned QEMU (decision 0049,
  `.claude/rules/toolchain.md`). Run the Hyper-V checks and task B's Windows tests from
  Windows itself.
- Clone the repository inside the WSL2 file system, not under `/mnt/c`: builds there are
  much slower.

## Staying out of the lead's way

The lead's workers are changing http, http2, http3, quic, web, the web hosts
(`platforms/web-host/`), uring, `libraries/io/async-io`, the pools and arenas, the
hello-web example, and phases 11, 11b and 12g.

- **Don't edit those**, apart from what task B adds beside them (a contract suite gains a
  case only if the lead agrees). If a task needs a change there, write the need down in
  the batch's self-review, and the lead fits it into M5's batches.
- **The packet-device, block-device and platform-bus contracts and their suites are
  stable:** build on them as they are.
- **Shared index files** (`cmake/registry.json`, `CMakePresets.json`, the toolchain
  files, the lists in `tools/check-deps/`, the README index tables): add lines in sorted
  order, one entry each, and don't reorder, rewrap or reformat neighbouring lines, so
  every side's additions merge cleanly. Task B adds presets and a toolchain file: name
  them `windows-*`.
- **Decision record numbers:** task A uses 0200 to 0204 (and 0207 to 0209, free since the
  heap paused) and 0234, task B 0210 to 0214 and 0230, task C 0215, 0216, 0218, 0219 and
  0231 to 0233, so none collides with the lead's. 0217 and 0220 to 0229 are the lead's
  (0217 was taken by the TLS batch on 2026-12-22). A record is proposed until the owner
  accepts it (`plan/rules.md`, item 6).
- **Plan files:** task A ticks only in phase 13g's Hyper-V sections, task B only in its
  Windows items, task C only in `plan/phase-13f-peripheral-drivers.md` and phase 13k's
  "Raspberry Pi" section. Run `tools/plan.py write` before each commit that touches a
  phase file; if `PLAN.md` conflicts on a merge, `tools/plan.py resolve` fixes it.

## How the work reaches main

- Each task has its branch (`hyperv`, `windows`, `pi`), made from main. The PC's lead
  merges main into each at least once a day and before each push, and pushes only those
  branches; never main, and never a force-push. The lead on the Linux machine reviews a
  branch, merges it into main with `git merge --no-ff`, runs `tools/ci.sh deps` and
  pushes main.
- Commit each coherent unit with its plan tick. Every commit message ends with the
  attribution lines the session's instructions give.
- When a batch is ready to merge, push it. What the Linux lead must know or do goes into
  [windows-pc-notes.md](windows-pc-notes.md) with that push, never through the owner: "i'm
  not passing messages to the lead. this needs to be done as part of your pushes" (the
  owner, 2026-12-23). The Linux lead reads that file at each merge. Before the push, on the
  branch with main merged in: `tools/check.py gate NAME` for each new component,
  the QEMU tests the batch added (task A on `kvm-x86_64`, task C on its `raspi3b`,
  `virt` or other preset), task B's Windows tests on Windows, `tools/check-deps/
  docs_check.py`, and `nice tools/ci.sh deps`, all passing.

## How to work

- Follow `CLAUDE.md`, `plan/rules.md` ("Standing quality bar", "What implemented means",
  "Batch the work") and the `new-library`, `add-board` and `debug-network` skills;
  `.claude/agents/vtr-worker.md` is each worker's standing brief, and
  `.claude/rules/drivers.md` binds tasks A and C.
- Work in batches: a few related items, gates and mutation runs once per batch.
- After each batch the worker writes a self-review in `plan/self-reviews/` (the format
  is in `plan/adhoc/README.md`, "Self-reviews"; named `2026-MM-DD-13g-hyperv-<batch>.md`,
  `2026-MM-DD-13g-windows-<batch>.md` or `2026-MM-DD-13f-pi-<batch>.md`). The Linux lead
  files the lessons into the rules and skills: don't edit `.claude/`, `CLAUDE.md` or
  `plan/rules.md`.
- Ask the owner, not the Linux lead, when a decision is the owner's (scope, moving
  items, accepting a deviation).
