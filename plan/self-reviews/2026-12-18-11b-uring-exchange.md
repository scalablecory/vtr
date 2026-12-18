# Self-review: the io_uring stream on the contract, and the server on it

- Date: 2026-12-18. Task: phase 11b, "The prototype", third item (steps 1 and 2 of three).
- Branch: `worktree-agent-a16140b7e21093b07`, final commit 80c772c8; merge a139f900.
- Merge notes: clean; the lead regenerated `PLAN.md` (4400411f), which auto mode refused
  me (`tools/plan.py write`).

## Process

- The contract's rule that no coroutine resumes inside issue or cancel decided most of
  `exchange.cpp`'s shape (the NOP kick, `end_from_event`, `in_event`). I found it through
  failing contract cases, one at a time. Reading `stream_ops.hpp`'s awaiters and listing
  every path that ends an operation without its own completion would have produced that
  design before the first build.
- The step 3 native server was out of reach in one session; deciding that at the start,
  not after step 2, would have let the plan sub-items and write-up be drafted alongside
  the code rather than at the end.
- Measuring early (as soon as `http_uring_bench` built) was right: the 1000-request
  `Connection: close` surprise surfaced there, not in a gate.

## Inefficiency

- A mutant that hung (`read_canceled` path, entry 34's first form) blocked a mutation run
  until its timeout, because the ring destructor pumps until every slot is free. A
  fixture's destructor that waits forever turns a surviving mutant into a hang.
- Two entries were rewritten after their first run (one did not build: an unused
  function; one survived because the kernel refuses the same input). Listing which
  observable each mutant changes before writing it, as the agent file says, would have
  caught both.
- A `replace_all` of `st->r` also hit `st->reader` and `st->retry`: a rename by
  substring on a one-letter name.

## Rework

- Write ordering: a write issued while `pump_writes` resumed a coroutine jumped ahead of
  older queued writes (the bulk contract case caught it). Cause: I assumed issue runs
  only from outside the stream's own events.
- Precanceled operations: loopback sends win their race with cancel, so a precanceled
  token must be checked at issue. Cause: assuming cancel always reaches the kernel first.
- CHANGELOG hazard titles wrapped over two lines failed `check_release` (it matches a
  title on one line), and then `ci.sh deps` asked for the 0053 and 0054 Governs lines.
  Both are written rules I had not applied before the first gate.
- The full gates stopped at deps on the stale `PLAN.md`; I reran them with `--only` minus
  deps.

## The work product

- `exchange.cpp` holds the whole state machine in one file (about 400 lines); the write
  side (`step_front`, `pump_writes`, `end_canceled_behind`) could be its own unit once
  several sends in flight or linked SQEs land. Not worth doing before step 3.
- `buffer_ring` takes all its buffers from the pool up front; this goes against the
  owner's direction that pools take pages on demand. A ring that grows by registering
  another group should be settled in the decision record before the native server builds
  on it.
- `exchange_listener` lives in `http/examples/`; a real `uring` exchange listener
  (multishot accept) belongs in `uring` once the native server needs it.
- The benchmark counts the client too; a separate client process would give the server's
  cost alone.

## Scripts and tools

- `tools/check.py gate NAME --skip deps` (or a gate that reports deps' failure without
  stopping) would have saved the rerun when the only deps problem is a generated file
  another process owns.
- A `mutate.py` per-entry timeout that defaults to a few times the oracle's baseline
  would turn a hanging mutant into a quick `[killed: timeout]` instead of a long wait.
- An `http_uring_bench`-style "ring counts per request" report could be a helper in
  `uring` (`ring_stats` delta per N operations), reused by later backends' benchmarks.

## Instructions

- The brief says "Run `tools/plan.py write` last", and `.claude/rules/plan.md` says the
  same, but auto mode in this session refused it as touching `PLAN.md`, which the agent
  file also tells workers not to edit. The two instructions conflict for a worker; the
  rule should say who regenerates `PLAN.md` on a worker branch.

## Recommendations

- rule (`plan.md`, `vtr-worker.md`): say the lead runs `plan.py write` at merge when a
  worker cannot; a worker's deps failure on that section alone is expected.
- script (`check.py gate`): a way to run past a deps failure limited to `PLAN.md`.
- script (`mutate.py`): a per-entry timeout derived from the oracle's baseline.
- skill (`new-library` or the stream-contract notes): before writing a contract-native
  stream, list every path that ends an operation without its own completion.
- code (`uring`): decide the buffer ring's growth (another group) before step 3.
