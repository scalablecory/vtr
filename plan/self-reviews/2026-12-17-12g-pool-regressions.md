# Self-review: 12g pool and arena regressions

- Date: 2026-12-17
- Task: recover the measured regressions under 12g's "Pools draw pages on demand" item
  (default_pool's fast path, the arena fixes' cost, the paged pool, `setup_pages`).
- Branch: `worktree-agent-a2d01a9975fbe713e`, last commit 58d34bf9. The lead merged it
  and is running the QEMU tests I skipped (stopped early at the usage limit).

## Process

- The work that paid was reading the disassembly of each fast path first: every
  regression was a cold call sharing a function with the hot path, so the hot path
  saved registers. A leaf fast path with noinline slow paths and tail calls fixed all
  three default_pool numbers and the arena's rewind. I should have started there,
  before the structural ideas the plan suggested (bucket mask, `{arena, taken}` pair,
  growing slabs).
- I built only on linux-clang at first. The worker file says to build a changed header
  on both compilers at its first build. A forward declaration of `pool_allocate` was
  rejected by GCC (`-Werror=attributes`, an inline declaration after a noinline one).
  The arena mutation run then failed every baseline on linux-gcc, which cost one whole
  run.
- I measured each attempt against base binaries copied to the scratchpad. That made it
  cheap to keep or revert an attempt, and every number in the report comes from one.

## Inefficiency

- The `release` rework took four measure, edit and rebuild rounds (+11, then +3, then
  +1 on the round trips). Each round was a missing short path or a non-tail call. I
  could have seen each one in `objdump` before measuring.
- The first linux-asan run of the dependents' tests failed at once. The list I built
  from `check.py list` named `http_frames` and `http_frames_awaited`, which linux-asan
  does not register, so I had to run the list again.
- I chose filters for the new pools mutants by probing seven cases for each of three
  mutants with a scratch spec (21 builds). That worked, but it was slow.

## Rework

- The arena mutation entries went stale twice: once after the rewind and release
  refactor (8 entries), and again after the merge for the web spec. I ran
  `--check-spec` each time, as the rule says.
- I reverted `[[gnu::cold]]` on `arena::allocate_slow`: it left `parse_head` unchanged
  and made the round trips worse.
- I reverted a `take_slab` loop rewritten over locals: 9 bytes smaller, 1 instruction
  more.
- #70 in the arena spec was marked as an equivalent mutant (`"expect": "survives"`),
  but the new one-block path made it killable. The mark and its reason were wrong once
  the code moved; I fixed them but did not rerun the entry.

## The work product

- `arena.cpp`'s `release` now has three short paths before the general one. It is
  fast, but it is harder to read than the single function. The split-rewind version
  was faster still (rewind 84.1) but cost 196 bytes, and I chose the bytes.
- The paged pool's `pprev` field adds 8 bytes to every slab record. It is still within
  the record's bucket, so nothing grows.
- Open: the footprint diff on the final code, qemu-aarch64 included, was never taken.
  The kvm-x86_64 number in the report (.text -160) is from an intermediate version.

## Scripts and tools

- `tools/check.py list --exact C` prints test names for presets that may not have them.
  A `--preset P` filter would have avoided the failed linux-asan run.
- Choosing a mutation filter: a mode for `mutate.py` that runs one mutant against
  every `TEST_CASE` of an oracle, and prints which cases kill it, would replace my
  scratch probe spec (21 builds became 3).
- I compared symbol sizes with an `nm -S -C | grep | printf` pipeline four times.
  `footprint.py diff --symbols` builds both trees. A
  `footprint.py sizes IMAGE PATTERN` that reads an already built ELF would have been
  enough here.

## Instructions

- The brief said to measure with `insn.py --base` against the merge base. The tool
  takes a binary, not a revision, and the lead corrected that mid-task; the worker
  file now says so.
- The worker file says to "build a changed header template on linux-gcc and
  linux-clang both at its first build". I read that as covering templates only, but
  `pool.hpp`'s inline functions broke on GCC the same way. The line could say "a
  changed header".

## Recommendations

- script: `check.py list --exact C --preset P`, test names that exist on that preset.
- script: `mutate.py --find-filter`, which runs one mutant against each case of its
  oracle and names the cases that kill it.
- script: a `footprint.py sizes ELF REGEX` that prints symbol sizes without building.
- rule (vtr-worker): "build a changed header (template or inline) on both compilers at
  its first build".
- skill (measure): before a hot-path change, read the function's prologue in
  `objdump`; saved registers on the fast path mean a cold call shares the function.
