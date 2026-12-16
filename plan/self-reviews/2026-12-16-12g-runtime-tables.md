# Self-review: 0113 item 15, the stack's tables sized at run time (design)

- Date: 2026-12-16
- Task: the design of phase 12g, "Pools draw pages on demand", sub-item (i): write 0113
  item 15 and the migration sub-items (i1) to (i4).
- Branch: `worktree-agent-a83f19eb8f3f9ffd2`; design commit 171278c6, last cf47b4ad.
- Merge: on main; the lead added (i) to 0113 item 13's migration order (main 93436e6f),
  which I had left because the brief limited me to item 15.

## Process

Reading order was right: the plan item, 0113 whole, `stack_config.hpp`, `stack.hpp`'s
`storage<L>` and `tables`, then `alloc_conn`. Reading `alloc_conn` before deciding
between "sized once" and "chunks" mattered: its eight full-table walks (one per SYN at a
full table, one per ephemeral port candidate) are what a run-time limit of thousands
breaks, and they became step (i3). I would read 0113 item 13 against my steps before
reporting: the stale order there was mine to name in the report, and the lead fixed it.

## Inefficiency

- `gdb` on the image for `sizeof` failed (no type info for `vtr::net` in that image);
  one wasted call. A `tools/probe.py` file naming the element types through
  `decltype(stack::storage<L>::conns)::value_type` (a public member of a private type)
  worked at once and matched `nm -S`'s 105,664 exactly.
- Three greps to find the UEFI QEMU `-m` (it is `qemu_command`'s `memory=256` in
  `tools/test-runner/qemu_run.py`, not in the test's CMake or script).
- `ci.sh deps` twice (81 s, 73 s): before and after the merge, as the brief asks; the
  merge touched only plan files, so the second bought little.

## Rework

None after the commit. One estimate is weaker than it reads: QEMU hello_web's
conventional memory (about 230 MiB) is a guess, not measured; no logged boot line held
it. It is marked "to be read at step i4" in the record.

## The work product

- The hybrid (sized-once arrays for the index, timer heap, generations and directory;
  chunks for the 1,904-byte slots) keeps decision 0093's "arming cannot fail" and needs
  no rehash. The cost is two kinds of storage in one table, which (i2) must test at the
  boundary (a stale handle after a chunk came back).
- The .text estimate leans on removing `sized_stack`'s 4,930-byte constructor; the
  run-time constructor still zero-fills, in a loop, so the saving may be smaller. (i1)'s
  first `footprint.py diff` settles it.
- `protocol_stack` is a proposed name, not yet checked with `check.py list`.

## Scripts and tools

- A `tools/footprint/type_sizes.py IMAGE-OR-PRESET TYPE...` that prints `sizeof` of
  nested and private types (by generating the probe above) would have saved the gdb
  attempt and suits every "list the per-entry sizes" design task.
- `qemu_run.py --print-defaults` (memory, cpus per arch) would have answered the `-m`
  question in one call.

## Instructions

- The brief's "Commit a scratch plan file first" has no named place; I found the
  convention (`plan/adhoc/scratch-*.md`) only from git history. One line in the worker
  file ("a scratch plan goes in `plan/adhoc/scratch-<slug>.md`, removed before the
  report") would remove the search.
- "Edit only item 15, the open questions and the phase file's (i)" against a design
  whose migration steps belong in item 13 too: the brief could say whether item 13 is
  the worker's or the lead's.

## Recommendations

- agent: name the scratch plan's path in `.claude/agents/vtr-worker.md`.
- prompt: a design brief that adds migration steps says who updates the record's
  migration-order item.
- script: `type_sizes.py` for `sizeof` of private nested types through a probe.
- script: `qemu_run.py --print-defaults`.
