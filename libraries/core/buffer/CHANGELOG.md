# Changelog: buffer

Versions follow [decision
0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and
unlicensed (decision 0001).

## Unreleased

- `line_reader` (`vtr/buffer/line_reader.hpp`): lines of text out of packets, the same
  however they were cut, with a limit in bytes on the longest. It holds one lease and never
  a packet. With a fuzz target (decision 0256 item 32).
- `lease::prepend` copies a text or bytes in front, as `append` does behind, and
  `lease::lend(memory, owner)` calls `owner.give_back()` when the lease ends.
- A lease or slice that is `reset()` or assigned to has let go of its storage before the
  release function runs, which may therefore fill it again. Before, what it filled in was
  lost. `append` and `prepend` of a single `char` or `bool` do not compile: they were taken
  for a number of bytes. `chain::segment(i)` past the last panics.
- Changed: `share()` puts its count behind the bytes when there is no room in front, so
  nothing has to be planned, and without room it returns an empty slice and leaves the lease
  with the caller, where it panicked. A slice is false when it holds nothing.
  `share(lease)` without a counter is for one core.
- Changed: `chain::push_back` takes a reference: a piece that a full chain refuses stays
  with the caller, where it was destroyed.
- Breaking: `io_vector` is gone. Nothing used it; `io::gather` has the job.
- `lease::append` takes a text or bytes and copies them: `letter.append("Dear Anna,")`. A
  text that does not fit panics, as `append(n)` does. Of a literal it takes all but the 0
  that ends it; an array of `char` that can be written to does not compile, because
  nothing says how much of it is text (decision 0251).
- Fix: a `chain` that was moved from is empty. It kept its size without its pieces, and
  `consume` on it read past the array.
- Changed behaviour: a piece of no bytes takes no place in a `chain`: `push_back` lets it
  go and says true, also when the chain is full. Eight empty packets filled a chain of
  eight for good, and a loop over `segment(0)` never ended.
- `atomic_count` gives a reference up with one acquire-release operation, in place of a
  release and a fence for the last: ThreadSanitizer does not model the fence, and reported
  a race in correct programs. The same instructions on x86-64; one fence fewer on AArch64.
- A usage guide (`USAGE.md`) and five examples whose output is tested; the old
  `buffer_example` only exercised what `buffer_test` covers.
- Breaking: `static_storage` is neither copied nor moved, since a lease of it would go on
  pointing into the original. No program in the tree did either.
- Fix: a count of 4 GiB or more given to `append`, `prepend`, `commit`, `clear`, the trims or
  a slice's `sub` panics; it was cut to its low 32 bits, and the caller got less room than it
  asked for. The parameters are `std::size_t`.
- Changed: `share()` of an empty lease gives an empty slice, where it panicked.
- Known hazard (README): "A lease points into its storage"
- Known hazard (README): "Shared storage goes home on any of its threads"
- Known hazard (README): "A line feed alone ends a line"
- Known hazards, now in the README:
  "A small slice keeps its whole block." and "A chain limits pieces, not bytes."
- Passes its tests on Windows (decision 0210); the library is unchanged.
- Breaking: `device_address` and the `dma_mapper` concept are gone; a device's view of
  a lease is `machine::dma_domain` (decision 0039).
- `share()`'s comment states the bound it asserts (headroom of `sizeof(shared_control)`)
  and what `share_headroom`'s rounding is for (the payload's alignment); a test covers
  both sides of the bound (phase 13h A5).

## 0.4.0 (2026-12-09, milestone M2)

- Preview: meets the [M2 definition](../../../plan/milestones.md#m2-definition); the M1c
  definition still holds. Moved to `libraries/core/` (decision 0024).
- Known hazards (README): borrowed spans outlive nothing.

## 0.3.0 (2026-12-08, milestone M1c)

- Preview: meets the [M1c definition](../../../plan/milestones.md#m1c-definition) (M1,
  hardened). No interface changes; phase 6c added tests and documented limits and hazards.

## 0.2.0 (2026-12-07, milestone M1b)

- Preview: meets the M1b release criteria
  ([milestones](../../../plan/milestones.md#m1b-definition)): standalone build, tests on
  GCC, Clang and ASan, example, benchmark, README, footprint gate.

## 0.1.0 (2026-12-06, milestone M1)

- First version, on the M1 path.
