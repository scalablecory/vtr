# Self-review: logical stack traces research (13j, 12d (b) and (c))

## Header
- Date: 2026-12-14.
- Task: the owner's research request: a logical stack trace showing `co_await`s for every
  throw, through coroutines, with nothing at throw or call sites; and whether the
  exception model is the best available.
- Plan items: 12d's error-page sub-items (b) and (c) and the "coroutines in the trace"
  note, rewritten; 13j's new T1 to T11 and E11's added sentence.
- Branch: `worktree-agent-accedeeb04e128eb4`. Commit `8c4bf587`, which main
  fast-forwarded to (no merge commit).
- Lead's merge notes: merged without conflicts; the lead asked for this review and for a
  verdict on the Clang 20 -O2 root-frame oddity.

## Process
In order, the work went like this:
1. I read 0105, the 12d and 13j sections, `task.hpp` and the research format.
2. I sent three web-fetch agents out in parallel: folly; libunifex, the papers and
   Boost; Swift, LLVM and Rust.
3. While they ran, I wrote the probe.
4. I wrote the documents after the first numbers came in.

That order was right. The fetches took 70 to 130 s each and returned while the probe
compiled.

Knowing the outcome, I would change three things:
- **The design space before the first probe.** I wrote four variants (0 to 3), then
  added 4 and 5 after reasoning about inline resumes. Inline resume (one coroutine
  resuming another from an event's `set`) is the case that separates the designs. Had I
  listed the resume sites first (`grep '\.resume()'`: 41 outside tests and the executor),
  the scenario and variant 5 would have been in the first run, and I would have saved
  one full matrix run (about 8 minutes of callgrind under load 14).
- **Drafting text before the last numbers.** I drafted 0107 and the research table with
  variant 2's costs as "the full tier". Variant 5 then cost more (leaf 10 against 8 Ir,
  child 82 against 71), and I had to rewrite the numbers in three places.
- **Reading the merged 0105 before drafting 0107.** I read it only when the lead told
  me. Its ring-by-address and wrap targets shaped items 6 and 7, and I happened to be
  consistent with them.

## Inefficiency
- **Callgrind under load 14:** each `run.py` matrix took 3 to 8 minutes (2 compilers ×
  up to 6 variants × 4 callgrind runs). The first run went past the 120 s foreground
  limit and was moved to the background. I ran the matrix three times in full; only the
  last was needed. `--variants` existed; I should have run only the new variant against
  the baseline.
- **An early, wasted symbolization run:** before the matrix ran on both compilers, a run
  with `--skip-callgrind` lost its whole Clang half to a segfault (the oddity below),
  and I worked around it before understanding it.
- **About ten minutes reducing the oddity**, which ended without a reproducer. That was
  spent at the lead's request, after the merge.

## Rework
- **A null continuation resumed:** my promise returned `from_address(0)` for a root
  instead of `noop_coroutine()`. Both compilers crashed. The cause was my own mistake,
  where `vtr::task` defaults its continuation to noop. A wrong assumption.
- **The frame named by its resume word:** GCC nulls the resume pointer before
  `unhandled_exception`, so variant 1's innermost frame printed blank. I switched to the
  destroy word. The fact that Clang's elided frames hold `.cleanup` there came out of
  the same rerun. A missing fact; Clang's coroutine debugging page says the destroy
  function is the type source, and I had read it only through the agent's summary.
- **Names wrong in two ways:** `addr2line -f` gave inlined callees' names
  (`promise_base::~promise_base`), and then my nm lookup subtracted 1 from function entry
  addresses, giving the previous function. I fixed both in `run.py`.
- **`run.py` crashed** on a `(nil)` frame in the machine list.
- **`sed -i` refused** by the shell-edit hook: I used Edit instead. My own slip.
- **The boundary hook rewritten:** the first 0107 item 3 had `unhandled_exception`'s
  helper call a new hook, which is code in every program. After rereading the
  pay-for-use rule I moved the capture to wrapping the existing out-of-line call. It
  finds the frame from the stored exception's address, so nothing is added. The design
  was caught by the invariant, not by a check.
- **An unnamespaced `}`** in `interpose_probe.cpp` failed clang-format.
  `check.py lint --format-only` reported "no changed C++ sources" for untracked files, so
  I ran clang-format-20 directly after staging (see Scripts).

## The Clang 20 -O2 root-frame oddity: a compiler bug, not the probe's UB
**What happens.** The probe's `run(task<T>)` is a template inlined into `main`.
Compiled that way at -O2 (with or without `[[clang::coro_await_elidable]]`, with or
without stack coloring, with ASan), the root task's frame is elided onto `main`'s stack
and then resumed uninitialized. In the disassembly of `main`'s `throws` branch, `main`
stores `&frame` (`rsp+0x138`) into the global `ready[]` and calls `run_ready()`, with no
call to the `connection(int)` ramp and no store of the resume or destroy pointers before
it. The first `resume()` jumps through stale stack (libstdc++'s vtable words, then 0).
-O1 runs correctly, as do GCC 14 and the noinline runner.

**Why it is not UB.**
- The handle is released from the task and stored into a global array.
- That array is read by a noinline function while `main`'s frame is live.
- The frame is destroyed by `run` itself after the loop.

Nothing is used after its lifetime, and every access goes through the handle. An
escaping pointer to an alloca does not let the optimizer delete the stores that
initialize it. Deleting the whole ramp of a coroutine whose frame escapes is a
miscompile.

**Not reduced.** A 40-line version (same task shape, same queue, class-specific
`operator new`, `run` inlined) runs correctly. So the trigger is something else in the
probe: the `try`/`catch` in `connection`, the nested awaited chain, `exception_ptr` in
the promise, or `main`'s several `run` calls. No reducer (cvise or creduce) is
installed. The oracle would be "runs at -O1, crashes at -O2", with the probe at commit
`8c4bf587` and `run` made inline.

**Worth filing:** yes. It silently resumes garbage, and `exec::run` and the tests'
runners have the same shape (a runner taking a task by value and resuming it through a
queue). The tree's linux-clang tests pass, so no vtr runner is known to be exposed. The
next step is a cvise reduction (installing it needs a decision record as a dev tool, or
can be done outside the tree), then an LLVM issue, plus a test that inlines `exec::run`
of a task with a try block under linux-clang. I recommend it as a 13j E7 sub-item for
the lead to place.

## The work product
- **The probe is one file with `#if VARIANT` in eleven places.** It reads poorly: the
  ENTER/LEAVE macros and three numbering edits (`>= 3` became `== 3`) show it grew
  without a plan. Six small files sharing one header would be clearer. Not worth doing
  now; it is a research probe, and `run.py` reproduces it.
- **Decision 0107 has eleven items** spanning two things: the async frame mechanism
  (1 to 5, 9, 10) and additions to the exception model (6 to 8, 11). It would be easier
  to accept in two parts: the owner could accept the mechanism and argue about causes,
  joins and cross-core separately. Worth splitting at acceptance if the owner hesitates
  on 8 or 11.
- **T7 (joins keep dropped traces) and T8 (cross-core origin)** are the least grounded
  items: neither was probed, and T8 needs a multicore test fixture I did not check
  exists. They are written with "done" criteria, but the lead should treat them as lower
  confidence than T1 to T4.
- **The measured costs are from a model of `vtr::task`, not the tree.** The real
  per-site code growth in an M1 image is unmeasured. T3's "done" requires it, which is
  right; the research says "probe" throughout.
- **The image symbol-table numbers** come from `web_app_uefi.elf` in the main checkout's
  build directory, which is stale relative to the tree (built before the exception
  work's last merges).

## Scripts and tools
- **Instruction cost per iteration.** I ran callgrind at two loop counts and took the
  difference twice, once in `run.py` and once as an inline shell loop for the per-throw
  numbers. Proposal: `tools/probe.py --ir MODE N1 N2` builds the probe and prints
  "instructions per iteration", (Ir(N2) - Ir(N1)) / (N2 - N1), one line. It is
  load-independent, which matters on this shared machine; it would have replaced both
  the shell loop and part of `run.py`.
- **Function-symbol statistics of an image.** I ran ad-hoc `nm | awk | python` for
  counts, name bytes and front-coded bytes. Proposal: `tools/footprint/symbols.py IMAGE`
  prints function count, mangled and demangled name bytes and front-coded bytes, one
  line, for sizing an embedded symbol table (T9).
- **`check.py lint --format-only FILE`** said "no changed C++ sources" for untracked
  files and formatted nothing, which reads like success. It should format the files
  named whether or not git tracks them, or say that it skipped them.
- **`tools/decisions.py check`** printed "96 records" before and after 0107 was staged.
  I could not tell whether it saw the new record. It could print the newest record
  number it read.
- **A reducer:** no cvise or creduce on the machine. Compiler-bug reports (this one,
  GCC's await operands) need one.

## Instructions
- **The brief said for (c):** "an embedded symbol table or the build id and an offline
  tool, decided and recorded in 0105". 0105 was off limits, so I recorded the choice in
  0107 item 10. The plan text now cites 0107. The brief's two lines conflicted; it
  should have named where the record goes.
- **The vtr-worker rule** "A file that does not exist yet (a proposal) is written as
  plain text" worked well, as did docs_check catching nothing. But FORMAT.md's "every
  `file:line` cited ... re-read at that commit" can't be followed for web sources read
  by a subagent. I cited files and sections instead of lines, and said which were read
  only in part (P2300R10's first third) or not at all (P0709's PDF). FORMAT.md could say
  what to do when a source is read through an agent.
- **The brief's "LIGHT: probes only"** fit. Callgrind kept the measurements valid at
  load 14 where timing would not have.

## Recommendations
- **[script]** `tools/probe.py --ir MODE N1 N2`: instructions per iteration by
  callgrind, one line.
- **[script]** `tools/footprint/symbols.py IMAGE`: function count and name-table sizes,
  for T9.
- **[script]** `check.py lint --format-only` formats untracked files it is given, or says
  it skipped them.
- **[plan]** A 13j E7 sub-item: reduce and file the Clang 20 -O2 ramp elision bug, and
  add a linux-clang test that inlines `exec::run` of a task with a `try` block.
- **[rule]** `research/FORMAT.md`: how to cite a web source read through a subagent
  (file and section, and "read in part" stated).
- **[prompt]** For research briefs that touch an off-limits record, name the record the
  choices go in.
- **[skill]** `measure`: when the machine is loaded, prefer callgrind instruction counts
  for per-operation costs, and say so in the evidence.
