# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## Current state

M3 is declared (2026-12-09; phases 0 to 8 done; the M1-path libraries are preview 0.4.0,
and the 24-hour soak is deferred indefinitely). Phase 9 is closed (2026-12-13).
M4 is declared (2026-12-13). The owner moved the last-line validation to once M5 is
done, and that one run stands for both milestones. Until then, don't run the last line:
gate work on the inner and outer tiers. The phases were restructured on 2026-12-13 (the
owner): the path to M5 is 13b (the board compositions, items complete) and 13f (the
drivers no composition needs). The other open phases (11 to 11c, 12 to 12d, 13, 13c to 13e, 13g)
do not gate M5; 13d (Contour audio) and 13e (the GPSDO HAT) came from merged ad-hoc
branches. Repository upkeep outside the phases is in `plan/upkeep.md`. Open review
findings go back into the
next phase's plan, and Claude declares milestones (the owner's direction, 2026-12-08).
Physical hardware is the last phase (15), started only when everything else is complete.
Until then, devices and boards are stood up on QEMU or against register models (phases
13b and 13f, M5; the owner's direction, 2026-12-09). See the
status table in `PLAN.md`, which is the roadmap and the source of truth for scope and
ordering. `PLAN.md` is the index (status, ordering, milestones); work items of open
phases live in `plan/phase-NN-*.md` (finished phases in `plan/done/`), what landed in
`plan/history.md`, milestone definitions in `plan/milestones.md`, the every-phase rules
in `plan/rules.md`, open decisions and risks in `plan/decisions-and-risks.md`, and review
reports in `plan/reviews/`. When work lands, tick its checkbox in the phase file, update
the status row (one short sentence) and "Last updated" date in `PLAN.md`, and add a line
to `plan/history.md` when a phase or milestone changes status; move a finished phase's
file to `plan/done/`. Keep all of it consistent with `README.md` and the directory READMEs.

Work the owner starts outside the roadmap runs on an **ad-hoc branch** with its own plan
document, `plan/adhoc/<branch>.md`, and does not touch `PLAN.md` or the phase files
while it is open. Two exceptions: at its close it carries its open items into the next
phase, and the owner may ask for plan changes in its request. The process and the index
of branches are in `plan/adhoc/README.md`. In such a branch, its
plan document takes the place of the phase file (update it in the same commit as the
work); the rules in `plan/rules.md` apply unchanged.

An author **self-review** is a retrospective kept beside its owning plan, covering
development approach and code/design choices. The format and naming convention
are in [plan/adhoc/README.md](plan/adhoc/README.md#self-reviews). It is distinct from
the independent adversarial review required by `plan/rules.md`.

The
architecture proposal is imported as `design/architecture.md`. It is a draft; decision records in
`design/decisions/` override it.

## What this project is

From-scratch C++23 systems libraries (buffers, allocators, executor, io_uring, TCP/IP,
DHCP, mDNS, HTTP, TLS, drivers) that are each independently shippable, and that also compose
into an application image booting on QEMU or hardware with no guest OS. Cooperative
multitasking via C++ coroutines; no POSIX layer, no preemptive scheduler.

M1, the first milestone, is one web application (DHCPv4 + mDNS + HTTP/1.1 response with a
greeting and uptime) built three ways from the same source:
- **No OS**: bootable x86-64 UEFI image on QEMU, VirtIO-net, native TCP/IP stack.
- **Linux**: ordinary process on io_uring kernel sockets (no DHCP; the OS owns the address).
- **Linux, native stack**: process running the native TCP/IP stack over a TAP device driven
  by io_uring. This is the main development and debugging vehicle for the no-OS path.

## Architectural rules that are easy to break

- **Dependency direction:** `libraries/` never depends on `platforms/`; portable protocol code
  never imports hardware, hypervisor or OS APIs. `http` must not require the project's
  executor, `uring`, TCP or TLS; transports attach through adapters. `uring` and `executor`
  must each be usable without the other. `platforms/` is the only composition root that may
  depend on everything.
- **Three implementations per I/O abstraction:** a stream, datagram, packet-device, clock or
  memory-provider abstraction is not settled until it has a Linux, a no-OS and a simulated
  implementation passing one shared contract test suite.
- **Strict pay-for-use:** an unselected feature must add no code, object fields, global
  initializers, allocations, atomics or recurring work. This is a release gate checked with
  footprint tooling (section sizes, symbols, `sizeof` of hot types), not an aspiration. Prefer
  separate targets and static composition (concepts, `if constexpr`, `[[no_unique_address]]`)
  over runtime flags; a `std::optional` or unused `std::variant` alternative is not free.
- **Ownership and lifetime:** the in-flight operation, not the caller's coroutine frame, owns
  I/O buffers. Cancellation is not reclamation; buffers are reused only after terminal
  completion. Guard against stale completions (generation IDs). No ordinary mutex,
  interrupt guard or borrowed view held across `co_await`. Avoid capturing coroutine lambdas;
  use named coroutine functions.
- **Freestanding profiles:** no exceptions, RTTI, general-purpose heap, OS threads or hosted
  static init. Coroutine frames must support caller-provided/bounded storage. Errors use
  `std::expected` (or the project type chosen in Phase 0).
- **Single core first:** M1 is single core. Multicore (Phase 7) must be additive; the
  single-core profile must stay free of cross-core queues and atomics beyond the
  interrupt handoff.
- **No hardware dependency before Phase 14:** everything through M5 and phase 13g must be
  testable on a dev machine with QEMU; phase 14 needs cloud hosts and phase 15, physical
  hardware, is last. Record hardware assumptions (DMA coherency, etc.) rather than blocking.
- **From scratch:** no third-party code in the runtime, networking or protocol cores (no
  liburing). Third-party dev tools (test/benchmark frameworks) are acceptable but need a
  decision record. Other projects are research references; don't copy their code.
- **Untrusted input is fuzzed:** every parser of network, device or file input ships a
  `vtr_fuzz` target with a seed corpus in the same commit as the parser.
- **Secrets and seeds come from entropy:** ISN secrets, transaction IDs and randomized
  protocol delays take their values from a platform entropy source (RDSEED/RDRAND on bare
  metal, `getrandom` on Linux, the seed in the simulator). Their config fields have no
  default, so a composition that forgets one fails to compile.
- **Every composition has a simulated twin:** an application composition (like the M1 web
  app) also builds against the simulator and runs in ctest with fixed seeds and link
  faults, so composition bugs reproduce deterministically before they reach TAP or QEMU.
- **Performance claims need numbers:** a hot-path library (parsers, per-packet or
  per-request code, schedulers, allocators) lands with a `vtr_benchmark` and records its
  first numbers and machine in its README.
- **Floating point is evaluated as written:** every target compiles with
  `-ffp-contract=off` (`vtr_profile`), so results do not depend on whether the target
  has FMA and constant evaluation agrees with run time. Use a fused multiply-add only
  explicitly, where the result is the same with or without it, and test accuracy against
  a higher-precision reference (`long double`, mpmath), not glibc's double functions.

Library layout (decisions 0010, 0024, 0025): portable libraries in
`libraries/<area>/<name>/`, the area being `core`, `io`, `net`, `platform`, `time`, `media`, `security` or `storage`; anything
naming an OS, device, hypervisor or firmware API in `hal/` (`hal/linux/uring`,
`hal/virtio`), the only place besides `platforms/` such headers or inline assembly may
appear (check-deps enforces it). Each has its own
`CMakeLists.txt` defining `vtr::<name>`, `include/vtr/<name>/`, `src/`, `tests/`,
`benchmarks/`, `examples/`. Target names and include paths do not mention the area. Top-level
`tests/`, `benchmarks/`, `examples/` hold only cross-library work. Board projects are
in `hardware/<board>/`: KiCad 10 (a user Flatpak) files generated from Python by the
board's `build.py`; edit the Python, never the KiCad files (`hardware/README.md`).

## Toolchain on the development machine

- `clang`, `clang++`, `clang-tidy`, `clang-format` and `clangd` on PATH are **llvm-mos** (a 6502
  fork in `~/.local/opt/llvm-mos/bin`). Never use the unversioned names. Use `/usr/bin/g++-14`,
  `/usr/bin/clang++-20`, `clang-tidy-20`, `clang-format-20`, `clangd-20`, `lldb-20`. Plain `g++`
  is GCC 13. clang-18 cannot compile libstdc++ 14's `<expected>`; don't target it.
- Pin compilers by absolute path in CMake presets.
- GCC TSan binaries must run under `setarch -R` (high ASLR entropy); clang-20 TSan works as is.
- UEFI builds (decision 0006): compile for `x86_64-linux-gnu` with `-ffreestanding` and the
  host libstdc++ 14 headers, link a static PIE with `ld.lld-20` and
  `tools/image-builder/uefi.ld`, convert with `tools/image-builder/elf2efi.py`, and
  build the ESP with `tools/image-builder/mkesp.sh`. The Windows triple cannot use
  libstdc++ headers. Firmware entry points and calls need `__attribute__((ms_abi))`.
  Native code has no compiler-rt: avoid 128-bit division (`__udivti3`). Clang rejects
  libstdc++ headers under `-mgeneral-regs-only`, so the ISR file includes none.
- Boot under QEMU:
  ```sh
  qemu-system-x86_64 -machine q35,accel=kvm -cpu host -m 256 -display none -serial stdio \
    -drive if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd \
    -drive if=pflash,format=raw,file=<copy of OVMF_VARS_4M.fd> -drive format=raw,file=esp.img \
    -device isa-debug-exit,iobase=0xf4,iosize=0x04
  ```
  Writing value `v` to port 0xf4 exits QEMU with status `(v << 1) | 1`; tests use this.
- Other targets: read the section of `design/toolchains.md` before building or booting.
  - **AArch64 UEFI** (`qemu-aarch64`): build flags, `qemu_run.py --arch aarch64`,
    semihosting exit codes, the ESP name, AAVMF's grown device tree.
  - **AArch64 kernel boards** (`qemu-aarch64-kernel`): QEMU 11.1.4 in `~/.local/opt`,
    raspi3b/4b, virt, zcu102, our `dts/` and `dts2dtb.py`, `-mstrict-align`.
  - **Cortex-M** (`qemu-cortex-m`): devkitARM's `arm-none-eabi-g++` 16.1, not on PATH;
    32-bit rules (`uint32_t` is `unsigned long`, no `__int128`, 64-bit atomics).
  - **RV32** (`qemu-riscv32`): xPack's `riscv-none-elf-g++` 15.2 in `~/.local/opt`, not
    on PATH; the Cortex-M rules; clang-tidy's `--target`.
  - **Network namespace lab**: `tools/netns/m1_lab.py` and the `debug-network` skill; the
    manual recipe (`unshare -Urn`, tap, dnsmasq shim, mDNS traps) is in the design note.

## Working practices

- **Read before calling.** Open the header of an API before writing a call to it
  (signature, parameter types, ownership). Don't write calls from memory.
- **Files through the file tools.** Change files with Edit or Write, never with shell
  heredocs, `sed -i`, `tee` or Python patch scripts: those show the owner no diff, leave no
  checkpoint and cost more context than the edit. A hook
  (`tools/hooks/no_shell_edits.py`) refuses them inside a checkout, outside its
  `build/`; scratch files elsewhere are free. In the main checkout Edit needs no prior
  Read, including after a context compaction: when you know the exact text (from grep,
  or an earlier read), edit directly. In a worktree (`~/.worktrees/vtr/<branch>`) it
  does: Read the file first (a few lines are enough), and Read before Write on an
  existing file. Read part of a file with Read `offset`/`limit`, not `sed -n` or `cat`.
- **Re-read after a tool rewrites files.** `lint --fix`, `gate` (it formats first), a
  rebase, a merge or a stash pop change files under you: Read a file again before
  editing it (`gate` and `lint --fix` name the files they reformatted).
- **Build and test through `tools/check.py`**, not direct `cmake`, `ctest`, test binaries
  or `cmake | grep | tail` pipelines: it prints one line per step, a short excerpt on
  failure and the log path. Don't filter its output through `grep` or `tail` (it is
  already short, and a filter once hid a failure). Read the log only when the excerpt is
  not enough. It runs several tests (`test a_test,b_test`), takes `--timeout`, and lists
  every compile error after a move (`build -k`). Don't guess names: `tools/check.py list
  SUBSTR` finds components (with their directory, include path and namespace, which often
  differ from the target name), tests, test cases and headers. A scratch experiment
  compiles with `tools/probe.py`, not a hand-built `-I` list.
- **A failing test proves itself with `tools/mutate.py`.** To show a test fails without
  the behaviour, mutate the code with the tool (it restores the file whatever happens),
  not by editing, running and editing back. A test that cannot run here calls `SKIP("why")`;
  a skip is reported as not passed, never as a pass.
- **Dependent commands run in sequence.** Don't issue a command in parallel with one it
  depends on (an Edit and the `git rebase --continue` that needs it; a `git add` and the
  commit). Check each git step's result before the next; a hook refuses commits with
  conflict markers.
- **Standing directions go to memory when given.** When the owner says how to work from
  now on ("make the decisions", "open items go into the next phase"), save it to memory in
  the same turn; the next session does not see this one.
- **Measure on a quiet machine.** Other sessions may share it. Before a benchmark or
  performance comparison, check the load (`uptime`, running builds) and record it with
  the numbers; don't build while measuring.
- **Keep output out of the context.** Don't print whole documents, RFC tables, captures
  or logs: grep for the rows you need or Read a range. A command expected to print more
  than a screen is filtered or written to `build/` and queried.
- **Don't oversubscribe the machine.** It has 8 cores, and every agent worktree builds
  and tests on its own (the presets use ccache, shared across worktrees). Run at most two
  build-heavy agents at once. Beyond that, nothing finishes sooner: ASan and QEMU tests
  time out and get rerun (2026-12-12: load 40 to 50, a 1.9-hour tidy). Agents gate on
  their component.
- **Three tiers of testing, each under its limit** (the owner, 2026-12-12). A run past
  its limit is a failure of the objective and wasted time, not thoroughness. Test for
  realistic gains, not for meaningless validation.
  - **Inner loop**, under 5 minutes, while developing: `tools/ci.sh inner <component>`.
    It formats that module's files, builds only its test targets on linux-gcc and runs
    all of its tests.
  - **Outer loop**, under 20 minutes, before a feature is called done: `tools/ci.sh
    outer`. It runs format, deps, compliance and tidy, plus linux-gcc, linux-clang, TSan
    (the threaded tests), FMA (the numeric tests) and the kvm-x86_64 images, over
    several modules.
  - **Last line**, under 60 minutes, only before a milestone is declared (next: before
    M5, standing for M4 too; the owner, 2026-12-13): `tools/ci.sh
    last-line`. It adds ASan, fuzzing, the other QEMU and cross presets, the standalone
    libraries, and the release and package checks.

  Outer and last line rerun a unit (a test on a preset, a file to format or tidy, a
  library built alone, a fuzz target) only when what it executes changed since it last
  passed (ledgers in `build/ci-state/`). Work left at the deadline carries over to the
  next run. `tools/ci.sh status [outer|last-line]` says whether everything in the tier
  has passed at the current tree. A long test under ASan runs at a small size: the
  full-size scenario runs on linux-gcc and linux-clang. A test that takes more than a
  minute is a defect to fix (shrink its scenario or split it), not a reason to raise a
  limit.
- **Long jobs run in the background and report when done.** Start CI stages, fuzz
  campaigns, soaks and QEMU runs with `run_in_background`, carry on with other work, and
  act on the completion notice. Never `sleep N; cat log` to poll, and don't start a job
  that outlives its timeout in the foreground. For a job the harness does not report on,
  `tools/wait.py` blocks on its log line or exit; `tools/soak/summary.py` and
  `tools/perf/ab.py diff` reduce soak and performance runs to a table.
- **Failures are not timeouts.** A loop that retries (accept, receive, send, acquire)
  suspends on every failure, not only on expiry of its timer; an error from a socket or an
  empty pool must not turn into a spin on the single core. A wait on a device register has
  a bound. A timer is armed and disarmed only on its own executor's core; arming cannot
  fail (decision 0093).
- **Done means gated.** Before ticking a PLAN item for a library, run the gates in the
  `new-library` skill with `tools/check.py gate <name>`: the tests on linux-gcc,
  linux-clang (optimized) and linux-asan, the freestanding link probe for portable and
  driver code, lint (format, then tidy), the dependency rules, the standalone build and
  the release check `ci.sh release` makes (benchmark, example, fuzz target, README and
  CHANGELOG fields). Matrices it touches pass `tools/compliance/compliance.py check <spec>`. A feature
  is done when `tools/ci.sh status outer` reports everything passed; a milestone, when
  `tools/ci.sh status last-line` does. Until M5, a phase's items are done on the outer
  tier, and its last-line run waits for M5's (the owner, 2026-12-13).
- **Implemented means complete and robust.** "Implemented", "met" and "done" are claims
  about every input and failure in scope, defined in `plan/rules.md` ("What implemented
  means"): both sides of each interaction tested, every resource failure handled, a named
  test that fails without the behaviour, no hazard left by a deferral. Anything less is
  written `partial: <gap>` or `untested`. Passing gates is necessary, not sufficient.
- **Production-grade quality is the standing bar (owner, 2026-12-12).** Experimental
  status does not relax implementation or verification quality. Review the caller/API
  and acceptance criteria before implementation; validate promised behavior across
  its supported domain and state transitions. Missing artifact, failure or lifecycle
  evidence remains incomplete work. Test counts and passing gates cannot close that
  gap. Intentional capability boundaries need explicit supported behavior and tested
  consequences. See `plan/rules.md` "Standing quality bar".
- **Scope belongs to the owner.** Moving PLAN items between phases, marking a phase
  done with items open, or accepting a deferral or deviation needs the owner's approval.
  Ask; don't decide. A decision record you wrote is a proposal until the owner accepts it.
- **Instructions can be wrong.** When an instruction here or in a skill fails in practice,
  verify what actually happens and fix the instruction in the same commit as the work.
- **Skills:** `new-library` (adding or finishing a library or driver: layout, gates,
  docs), `debug-network` (simulator first, then the namespace lab; known traps) and
  `adversarial-review` (the fresh-session review required before a phase, milestone or
  library is called implemented).
- **Delegated work** goes to the `vtr-worker` agent (`.claude/agents/vtr-worker.md`),
  started with worktree isolation. It carries the standing rules for a worker: machine
  share, tiers, plan records, quality and the report. Its prompt is only the task: the
  plan item, the goal, and context the repository does not hold (findings, the owner's
  words, what was ruled out), plus the session's commit trailers. After merging a
  worker's branch, resume it (SendMessage) with the merge notes: the conflicts, the
  lead's fixes and anything that failed after the merge. It then writes its self-review
  into `plan/self-reviews/`. Merge that commit before removing the worktree. Remove the
  worktree only after the self-review: a worker whose worktree is gone cannot be
  resumed (2026-12-13: four self-reviews were lost that way).

## Committing

Commit regularly during development, without waiting to be asked:

- Commit after each coherent unit of work: a completed plan checklist item, a decision
  record, a new library skeleton, a passing test suite for a feature, a bug fix. Don't let
  several unrelated changes accumulate in the working tree, and don't end a session with
  finished work uncommitted.
- Code commits should build and pass the tests that exist for what they touch. If a commit
  must land in a broken state (e.g. saving a long-running investigation), say so in the
  message.
- Update plan checkboxes (`plan/phase-NN-*.md`) and the `PLAN.md` status and date in the
  same commit as the work that completes them.
- Messages: short imperative subject naming the library or area (`buffer: add BufferSlice`,
  `plan: move io_uring into M1`), then a body explaining why when it isn't obvious.
- Never commit build output, scratch probes, or anything under the session scratchpad.
- Pushing, rewriting published history, and anything else outward-facing still needs the
  user's go-ahead.

## Build and test

```sh
tools/check.py build                            # configure if needed, build linux-gcc
tools/check.py test core_test                   # build and run one ctest test
tools/check.py test core_test "byte order"      # one test case (substring filter)
tools/check.py test tcp_test,udp_test           # several tests, one build
tools/check.py build -k                         # keep going; every distinct compile error
tools/check.py test -p kvm-x86_64 m1_uefi       # any preset; QEMU and netns tests too
tools/check.py lint                             # format + tidy on changed files (--fix)
tools/check.py lint --fix --format-only F...    # clang-format only, seconds (no tidy)
tools/check.py gate tcp                         # every new-library gate for one component
tools/check.py list "zero window"               # find component, test, test-case, header names
tools/mutate.py F --from A --to B TEST [FILTER] # does TEST fail when A becomes B? (restores F)
tools/probe.py scratch.cpp [--flags ...]        # compile and run an experiment on the headers
tools/adhoc.py list; tools/adhoc.py close B --merged C  # ad-hoc branch state; close one
tools/compliance/compliance.py show 9293 probe  # matrix rows by regex; `check` audits claims
tools/perf/ab.py run base; ... diff base change # before/after performance, one table
tools/soak/summary.py                           # newest soak run in a screenful
tools/release/bump.py --version V --level L --milestone M --from OLD  # release bump (--dry-run)
tools/wait.py --file LOG --until REGEX          # block on an external job's log line
tools/ci.sh inner tcp                           # inner loop, < 5 min: one module, linux-gcc
tools/ci.sh outer                               # outer loop, < 20 min: before a feature is done
tools/ci.sh last-line                           # last line, < 60 min: ASan, fuzz, every preset
tools/ci.sh status last-line                    # what a tier has left at this tree (seconds)
tools/netns/m1_lab.py --help                    # network debugging lab
```
Plain `cmake --preset P && cmake --build --preset P && ctest --preset P` still works;
logs from `check.py` are in `build/logs/`, from `ci.sh` in `build/ci-logs/`.

Presets: `linux-gcc` (debug), `linux-clang` (optimized), `linux-asan`, `linux-tsan`,
`linux-fuzz` (libFuzzer), `linux-coverage` (`tools/coverage/coverage.py`), `linux-fma`
(clang-20 for x86-64-v3, with FMA: the numeric tests' results must equal the baseline's),
`kvm-x86_64`
(bootable UEFI images and QEMU tests), `kvm-x86_64-1core` (the same, single core:
`VTR_MAX_CORES=1`, no allocator atomics, no SMP tests), `linux-aarch64` (hosted AArch64 under qemu-user),
`qemu-aarch64` (bootable AArch64 UEFI images on QEMU `virt` under TCG; tests take
`--arch aarch64`, timeouts are three times the x86 ones), `qemu-aarch64-kernel` (arm64
Images for QEMU raspi3b, raspi4b, virt and xlnx-zcu102, `--arch aarch64-kernel`), `qemu-cortex-m` (the
constrained profile: ELF images on QEMU `mps2-an505`, `--arch cortex-m`), `qemu-riscv32`
(the same profile on QEMU riscv32 `virt` with the Hazard3 ISA, `-bios none`,
`--arch riscv32`). Build output
lands in `build/<preset>/vtr/<component>/`. Tests use the in-tree harness in `tools/testing`
(`TEST_CASE`, `CHECK`, `CHECK_EQ`, `REQUIRE`, `SKIP`; a binary that runs no case fails). Network tests re-exec themselves under
`unshare -Urn` via `tools/netns/netns.py`; dnsmasq there needs the `nosetgroups` preload
shim that helper builds. `tools/check-deps/check_deps.py build/linux-gcc` checks the
dependency rules; `tools/footprint/footprint.py` reports and checks binary contents.
