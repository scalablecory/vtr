# Self-review: phase 11b's I/O prototype, step 1

## Header

- Date: 2026-12-16
- Task: the `stream` concept, `io::reader`, `io::send_ring`, the adapters to and from
  `byte_stream`, the simulator's stream on the contract, and the contract suite
  (`plan/phase-11b-io-model.md`, "The prototype", first item; logged in
  `plan/adhoc/io-prototype.md`).
- Branch: `worktree-agent-a858f151afb675613`, kept as `io-prototype`; not merged to main
  until the owner's verdict. Last work commit b0a6318c (`script_stream` moved to
  `vtr/io/testing/`).
- Lead's notes: no merge; asked for `script_stream` in `vtr/io/testing/` for step 2, and
  for a plan for the adapter cases that do nothing over the old simulated stream.

## Process

- The order worked: design note first, then concepts, simulator stream and suite, all
  built together. The source-lint pass came after the first build, and two thirds of its
  99 findings were one-letter parameters in the suite (`r`, `s`, `f`). Running
  `source_lint.py` on the first header, before writing ten more in the same style, would
  have avoided a rename pass across 11 files.
- Every test passed on its first run, which proved nothing: the first mutation run
  found five weak tests (the reader's carry, the held merge, `until`'s bound, a release
  across the send ring's wrap, a redundant token check). Writing each entry right after
  its test, as `tests.md` says, would have found them while the code was fresh.
- The adapters' own failure paths (partial, failed, canceled writes; an empty source)
  were tested only after the suite passed through them. The suite's fixture over the old
  `sim::stream` completes every write at once, so those paths were unreached. Writing the
  scripted adapter tests first would have found the `await_suspend` bug (below) on day
  one instead of late.

## Inefficiency

- The rename pass: a script computed the renamed suite into the scratchpad, then two
  full-file Writes. A first attempt to rename in place with inline Python was refused by
  the shell-edit hook. That cost one round trip.
- Gate release failures, one each: async-io's README named absent operations in
  backticks (the identifier check), and simulation's config struct lacked `valid()`
  (the `config-valid` check). Both checks exist and were knowable before the gate.
- Builds and test runs were short (under 20 s per preset); nothing waited long apart
  from the gates' standalone builds (100 s for simulation).

## Rework

- `byte_stream_as_stream`'s read assumed B's `await_suspend` returns `bool`. The old
  simulated stream returns `bool`, so the suite passed; `scripted_stream` returns `void`
  and the build failed. Cause: the adapter was written against one implementation of B,
  not the concept. It now takes all three forms.
- Four mutants did not build (an unused local, `>= 0` on an unsigned). Cause: entries
  written from memory of the warnings rule, not from it; `tests.md` names both traps.
- Decision 0054's Governs line needed `libraries/io/simulation/`: `ci.sh deps` caught it.

## The work product

- The suite's split (`exchange_cases.hpp` for data cases, `exchange_contract.hpp` for
  lifecycle, panic cases and runners) keeps both headers under the size limit, but the
  fixture's requirements are stated only in the second; a reader of the first must look
  there. Acceptable.
- The cases that need an outstanding write do nothing over `byte_stream_as_stream<
  sim::stream>`, because the old simulated stream completes every write at once. They
  should run through the adapter over a `byte_stream` that holds writes. The cheapest
  B is `stream_as_byte_stream<sim::queued_stream>`: the round trip
  `byte_stream_as_stream<stream_as_byte_stream<queued_stream>>` holds writes, and the
  whole suite (back-pressure, cancel of an unstarted write, close with a write
  outstanding, the abandoned write) would run through both adapters at once. That is a
  fixture and one test case, an hour's work; it belongs in step 3 or 4, when the adapter
  starts carrying the `http` server, not in step 2 (the parser needs only the reader).
  The other route, a write-holding mode in `sim::stream`, changes a stream every twin
  uses and is not worth it.
- `queued_stream`'s `queued_end` is a struct with public members in a `.cpp`; fine for a
  model, but its flags (`eof`, `reset`, `closed`, `write_shut`, `output_reset`) combine
  in ways only the code states. A comment listing the legal combinations would help a
  step 3 reader; not worth doing before the verdict.
- `script_stream` moved after the mutation runs. Its behaviour is unchanged (a ring
  instead of a deque); the reader entries were not rerun against the moved double.

## Scripts and tools

- `rename.py` in the scratchpad (rename one-letter names outside comments, emit to the
  scratchpad, then Write): a deterministic `tools/lint/rename_short.py FILE OLD=NEW...`
  that prints the renamed file would have saved the two-step pass, and keeps the hook's
  rule (the agent still Writes the result).
- `check.py gate NAME --only release` (six seconds) exists and would have caught both
  release failures before the full gates; I used it only for the reruns. The gates'
  other steps took about 3 minutes each time before reaching release.

## Instructions

- The brief's "Footprint: `footprint.py diff --symbols --base <merge-base>` on
  hello_minimal" did not name the preset; I ran kvm-x86_64 only (+0, 0 names differ).
  The worker file asks for every preset the change compiles into; this change compiles
  into none, which a brief could say instead.
- `readme.md` says Verification is at most fifteen lines; async-io's was already over,
  and adding a line for a new test file made it longer. A ratchet entry or a moved
  section (13h D20) would settle whether a new line is allowed.

## Recommendations

- rule (`tests.md`): an adapter or a wrapper over a concept is tested first over a
  scripted implementation of that concept, before a suite runs through it over a real
  one. [rule]
- script: `tools/lint/rename_short.py` as above. [script]
- agent: run `check.py gate NAME --only release` once the README is written, before
  the first full gate. [agent]
- prompt: a brief that asks for a footprint diff names the presets, or says the change
  links into no image. [prompt]
- plan: step 3 or 4 of `plan/adhoc/io-prototype.md` adds the round-trip fixture
  (`byte_stream_as_stream<stream_as_byte_stream<queued_stream>>`) so the suite's
  outstanding-write cases run through the adapter. [code]
