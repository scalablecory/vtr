# Self-review: 12g T1, a `when_all` child without the async frame header

- Date: 2026-12-21
- Task: zero cost for `when_all` children in a program without throw-trace's capture
- Plan item: `plan/phase-12g-showcase.md`, T1's `when_all` child sub-item
- Branch: `worktree-agent-a30c7a55e8b286a3d`, tip `d1f0f04b`; merged to main as
  `2033edf1`
- Lead's notes: merged and pushed, deps rc=0, no fixes after the merge. T1 stays open
  on the per-symbol residual (GCC +2, Clang +3 bytes), which is the owner's call.

## Process

- What worked: before writing any design code I built a **synthetic zero**. That was
  main with the pre-T1 child pasted back in (state pointer only, the plain boundary on
  the state's slot, the task awaiter's `static_assert` disabled). The pre-T1 commit
  42c1e5db differs from main in the frame allocator, which buried the `when_all` delta
  in about 5 KB of allocator symbol churn. Against the zero, main's cost was clean
  (Clang +742, GCC +206, frames +16), and each design was one build and two diffs. The
  design I built first came in under the zero, so no second attempt was needed.
- The design came from reading the starter's existing fix (`settle_awaiter`, no
  rethrow, a panicking `unhandled_exception`) before writing code. Without the rethrow
  the child needs no boundary at all, which made the previous estimate's "second
  wrapped boundary" unnecessary. The low-bit tag then removed the continuation word.
- I would have found the tests that read an image earlier by checking which images
  actually instantiate coro's `when_all` (`nm | grep when_all_run`) before choosing
  them. `web_app_uefi` and `hello_minimal` both diffed +0 because neither links it,
  and that cost two image builds (about 6 minutes). `hello_web` and `web_app_kernel`
  do link it.

## Inefficiency

- **Waiting with `sleep` on background jobs.** The harness moved each long `sleep N;
  cat` to the background after 180 s, which doubled the notifications. A plain end of
  turn on the job's notice would have been cleaner. About eight such waits.
- **The image-diff pick:** the two +0 builds above, and `web_app_kernel` named on
  qemu-aarch64 first (an unknown target there; its preset is qemu-aarch64-kernel).
  `footprint.py` reported this only after a configure.
- **throw-trace's mutation closing selection:** `--since main` selects 58 entries (~58
  min) because `async_frame.hpp` is in every oracle. I ran `--test
  throw_trace_awaited_test` (11 entries, 28 s), as the previous worker did. That
  self-review's recommendation is still open.

## Rework

- **INVALID mutant:** the continuation-store mutant left `child` unused, and GCC
  `-Werror` refused it. `tests.md` already says to write `(void)name;`. I applied it to
  conditions but not to a parameter that becomes unused. One rerun of a single entry.
- **`readme_image.py measure --build --check` failed on my own -512 bytes**, as the
  previous self-review predicted. One rerun without `--check`.

## The work product

- The tagged link puts a second implicit rule into the walk: "a word with the low bit
  set names a join". It holds because frame addresses are pointer-aligned (asserted
  through the state's alignment). Cortex-M Thumb function pointers have bit 0 set, but
  the link is a data pointer, so that does not apply.
- Per-symbol growth of +2 and +3 bytes remains (a displacement byte through the tagged
  link). I left it as an open sub-item rather than tick T1. Every program is smaller
  than pre-T1, so the cost is notional. A plan Done-when that says "identical" should
  say whether it means per symbol or per program.
- `dns::detail::race_child` has the same header cost (two words and a store-then-move).
  Its body throws, so this design does not carry over. It is now an unticked sub-item
  under T1.
- `child_awaiter` reaches the state through the task's continuation, not a stored
  pointer, so its frame gains no word. That is less obvious to read; the comment on
  `await_resume` says so.

## Scripts and tools

- **`footprint.py diff --base-patch FILE`** (or `--synthetic-base`): build the base
  revision with a patch applied. That is how I built the synthetic zero, by hand with
  edits, build, copy and `git checkout`. It would also have replaced the previous
  worker's scratch-worktree routine.
- **`footprint.py links IMAGE SYMBOL-REGEX -p PRESET`**, or a `--require-symbol` on
  `diff`: before a costly image diff, it says whether the image links the changed code.
  The worker rules already ask for this ("nm it first"); a tool would make it one
  command.
- **`frames.py` pattern help:** `when_all_run`'s demangled name begins with its return
  type, so a `^vtr::detail::when_all_run` pattern matches nothing. Printing what the
  pattern is matched against (the previous self-review's request) would have saved a
  look.

## Instructions

- The brief was right to ask for a gated `when_all` program first and pre-T1 numbers.
  It did not anticipate that pre-T1 is not comparable on its own because of allocator
  churn. A line such as "build a synthetic baseline: main with the old shape" would
  help the next pay-for-use brief.
- "coro's await and frame code identical to before T1" (the Done-when) is ambiguous
  between per symbol and per program, so T1's closure now waits on the owner.
- `vtr-worker.md`: "Measure an image that links the changed code (`nm` it first)" was
  right. I nm'd only after the +0, not before.

## Recommendations

- **script:** `footprint.py diff --base-patch` for synthetic baselines.
- **script:** `footprint.py links` (or `diff --require-symbol`) before an image build.
- **prompt:** pay-for-use briefs name the synthetic-zero method when the old commit has
  unrelated churn.
- **plan:** Done-when lines for footprint say per symbol or per program.
- **rule (`tests.md`):** the `(void)name;` rule also covers a parameter that a mutant
  stops using.
- **plan:** the dns `race_child` sub-item (added under T1).
