# Self-review: interrupt hooks on the no-OS HALs, and the EHABI backtrace crossing EXC_RETURN

- Date: 2026-12-14
- Task: 13h "An image runs its own code inside an interrupt handler, on every no-OS HAL",
  then 13j E6's two sub-items "A Cortex-M backtrace continues past an EXC_RETURN frame"
  and "An ISR frame on every preset" (and E5's superseded sub-item).
- Branch: `worktree-agent-a3acfeaee6fe22e17`, last commit 9ceffe29 (merge of main),
  merged into main as a fast-forward.
- Lead's merge notes: no conflicts and no fixes. decisions, docs_check and source_lint
  (1,484 files) passed. The lead cleared main's tools `__pycache__` because of the
  stale-`.pyc` finding below.

## Process

The order was: the hook API on x86-64, then AArch64, RV32 and Cortex-M; then the EHABI
crossing; then the image; then size; then the footprint check, mutations, docs and gates.
Knowing the outcome, I would change three things.

- **Write the image's case list before the first HAL.** The "another line does not run
  the hook" case and the x86-64 SSE case came after the first commit. Both were needed
  to kill mutations I could have listed up front: the vector check and the
  fxrstor/ldmxcsr. Each cost a second round of five QEMU builds. The rule that would have
  caught this: for every `if` in a hook route, name the case that takes the other branch.
- **Check RV32's trap stack size first.** The backtrace from the hook used 2048 of
  2048 bytes, and I learnt that only from the painted-stack check. The stack switch
  (`vtr_rv_call_on_interrupted_stack`) was then a redesign of the RV32 route after it
  already worked. `hal/riscv`'s README gives the trap stack as 2 KiB; one look before
  designing would have settled it.
- **Write the pay-for-use check (`footprint.py --alias`) before the manual size
  comparison.** The manual comparison took two scratch scripts, `compare.py` and the
  readelf byte comparison, and a rebuild of main's images. The alias check alone is the
  permanent evidence, and it took about ten minutes to write.

## Inefficiency

- **Six of sixteen unwind mutations were INVALID on the first run.** They did not
  build: `-Werror` raised `unused-variable` when a mutation removed a constant's only
  use, and `tautological-compare` on `x & bit == 7`. Each re-run costs a rebuild of
  `unwind_ehabi_raise_test` per mutation. The rule added from E7 ("writes `(void)name;`
  in its `to`") reached main only with my final merge. The `& 0` form is the one that
  builds.
- **`ci.sh build-test` with five presets ran only the first** (kvm-x86_64, 213 s), said
  `[ok]` and exited 0. I noticed only because the output had one line. Rerunning the
  other four cost another 252 s, run in sequence. A silently ignored argument is how a
  check passes that never ran.
- **I ran the first gate round before checking that `ci.sh deps` passed.** All five
  gates failed on the same `deps` error, and each of them took 1 to 3 minutes for
  nothing. Running `ci.sh deps` once (60 s) before the loop would have shown it.
- **The pre-existing release failure** (`hal/x86_64/tests/unwind_frames_test.cpp`, a
  test-file name) is a check main's x86_64 gate also fails. It surfaced in my gate, and
  the rename was a small unrelated commit.

## Rework

- **Stale `.pyc`.** One of my footprint mutations replaced `int(parts[0], 16)` with
  `int(parts[0], 10)`, which kept the file's size. CPython validates a `.pyc` by the
  source's mtime, in whole seconds, and its size. The oracle compiled and cached the
  mutant. `mutate.py` restored the source within the same second, to the same size, so
  the cache still matched, and every later run of `test_footprint` ran the mutant. It
  failed in all five gates' `deps` step. Cause: a tool hazard, not my code.
  - Is `PYTHONDONTWRITEBYTECODE` in `mutate.py` enough? Yes, provided `mutate.py` sets
    it in the environment of the oracle it spawns, so that `check.py`, ctest and the
    Python tests they start inherit it. Only a process that runs while the mutant is on
    disk can cache the mutant, and the rules allow only `mutate.py`'s oracles to run
    then: no gate or build of the same tree during `mutate.py`. A `.pyc` of the
    original source never matches the mutant, because their mtimes differ, so it is
    recompiled in memory and not trusted.
  - `ci.sh` and `check.py` do not need it, and setting it there would slow every Python
    test by recompiling.
  - `mutate.py` should also delete `__pycache__/<stem>.*.pyc` of the file it restores.
    That closes the case where an oracle is not started through `mutate.py`'s
    environment, as with a `--cmd` that runs `env -i`.
- **The Cortex-M tail call.** GCC tail-calls the hook from `vtr_cm_route_system`, so
  the backtrace's expected frame list was wrong on the first run. The test now accepts
  either shape (`ehabi::exception_return(return_into_route)`). Cause: a wrong assumption
  that the route keeps a frame. The x86-64 trace was also short one frame, from a tail
  call into `trace_from_hook`; `sink = sink + 1` after the call fixed it.
- **`[[maybe_unused]]`** went on three cases that the throw variant does not call:
  three compile failures on kvm-x86_64 and Cortex-M (`-Wunused-function`). Building one
  preset of the throw variant before the other four would have found them together.
- **`riscv_drivers_test`'s low-bits case.** The mutation `cause & 0xf` survived because
  my "local interrupt" value was 0x80000010, whose low bits are 0. The value is now
  0x80000013. Cause: I picked the test value without the mutation in mind.

## The work product

- **API.** One macro per HAL, with a strong definition replacing a weak alias, is
  zero-cost and checked. Its limit is one hook per image.
- **AArch64 hooks a whole vector kind.** The route runs before the HAL acknowledges the
  interrupt, so it cannot know the INTID without acknowledging it. Is a per-INTID hook
  through the GIC the right next step? Only partly:
  - `qemu-aarch64-kernel` boots raspi3b, whose interrupts go through the BCM2836 local
    controller and the BCM2835 controller, not a GIC. A GIC-only filter covers the UEFI
    preset and leaves the kernel boards out.
  - The cheap form is a filter in the image's route that reads the highest pending
    interrupt without acknowledging it (`ICC_HPPIR1_EL1`, or GICv2's `GICC_HPPIR`).
    This needs no HAL change, so it stays pay-for-use. It is racy only when a
    higher-priority line arrives between the read and the HAL's acknowledge. On the
    BCM boards the equivalent is reading the pending registers.
  - The robust form is a hook point after the HAL's acknowledge, per line (a
    `route_line(intid)` alias). That costs a call per IRQ unless the HAL reads the hook
    through a weak undefined symbol, which still costs a compare and a branch.
  - I would wait for the first user, a latency measurement on one line, and give it
    the HPPIR filter per controller. Not worth doing now.
- **Survivor 1, Cortex-M: the system route's IPSR check** (`if (active_exception() ==
  Exception)`). It survives because the image takes no system exception besides the
  hooked one. A test that reaches it is a third image, about 0.3 s on QEMU, that hooks
  SysTick and then pends PendSV (`ICSR.PENDSVSET`, bit 28 at 0xE000ED04):
  - with the check, PendSV goes to `vtr_cm_unexpected`, which reports it and panics;
    the image expects that line and status;
  - with the mutation, the hook runs on PendSV, the image prints its own line, and the
    expected panic does not occur.
- **Survivor 2, RV32: the stack switch's `csrw mscratch, s0`.** This handoff lets a
  fault inside the hook stack its trap on the trap stack, below the current trap's
  frame. Without it, a nested trap would swap in the interrupted sp and write its frame
  over the hook's own frames. No hook faults, so it survives. Every fault panics in the
  HAL, so a test can tell the difference only through the panic report. The proposal:
  - the HAL's fault report prints the sp the trap was taken on;
  - an image (`interrupt_hook_fault`, RV32 only) whose hook runs `unimp` expects the
    reported sp to be inside the trap stack.
  That is one HAL print and one small image, worth it the next time the RV32 fault
  report is touched.
- **The EHABI side.** Putting the decoder in `unwind`, with only the PSP read in
  `hal/cortex_m`, was better than the plan's design (a `hal/cortex_m` hook
  `vtr_cm_exception_frame`). The stacked frame is plain memory, the decoder is tested on
  the host, and the HAL adds 6 bytes. The +324 B on Cortex-M's `unwind_frames` is the
  crossing in `_Unwind_Backtrace`, which every image that links the unwinder pays.
  Making it opt-in would need `_Unwind_Backtrace` to take a policy at link time. I would
  not do it for 324 B.
- **Files.** `tests/freestanding/interrupt_hook.cpp` is about 370 lines of per-arch
  `#if` blocks. If a second image uses the hook, a per-arch helper header for "raise my
  timer / is this the handler" would be the split.

## Scripts and tools

- **`tools/size/image_sizes.py --compare BASE_DIR NEW_DIR`.** I hand-wrote `compare.py`
  in the scratchpad, ran it four times, and filtered the llvm-readelf byte diffs by
  hand. Its output would be per section and per symbol, with the size delta and whether
  only relocations or line constants differ. This tool is already a 13h item from the
  E6 self-review; this is a second request for it.
- **`ci.sh build-test` with more than one preset.** It should either take several
  presets or refuse extra arguments. Today it ignores them and reports `[ok]`.
- **`mutate.py --spec` should say why a mutant is INVALID.** It prints "did not build"
  and the log is shared. I grepped `build/logs/linux-gcc-build.log` by hand for the
  first `error:` line; that one line would save the grep.
- **`mutate.py`'s restore.** Set `PYTHONDONTWRITEBYTECODE` for its oracles, and delete
  the restored file's `.pyc`. See Rework.

## Instructions

- `.claude/rules/tests.md`: "A mutation that deletes a parameter's only use writes
  `(void)name;` in its `to`". This rule arrived with my merge. It should also cover
  constants and locals, and tautological comparisons: "a mutation must build under
  `-Werror`; to disable a condition, use `& 0` or `&& false`, not a comparison the
  compiler can prove constant".
- The brief said "`tools/ci.sh build-test` passes on the five no-OS presets". It did
  not say this means five invocations, and the tool accepted five arguments silently.
- vtr-worker.md: "Before the first gate, run every test `tools/check.py list
  <component>` names". I did, but the gate failure was in `deps`, which no component's
  list names. The rule could add "and `ci.sh deps` once", which costs about a minute.

## Recommendations

1. **script:** `mutate.py` sets `PYTHONDONTWRITEBYTECODE` for oracles and deletes the
   restored file's `__pycache__` entry. `ci.sh` and `check.py` need neither.
2. **script:** `ci.sh build-test` takes several presets or refuses extra arguments.
3. **script:** `mutate.py` prints the first compiler error of an INVALID mutant.
4. **rule** (`tests.md`): a mutation builds under `-Werror`; use `& 0` or `&& false`.
5. **agent** (vtr-worker.md): run `ci.sh deps` once before the first gate loop.
6. **code** (`hal/riscv`, when its fault report is next touched): print the trap sp,
   and add an `interrupt_hook_fault` image that kills the `mscratch` survivor.
7. **code** (Cortex-M): an image that hooks SysTick and pends PendSV, to kill the IPSR
   survivor (about 0.3 s).
8. **code** (AArch64, on first use): a per-line filter in the image's route through
   the controller's highest-pending register, one per controller (GIC and BCM2836), not
   a HAL change.
