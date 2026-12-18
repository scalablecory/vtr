# Self-review: 11b prototype step 1, the stream contract

- Date: 2026-12-18
- Task: phase 11b, "The prototype", first item: the `stream` concept, `io::reader`,
  `io::send_ring`, adapters to and from `byte_stream`, the simulator's stream, and the
  rewritten contract suite.
- Branch: `worktree-agent-add465946e0364790`, final commit 358f8af3.
- Merge: f5240169. The lead reported no fixes.

## Process

- I wrote all the code before running the linter. The `short-name` and `header-bodies`
  failures then needed renames across seven files, plus a split of the contract suite
  into a detail header, after the first green test. Running `source_lint.py` on each new
  header at its first build would have caught them while each file was small.
- The release step's checks (the test file named `<component>_<topic>.cpp`, a config
  struct's `valid()`) surfaced only at the full gate. Running `gate NAME --only
  release,lint` right after the first commit, as the agent file says, would have caught
  both before the mutation entries and the README were written.
- The context ran out mid-session, during the renames. The summary carried the state
  well. A scratch plan file would have made resuming cheaper still.

## Inefficiency

- The first async-io mutation run took about 30 minutes for 37 entries: async-io is
  header-only, so each mutant rebuilds `async_io_test`. Two entries had to be rerun: one
  mutant did not build (an unused variable under `-Werror`) and one survived.
- I wrote the benchmark loops twice. The first byte-stream loop did a memset into a pool
  buffer on every iteration, while the stream loop lent a span, so the comparison was
  unfair. The fix was a borrowed lease.

## Rework

- **A misleading measurement from `insn.py`.** `--filter` matches by substring. The
  benchmark name "exchange_stream" is contained in "exchange_stream through ...", so the
  first native count (3019) was the sum of two benchmarks. The tool's docstring warns
  about this; I had not read it. A by-function listing showing adapter symbols in the
  native run exposed it.
- **A mutant hidden by another panic.** The "abandoned while pending" test used a
  write. A pending write is still linked into the stream's list, and the list hook
  panics on its own when destroyed. So the mutant `if (waiter_)` survived: the test
  passed for the wrong reason. The test now drops a read, which is not linked. Cause: I
  did not trace every panic the test's input could reach (`tests.md`, "Choosing the
  oracle").
- **Two contract bugs found by the suite**, both fixed before the first commit:
  - adapter 1 wrote 0 bytes, because `lease::borrow` leaves the active region empty;
  - the simulator served the reader before ending a shutdown write, so a reader that
    closed the stream destroyed a pending operation.

## The work product

- `stream_ops.hpp`'s awaiters made the simulator's stream small: only an issue and a
  cancel policy. The test double in `tests/queue_stream.hpp` is the same. A native TCP
  stream should be able to reuse them.
- `tests/queue_stream.hpp` belongs in `vtr/io/testing/` once a second component needs a
  test-driven `stream`; step 3's `uring::tcp_stream` tests likely will.
- The reader's one-buffer window and the adapter's `no_buffer_space` are real gaps
  against the owner's directions. Both are recorded as unticked sub-items. Each needs a
  design decision (an arena in the reader, an awaitable acquire) before code.
- The benchmark measures a write and its read together. A write-only figure would need
  a stream with an unbounded sink.

## Scripts and tools

- `insn.py --filter` should refuse, or warn on, a filter that selects more than one
  benchmark, since it sums them silently. Alternatively it could take `--exact NAME`.
  This would have saved one wrong number, and the rerun after it.
- I ran `mutate.py --only new` and then `--only N,M` by index after each fix. A
  `--only failed` mode (rerun the last run's survivors and invalid entries) would save
  looking up the indices.

## Instructions

- The agent file says: "After each library's first commit, and before the first gate:
  ... `gate NAME --only release,lint`". I ran it for async-io but not for simulation,
  whose library code I also changed. The line could say "each component whose files you
  added", since the release step checks new test-file names and config structs.
- `.claude/rules/tests.md` "Proving a test" covers checking that an earlier check does
  not reject a test's input. It does not cover a second panic source on the same path
  (an intrusive hook asserting on destruction). A panic test needs a line about that.

## Recommendations

- script: `insn.py` refuses a `--filter` that matches several benchmarks, or adds
  `--exact`.
- script: `mutate.py --only failed`.
- rule (`tests.md`): a panic test lists every panic its path can reach, so that the one
  it claims is the one that fires.
- agent: run the release step of every component that gained a file, before writing
  mutation entries.
- code: move `queue_stream.hpp` to `vtr/io/testing/` when step 3 needs it.
