# Brief: Hyper-V and the general heap on the Windows PC (phases 13g and 13i)

For a Claude Code session on the owner's Windows PC, working alongside the lead session
on the Linux development machine (which is doing M5). Read this file first, then
`CLAUDE.md`, `plan/phase-13g-virtual-machines.md` and `plan/phase-13i-general-heap.md`.
Written by the lead, 2026-12-22, at the owner's request; the owner chose this scope and
the two workers.

## The shape

The session on this PC is a lead of its own: it runs **two `vtr-worker` sub-agents at
once**, each in its own worktree, one per task below (the owner, 2026-12-22, for this
PC; the Linux machine keeps one). It briefs them, reviews their reports and diffs, has
each write a self-review after each batch, and pushes their branches. It does not build
itself. The `merge-worker` skill describes that loop; follow it, with the changes under
"How the work reaches main". Give each worker `nice`, and tell both that the machine is
shared with the other.

## Task A: Hyper-V (phase 13g, M9), branch `hyperv`

Phase 13g's section "Hyper-V, ahead of the real host", in its order:

1. The decision record: a new hal/hyperv, x86-64 first; the sources (Microsoft's
   Hypervisor Top-Level Functional Specification is public), which of VMBus, NetVSC,
   RNDIS and StorVSC have a public specification and how the rest is established.
   Other projects' drivers are research references only, never copied (`CLAUDE.md`,
   "From scratch"). Start from `research/vm-and-cloud-13g.md`.
2. The enlightenments on QEMU/KVM (CPUID detection, the hypercall page, the reference
   TSC page as a `time::clock`, SynIC, synthetic timers), with the two sub-items under
   it (hypervisor leaf discovery at 0x40000100, the APIC fallback).
3. VMBus, against QEMU's `vmbus-bridge` and a simulated host; the host's messages are
   untrusted input (a fuzz target and seeds in the same commit).
4. NetVSC with RNDIS as a packet device, and StorVSC as a `block_device`, each passing
   its existing contract suite against the simulated host, fuzzed.
5. The Generation 2 image (the VHDX writer, Secure Boot's handling recorded).
6. Last: the `hyperv-x86_64` composition, its twin and its footprint gate, and then the
   item under "On the owner's Windows machine": the composition on a real Generation 2
   VM on this PC, the authority for Hyper-V behaviour. What the real host shows is fixed
   with a test that fails without the fix.

Batches: 1 and 2, then 3, then 4 and 5, then 6.

Not in scope: the Windows I/O backends (the toolchain, IOCP, Registered I/O, I/O rings).
The listener concept they would build on is still changing in M5.

## Task B: the general heap (phase 13i, M8), branch `gheap`

Phase 13i's items, built beside `default_pool` and not under it (its decision 1), so
nothing else in the tree changes while it is built. In scope, in this order:

1. The decision record, with its edits to `CLAUDE.md` ("Freestanding profiles"),
   `plan/rules.md`, `.claude/rules/code.md` and the `new-library` gates that the item
   names, and nothing else in those files.
2. The footprint gate first; the memory-provider contract (`decommit`, the page-size
   query, the huge-backing request), as additions only: existing members and their
   behaviour stay, so the lead's pools and arenas are unaffected.
3. The heap itself (libraries/core/gheap/), remote frees with `sync`'s model checker
   and TSan, huge pages, memory return, the API, and the hardening policy with its
   panic tests.
4. The differential fuzz target, the benchmarks against glibc, mimalloc and tcmalloc
   (on a quiet machine: pause task A's worker for them, and record the load), and the
   Linux malloc shim (hal/linux/malloc-shim, last, as its decision 2 says).

Not in scope until the lead says so, because they change the allocators every image and
every M5 batch uses (the lead's batches changed those pools this week): "No-OS wiring"
(global `new`/`delete` in images), "Pools and arenas that grow", the native coalescing
page-frame allocator replacing `page_heap`'s, and re-basing `default_pool`. Leave them
open in the phase file. The adversarial review of the phase comes after them.

## Setting up the PC

- **The tree's tools are Linux-only** (`tools/check.py`, `tools/ci.sh`, the pinned QEMU,
  KVM, `tools/kernel_vm.py`). Work inside WSL2 with Ubuntu, with nested virtualization
  on so that KVM works there (`ls /dev/kvm`). Install the compilers `CLAUDE.md` names
  (`g++-14`, `clang++-20` and their tools) and the pinned QEMU (decision 0049,
  `.claude/rules/toolchain.md`). Run the Hyper-V checks from Windows itself.
- Clone the repository inside the WSL2 file system, not under `/mnt/c`: builds there are
  much slower.
- Two build-heavy workers on this PC, never more. If the load stays above the core
  count, run them one at a time.

## Staying out of the lead's way

The lead's workers are changing http, http2, web, the web hosts (`platforms/web-host/`),
uring, `libraries/io/async-io`, the pools and arenas, the hello-web example, and phases
11, 11b and 12g.

- **Don't edit those.** If either task needs a change there (an I/O concept, a contract
  suite, a pool, the UEFI host), write the need down in the batch's self-review, and the
  lead fits it into M5's batches.
- **The packet-device and block-device contracts and their suites are stable:** build
  on them as they are.
- **Shared index files** (`cmake/registry.json`, `CMakePresets.json`, the toolchain
  files, the lists in `tools/check-deps/`, the README index tables): add lines in sorted
  order, one entry each, and don't reorder, rewrap or reformat neighbouring lines, so
  every side's additions merge cleanly.
- **Decision record numbers:** task A uses 0200 to 0204, task B 0205 to 0209, so neither
  collides with the lead's. A record is proposed until the owner accepts it
  (`plan/rules.md`, item 6).
- **Plan files:** task A ticks only in `plan/phase-13g-virtual-machines.md`'s Hyper-V
  sections, task B only in `plan/phase-13i-general-heap.md`. Run `tools/plan.py write`
  before each commit that touches a phase file; if `PLAN.md` conflicts on a merge,
  `tools/plan.py resolve` fixes it mechanically.
- **Task A's composition comes last** (step 6): it reuses the UEFI web host. Merge main
  into `hyperv` just before it starts, and keep its host changes small.

## How the work reaches main

- Each task has its branch (`hyperv`, `gheap`), made from main. The PC's lead merges
  main into each at least once a day and before each push, and pushes only those two
  branches; never main, and never a force-push. The lead on the Linux machine reviews a
  branch, merges it into main with `git merge --no-ff`, runs `tools/ci.sh deps` and
  pushes main.
- Commit each coherent unit with its plan tick. Every commit message ends with the
  attribution lines the session's instructions give.
- When a batch is ready to merge, tell the owner, who tells the Linux lead. Before that,
  on the branch with main merged in: `tools/check.py gate NAME` for each new component,
  the QEMU tests the batch added (task A, on `kvm-x86_64`), `tools/check-deps/
  docs_check.py`, and `nice tools/ci.sh deps`, all passing.

## How to work

- Follow `CLAUDE.md`, `plan/rules.md` ("Standing quality bar", "What implemented means",
  "Batch the work") and the `new-library`, `add-board` and `debug-network` skills;
  `.claude/agents/vtr-worker.md` is each worker's standing brief.
- Work in batches: a few related items, gates and mutation runs once per batch.
- After each batch the worker writes a self-review in `plan/self-reviews/` (the format
  is in `plan/adhoc/README.md`, "Self-reviews"; named `2026-MM-DD-13g-hyperv-<batch>.md`
  or `2026-MM-DD-13i-gheap-<batch>.md`). The Linux lead files the lessons into the rules
  and skills: apart from task B's decision record edits, don't edit `.claude/`,
  `CLAUDE.md` or `plan/rules.md`.
- Ask the owner, not the Linux lead, when a decision is the owner's (scope, moving
  items, accepting a deviation).
