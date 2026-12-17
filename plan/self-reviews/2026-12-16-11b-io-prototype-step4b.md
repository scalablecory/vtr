# Self-review: io-prototype step 4, second session (entry blocks, the reader's append policy)

## Header

- Date: 2026-12-16.
- Task: finish step 4 of `plan/adhoc/io-prototype.md`: item 0 (entries in blocks), item 3
  (the server over `io::stream`), item 4 (native over `tcp_exchange_stream`), item 5
  (measures).
- Branch: `worktree-agent-abf9d8b6b008c47cf`; final commit 184dea54. The lead pointed
  `io-prototype` at it; there was no merge onto main (the branch stays off main until the
  owner's verdict).
- Landed: item 0 (blocks through `arena_ref`; browser head 5987.8 to 5620.7 instructions,
  main's `head_parser` 5688.8), and item 3's first unit (`io::reader`'s append policy,
  `window()`, `stream_reads_into`, `byte_stream_as_stream::read_into`). The design of the
  rest of item 3 is in the log. Not done: the server's conversion, items 4 and 5.
- Lead's notes: none from a merge. The lead asked for one point: the first-block hint
  counts body and pipelined bytes (section 5).

## Process

- Item 0 took most of the session, in three rounds: blocks through `arena_ref`; a
  template builder (the owner's first answer); then discarding the template for the
  owner's single-arena answer. Each round rebuilt and remeasured the same two `insn.py`
  cases. The template conversion (a 529-line patch, callers half converted) was the
  costly part. Done again, I would have measured the variants as bench-only experiments
  (a macro in `http_bench`, which is what (b) and (d) were) and touched no caller until
  the type question was answered. The lead's message (1) asked for an explanation and
  options, not a conversion.
- Item 3 began with a full read of the server (2,548 lines across four headers) before
  any code. That read was needed for the design, but it cost the context that the
  conversion needed. The reader extension, which is self-contained, should have come
  first, and then the server read one function at a time as it was converted.
- I ran tests at the right grain: one target per run, both compilers at each first
  build, mutation entries right after their tests.

## Inefficiency

- Three `insn.py` sessions over the same two filters, each a build of `http_bench` plus
  two callgrind runs (about a minute each). I typed the `find build/... -name
  http_bench` and the loop over the two filters by hand each time.
- The template patch's callers: CTAD failures in `http_test` (`testing::entries<>`
  converts only to `arena_ref`), `compare.cpp` and `scan_fuzz` cost three build-fix
  rounds, all thrown away.
- The `async_io_stream_test` mutation rerun (`--test async_io_stream_test`, 35 mutants)
  took over three minutes in the foreground before it moved to the background. Its
  `--estimate` would have said so.
- Waiting on mutation runs: while one runs, only Markdown may change, so I wrote the log
  during them. That worked, but I serialized the http source edits behind the
  async-io run when they touched no file it mutates (the rule allows that; I was
  cautious).

## Rework

- `std::conditional_t` over the read and `read_into` awaiter types instantiated both
  branches (a stream without `read_into` failed to compile). Cause: a known C++ trap I
  did not check first. Fixed with a `make_read` helper whose `decltype` picks one
  branch.
- GCC rejected the constructors' `requires` clauses naming a private static member
  (`appends`), and CTAD then failed. Clang accepted it. Cause: written and built on
  Clang only; the gcc build at the first unit caught it, as the rule intends.
- A test expectation (a fill merging the held rest) was wrong for append, where
  `consume` already merges. Cause: I wrote the test from the carry policy's behaviour.
- In the plan tick I wrote "still 71 more than main's `head_parser`" when 5617.7 is
  fewer than 5688.8. I caught it when retaking the numbers. Cause: a sign read from
  memory instead of from the table.
- Mutation entries: two survived (#100, the non-adjacent run move; #104, the budget's
  room) and one was invalid (unused constants under `-Werror`). Causes: #100's test
  checked the fields' values, which a run overflowing into the arena's gap leaves
  intact; #104 had no case where a block's room exceeds its filled entries; #102's
  oracle was a test whose first block is 1 anyway. Each test was strengthened, then
  rerun: 5 of 5 killed.
- The allocation-site case in `http_entries_test` and the `hello_web_memory` peaks
  changed with the blocks. I knew from the earlier session that they would; the brief
  asked to update the peaks, so this was expected work, not rework.

## The work product

- **The first-block hint counts the body and the pipelined requests** (the lead's point).
  `fields_ahead` is `end - pos` at the request line's end: every byte after it in the
  buffer, including the body and the requests behind. So `hello_web_memory`'s peaks rose
  by 32 bytes (one spare entry) on the GETs and 128 on the POST (four spare entries).
  The block is too large exactly when a buffer holds more than the head.
- **Should the hint stop at the head's end?** Not by finding the end first. The kernel
  learns where the head ends only when it reaches CRLF CRLF, after every field has been
  handed to the builder, so the entries are already allocated by then. Knowing the end
  earlier means a scan for CRLF CRLF before the fields: a second pass over the head,
  which is what the old parser's line count was (`field_lines`, 235 instructions per
  browser head) and what the blocks replaced. A memchr-style scan for the first
  CRLF CRLF would cost less than counting lines, but it is still a pass over every byte
  of the head.
- **What I recommend instead:** keep the hint as it is and give the block's unused tail
  back when the head ends. In `finish()` the builder knows `field_count` and `room_`. If
  its block is still the arena's last allocation (nothing allocated since: the same test
  `grow_entries` makes), the arena moves its top back by `(room_ - field_count)` entries.
  That needs one arena operation: shrink the last allocation, cheap for a bump arena.
  The single arena the owner asked for should have it. Then the peak is the entries
  used, there is no extra pass, and the first block can stay generous (it could even
  start at `max_first` always). With today's `arena_ref` there is no such operation. A
  temporary alternative is to cap the hint at the bytes to the next CRLF CRLF only on
  the pipelined path, which is not worth the complexity before the single arena lands.
- The reader's two policies in one class template are right for the server (one code
  path over `window()`), but `fill_awaiter` now has three paths (no read, `read_into`,
  read plus copy). If a third policy appears, the policies should become small
  strategy types.
- `byte_stream_as_stream::read_into_awaiter` duplicates most of `read_awaiter`'s
  `await_suspend`. Worth folding into a shared base when the adapter next changes, not
  now.

## Scripts and tools

- `insn.py` over a named benchmark target: I ran "build `http_bench`, find its binary,
  run `insn.py` once per filter" three times. Proposal: `tools/perf/insn.py --target
  http_bench -p linux-clang --filter A --filter B`, which builds the target through
  `check.py`, resolves the binary from the build tree and prints one line per filter.
  It would also refuse a filter that selects more than one case (insn.py sums every
  match; the log already notes a rename made to avoid that).
- An experiment harness for "the same benchmark under N compile-time variants": a
  `-D` per variant, built into separate binaries, with one `insn.py` table out. That
  would have replaced the template patch round entirely. Proposal: `tools/perf/variants.py
  TARGET --define NAME=... ... --filter ...`, printing variant × case.
- `check_release.py` run by hand on a component directory fails with a traceback
  (`vtr-manifest.json` not found): it is meant to be run through the gate. A usage
  message would have saved the attempt.

## Instructions

- The brief asked for items 0 to 5 in one session, with item 3 estimated at about 1,600
  lines. With item 0's design question going back to the owner twice, that did not fit.
  The brief's stop-point clause ("if long, stop at a commit that builds and passes")
  worked as intended. A brief whose item 0 has an open design question could say so:
  "measure options; do not convert callers until the type is settled".
- `vtr-worker.md`, "Cost": "A change to a library an image links ... runs
  `footprint.py diff --symbols` at its first build". The blocks change is in `http`,
  which `hello_web` links, and I did not run the diff. The rule applied, and I missed
  it while measuring instructions. The report says it was not run.
- `.claude/rules/tests.md`: "A test that asserts an arena peak ... first lists every
  allocation on the path". I updated the peaks' comment to name the entry block's
  spare room. The rule held; it does not say to explain *why* a peak moved, which is
  what a reader needs here.

## Recommendations

- [code] The single arena gets "shrink the last allocation". `request_builder::finish`
  uses it to give back the entry block's unused tail, bringing the hello-web peaks back
  to their earlier values without another pass over the head. Do not add a CRLF CRLF
  pre-scan to bound the hint.
- [script] `insn.py --target NAME -p PRESET --filter A --filter B`, which builds,
  resolves the binary and refuses a filter matching two cases.
- [script] `tools/perf/variants.py` for compile-time variant tables (instructions per
  case per `-D` variant), so design options are measured without converting callers.
- [prompt] For an item whose design is with the owner: "measure the options in the
  benchmark; convert no callers until the answer".
- [agent] Under "Cost", name `footprint.py diff` as due also for a library change made
  for an instruction count (it is easy to skip when the measure in hand is `insn.py`).
- [rule] `check_release.py` gets a usage message when run on a directory outside the
  gate, or the rules say to run it only through `gate --only release`.
