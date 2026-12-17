# Self-review: 12g (j), one arena type (the design)

- Date: 2026-12-16
- Task: the design sub-item of 12g (j), "One arena type": a decision record, no code
- Branch: worktree-agent-afcce9a2c20105401, commit ff83d3f6; merged as 9e238f90
- Merge notes: none from the lead beyond "merged"; no conflicts reported.

## Process

- The worktree started at d5e8e6de, one commit before the item existed on main (7aac117a).
  My first grep for "One arena type" found nothing and I spent a call grepping "arena" in
  the phase file before checking `git log main`. Merging main first, as the agent file says
  when the brief mentions plan movement, would have saved it; the brief did not say the
  item was that new.
- Reading order worked: arena.hpp and arena_ref.hpp, spill_arena, the cited decision items
  (`tools/decisions.py items` then the line ranges), then the user list. Reading
  `buffer_pool` and `lease::detach()` early settled how a page is held (unpack the lease
  into the page header) before I wrote anything.
- I settled the migration's shape late. Only after drafting the class did I see that
  keeping `allocate(size_t, size_t)` (with `__builtin_constant_p`) instead of a consteval
  alignment type lets `arena_ref` wrap the new arena during migration, which is what makes
  the step order buildable. Measuring both forms first, then designing the migration from
  the chosen signature, would have been the right order; it cost one extra probe build
  per compiler.
- The users list had to be widened twice: `span_arena` users inside http
  (`server_response.hpp`'s stack scratch, the pipeline's lease) only showed up when I
  grepped `span_arena` alone, and they forced item 2's "arena over a caller's room". The
  brief's grep pattern did not include `span_arena`'s internal users' shape or
  `arena_operations`.

## Inefficiency

- First probe build measured `make<field>` (zeroing 32 bytes) against a bare bump that
  constructs nothing, and the compiler folded `end_` to a constant through a static
  object: both numbers were useless (293 vs 241). Two rebuilds and six callgrind runs per
  compiler to get a fair harness (allocate-only adapters, the object reached through a
  volatile pointer). About 10 minutes.
- One probe run silently measured a stale binary: `probe.py --no-run` failed to compile
  (an `align_t` redefinition) and my loop went on to run `insn.py` on the previous
  binary, printing plausible numbers. I caught it only because the output repeated the
  earlier figures exactly. The `tail -1` I used on probe.py's output hid the "2 errors"
  line's context.
- `ci.sh deps` took 156 s for a text-only change; expected, but it is the longest step of
  the item.
- docs_check flagged the proposed component path in backticks; the agent file says to
  write a not-yet-existing file as plain text, and I knew it, but wrote backticks anyway
  and fixed six spots afterwards.

## Rework

- The h2 storage claim ("stream slots in the connection's fixed table") was wrong in my
  first draft: the arena is in `stream_ctx` in the server's `ctx_` array, not in
  `connection_storage`'s slots. Found by checking before commit; cause: writing from
  memory of a grep line instead of reading the struct.
- `http2::client_request::arena` was the wrong name (it is `client_response`), and the
  showcase section name was a guess. Same cause.
- Item 8 first said every hello_web route fits one 4 KiB page, contradicting the open
  question's (correct) note that `/ntp` takes two blocks.

## The work product

- The record is long (about 400 lines) because it carries the class code, the migration
  and the test mapping. The test mapping (item 6) could be shorter if the code step
  writes it as the test's own comment; worth leaving as is until the code lands.
- The `arena_memory` heap hooks are function pointers: a reviewer may read them as the
  erasure the owner refused. The record says why they are not (one call per page), but
  an owner question on it might have been fairer than deciding.
- The 431 to 503 change is a behaviour change inside a design item; it follows from
  "no ceiling", but it touches several tests the step 2 worker must convert. It is stated
  in the record and the plan, which is where it belongs.
- The probe in `research/arena-fast-path/` is the right place; a benchmark in the new
  component (step 1) will supersede it.

## Scripts and tools

- `insn.py` over several benchmarks of one binary: I ran a shell loop of six `insn.py
  --filter X` calls per compiler, twice per variant change. Proposal: `insn.py --each`
  (every benchmark the binary lists, one line each, one callgrind pair per benchmark) and
  `--minus NAME` (subtract a baseline benchmark and divide by a `--per N`), printing the
  table I computed by hand. Would have saved four loops and the hand arithmetic.
- `probe.py` then `insn.py`: `probe.py` should exit non-zero on a compile failure in a way
  a `&&` chain stops on (it may already; my `| tail -1` swallowed the status). A
  `probe.py --insn FILTER` mode that builds and counts in one step would remove the stale
  binary trap entirely.
- `probe.py` lacks `tools/bench/include` on its include path; every benchmark probe needs
  `--flags=-Itools/bench/include`.

## Instructions

- The brief's user grep (`arena_ref\|span_arena\|...`) was right but its list "grouped by
  component" needs a second pass for each type's internal uses; the brief could say
  "including uses of span_arena as scratch inside a library".
- The agent file: "A file that does not exist yet (a proposal) is written as plain text,
  not in backticks" sits under the documents-only build bullet; a decision record that
  proposes a component hits it in every item. Worth repeating in the decision template.
- The brief said "Measure that path's instructions with a probe against the bare bump",
  which was clear; it did not say whether gcc numbers were wanted. I gave both.

## Recommendations

- script: `insn.py --each --minus BASE --per N` for probe tables.
- script: `probe.py` builds `tools/bench/include` into its include path; optionally
  `--insn FILTER`.
- prompt: a design brief that names "the users" also asks for each type's internal
  scratch uses, not only its interface uses.
- rule (decision template): a proposed path is plain text until it exists.
- agent: when the brief cites a plan item, merge main before the first grep for it.
