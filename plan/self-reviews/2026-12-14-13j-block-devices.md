# Self-review: 13j E8 Block devices

- Date: 2026-12-14
- Task: convert the block-device family to decision 0096 (memory_device, virtio-blk, NVMe,
  SD over SDHCI, io_uring's block_file, the block contract), and choose between an adapter
  and converting the callers (fat, exfat, partition, storage-demo).
- Plan item: `plan/phase-13j-exceptions.md`, E8, sub-item "Block devices" (ticked, five
  gaps left unticked).
- Branch: `worktree-agent-a6ce4b2940c5384d1`; merged into main at `40a628e0`.
- The lead's merge notes: merged with no fixes. decisions, docs_check, source_lint,
  `ci.sh deps` and compliance pass on main.

## Process

The order was right in one way and wrong in two.

- **Right:** async-io's plumbing and the contract came first, then memory_device, then
  each driver, each one tested before the next. That kept every failure local. One bug
  was a local class with a static member in block_test. Another was guessing the ctest
  name `blk_test` when it is `virtio_blk_test`.
- **Wrong (lint):** I ran `source_lint.py` only after every device was converted. It
  found 20 findings: 17 short names and 3 headers grown past their `header-bodies`
  ratchet (nvme.hpp, blk.hpp, card.hpp). Fixing them meant:
  - a rename pass across the contract helpers, the fuzzers and two tests;
  - moving each device's error paragraph from its header into its README;
  - moving SD's member helpers into async-io as `io::block_failed`.

  That last move is a better design anyway, but it happened late. It also made one
  mutation entry stale: sd's old trim entry. Running the lint per file as each was
  written, as the agent file says, would have cost a few minutes instead of a pass.
- **Wrong (contract):** I wrote the contract's converted branch before any test of the
  contract itself. `guarded` and `failed_device_throws` were proven only once I wrote
  mutation specs and found nothing could kill them. Only then did I add
  `failing_block_fixture` in async_io_legacy_test. The Datagrams self-review's advice
  ("write the contract's case and each fixture's hook first and run it red") applies to
  the suite's own checks too. Each check needs a fixture that fails it.

What I read first was right: async-io's README and legacy.hpp, then one converted family
(streams). That was enough to copy the adapter's shape.

## Inefficiency

- **The first storage-demo run built all of kvm-x86_64 (156 s),** because the preset was
  unconfigured in this worktree. Configuring it in the background at the start, as I did
  for linux-clang, would have overlapped that with the NVMe work.
- **Gates were serial and slow.** The sd and sdhci standalone builds took 205 s and 241 s
  (they pull in sim and executor), and the seven gates ran about 13 minutes in sequence.
  I waited on that correctly in the background, but it is most of the wall time after the
  code was done.
- **The build-test took about 35 minutes for six presets** (linux-gcc alone was 983 s,
  under another worker's load). The qemu-aarch64 failure (`a64_write_text_qemu`, 177 s)
  was a load-dependent flake: it passed alone in 6 s. Telling it apart cost a rerun and a
  grep through the log.
- **The trim mutation survived twice.**
  - The first time, against `sd_test`: sd's simulated host appends a read's data only at
    completion, so a canceled read never holds partial blocks.
  - The second time, against sdhci's existing cancel case: its six `yield()` calls all
    run within one `run_ready(64)` batch, before any device step.

  A new case that waits on `drv.stats().data_blocks` killed it. Reading the two hosts'
  append paths before writing the CHECK would have saved one round.
- **I edited `async_io_legacy_test.cpp` while the gcc/clang build of the same tree was
  running,** which the agent file forbids. It did no harm, because that file had already
  compiled, but I had to rerun `async_io_test` to be sure.

## Rework

- **Three headers over the `header-bodies` ratchet.** I did not know the ratchet counts
  comment lines. My "Errors" paragraphs (11 lines each) pushed nvme.hpp from 897 to 911
  lines. Cause: no size check before writing comments. The agent file says to run
  `size_check.py` and `source_lint.py` first to see which limits are tight. I ran
  `size_check.py`, which reported no problem; it is a different limit.
- **Short names in new public test helpers** (`F& f, report& r`). I copied the existing
  cases' style, but those cases are ratchet-listed, so new code may not follow them.
  Cause: copying a pattern without checking whether it is grandfathered.
- **Two async-io mutation entries went stale** (the `slot_awaiter` and `failing.hpp`
  lines I changed). `--check-spec` caught them. Cause: I did not grep the specs for the
  lines I edited.
- **Compliance failed once** on decision 0096's Governs line: storage-demo now cites
  0096. Cause: a new citing directory needs the Governs line. This was found only by
  `ci.sh compliance`, after the merge.
- **sd_test gained an assertion that tested nothing** (the canceled lease's size, which
  sd's host makes 0 regardless). I removed it once the mutation showed it was
  meaningless.

## The work product

- **The adapter** (`legacy_block_device<D> : public D`) is the right shape for drivers,
  because they cannot move: inheriting the constructors keeps `init(...)` and the
  stats as they were. Its cost is that it shadows `read_blocks`, `write_blocks` and
  `flush` by name, so a member the adapter does not override still throws through it.
  For a block device that is only those three, and opening does not throw yet. When E9
  converts `init`, the adapter will silently inherit a throwing `init`, the hazard the
  plan's Order sub-item names. E9 should remove the aliases with their callers rather
  than extend the adapter.
- **The borrowed-lease restore** in `legacy_block_op` is the subtle part. It records
  `lease::raw` and its region before the operation, and rebuilds the lease when the
  status failed and the buffer came back empty. It is tested (borrowed restored, pooled
  empty) and mutation-killed. It exists only for partition's scratch lease; when E9
  converts partition it can go.
- **`raise_block_failure` and `block_failures`** are small and right. A second kind
  table beside `raise_failure` is justified: for a device, `timed_out` and
  `not_connected` mean the device failed, not the connection. `io::block_failed` (for
  task-based devices) belongs beside them in `block.hpp`, which is where it ended up.
- **`check_block_*` returning codes:** correct for where they are called. Its comment
  says why. This should become a rule (see Instructions).
- **The `header-bodies` outcome:** moving the error detail to the README is acceptable,
  not ideal. The README's `### Errors` is where `errors.md` wants it anyway. But each
  header now says only "throws: decision 0096, README's Errors" at `ops_common`, so a
  reader of the header must open the README to learn the kinds. nvme.hpp (911 lines,
  mostly template bodies) and blk.hpp (about 500) are past the 400-line guideline, and
  the remedy is splitting the bodies into `detail/`. That split is a pure move, worth
  doing as an upkeep item. Once it is done the two-line error summary can come back into
  the header. It was not worth doing inside this item: a move in the same commit as a
  behaviour change makes the diff unreadable. card.hpp (534 lines) is the same.
- **The test helpers are duplicated.** The record-the-kind-then-check pattern
  (`last_thrown` plus a catching helper) is copied into six test files with small
  differences (`settle` in sd and sdhci; `do_read` and `do_write` in nvme and virtio).
  `thrown.hpp` could offer a `settle(op, out, kind)` task template. That is worth doing
  before Packet devices copies the pattern a seventh time.
- **Gap left: no `fail_device` for uring's block_file.** A real fault injection there
  needs a device-mapper or a FUSE file, which is not worth it. The short-read and
  `RLIMIT_FSIZE` cases cover the thrown path.

## Scripts and tools

- **`tools/check.py list` per component, to find ctest names.** I guessed wrong once
  (`blk_test`) and later needed the names of the rpi sim tests. `check.py list web-app`
  printed nothing, because those tests are registered under a different directory, and I
  had to grep `CMakeLists.txt`. Proposal: `check.py list --test SUBSTR`, matching ctest
  names across every component, one line each.
- **Finding which ratchet a new header crosses before editing.** Proposal:
  `source_lint.py --headroom FILE...`, printing per file its non-blank lines, its
  ratchet entry and the margin left, in one line each. This would have flagged
  nvme.hpp's margin of 0 before I wrote 14 lines of comment.
- **Mutation specs that quote lines I edit.** I ran `--check-spec` once per spec, six
  times. Proposal: `mutate.py --check-spec --touched` (or `--since main`), checking only
  the specs whose quoted files the branch changed, in one call.
- **Reading a build-test failure.** I had to grep `build/ci-logs/build-test_<preset>.log`
  for the failing test and its time. `ci.sh build-test` could print each failing test's
  name, time and timeout on its FAIL line, and say whether the load was high.
- **`check.py lint --fix --format-only` with the branch's changed files** (computed with
  `git diff --name-only main` plus the untracked files) — I typed that pipeline three
  times. Proposal: `check.py lint --fix --format-only --changed`.

## Instructions

- **`errors.md`, "Throwing":** it says library code throws through `vtr::raise`, but
  does not cover a shared validation helper called from a `noexcept` `await_suspend`.
  The item's own wording ("`check_block_*` helpers (throwing forms)") was wrong for that
  reason, and I had to deviate. Answer to the lead: yes, `errors.md` should say: "A
  helper called inside a `noexcept` `await_suspend` or completion path returns the code;
  the awaiter's `await_resume` raises it (`raise_failures`)." The plan text that asks
  for throwing helpers should be checked against it.
- **The agent file:** "Before writing code in a component, run
  `tools/lint/source_lint.py` and `tools/size/size_check.py` on its headers to see which
  limits are tight." I ran `size_check.py` but read "limits" as size limits only.
  `source_lint.py` reports `header-bodies` growth only when a file has already grown, not
  the headroom. The rule is right; the tool does not show what it asks me to see.
- **The plan's Order sub-item:** "one `is_<family>_outcome` predicate in async-io". For
  block devices the values are exactly `is_outcome`'s. What was needed was a family
  *raise* function (`raise_block_failure`), not a predicate. The sub-item should say
  "a family predicate or raise function, whichever the family's codes need".
- **`tests.md`:** says a test of a throw path uses a volatile function pointer. That
  applies to `noexcept` and terminate paths. For a coroutine whose failure arrives
  through `await_resume`, a plain `try` around the `co_await` is correct. "A test of a
  throw path" reads broader than meant.

## For the Packet devices family

**Copy:**

- **A per-family raise function beside `block_failures`**, for example `packet_failures`
  with `raise_packet_failure`. A NIC's `timed_out` or `not_connected` (link down, a
  removed USB function) is the device failing: `io_failure` with the code, not
  `connection_failure`. A frame the device refuses (over MTU, a bad offload) is
  `invalid_argument`. A full transmit ring is `no_buffer_space`, a value.
- **Declare it through the slot_awaiter policy's `raise`** (`raiser()`), so completion
  callbacks stay `noexcept` and the throw happens only in `await_resume`.
- **The contract's `guarded` wrapper, as is.** It turned "a converted device throws where
  the case expected a value" from a panic in a detached task into a named case failure.
  Every converted fixture needed it during bring-up.
- **A `failing_<family>` double, plus a fixture over it in async-io's own tests,** that
  fails each suite check, so the suite's checks are mutation-killable. Packet's
  `segmentation_contract` refusal check needs one too.
- **`fail_device()` per model, and `buffers_free()` per fixture,** checked at the end of
  every refusal case.

**Avoid:**

- **An adapter at all, if possible.** `try_transmit` already returns
  `io::outcome<void>`, so the plan says no adapter. Receive's callers (netstack) are E9
  items. If an adapter proves needed, derive from the device as I did, but it must not
  inherit a throwing member silently.
- **Writing a header "Errors" paragraph in a driver near its `header-bodies` limit**
  (virtio's net.hpp, the e1000 headers). Put it in the README from the start and leave a
  one-line pointer at the policy.
- **Assuming a simulated host behaves like the real driver** (partial data, cancel
  timing). Prove each lease and partial-data claim with a mutation against the model
  that can reach it.

## Recommendations

- [rule] `errors.md`: "A helper called inside a `noexcept` `await_suspend` or completion
  path returns the code; the awaiter raises it."
- [rule] `tests.md`: limit the volatile-pointer advice to `noexcept` and terminate
  paths; a coroutine's `await_resume` throw is tested with a plain `try`.
- [script] `source_lint.py --headroom FILE...`: lines and margin against each ratchet,
  before editing.
- [script] `check.py list --test SUBSTR`; `check.py lint --fix --format-only --changed`;
  `mutate.py --check-spec --since main` across every spec the branch touched.
- [script] `ci.sh build-test`: print each failing test's time against its timeout, and
  the load, on the FAIL line.
- [code] Split `nvme.hpp`, `virtio/blk.hpp` and `sd/card.hpp` bodies into `detail/` (a
  pure move, as upkeep), then restore a short error summary in each header.
- [code] `vtr/io/testing/thrown.hpp`: a `settle(op, out, out_kind)` helper for the
  catch-and-record pattern now copied in six tests.
- [prompt] For the Packet devices brief: name the family raise function, `guarded`, the
  suite-checking fixture in async-io, and the README-first error docs.
- [prompt] Configure every preset the item's build-tests name at the start, in the
  background, so the first `check.py test -p` does not build the whole tree.
