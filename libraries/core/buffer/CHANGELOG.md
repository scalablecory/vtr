# Changelog: buffer

Versions follow [decision
0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and
unlicensed (decision 0001).

## Unreleased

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
- Known hazards, now in the README:
  "A small slice keeps its whole block." and "A full chain destroys what it refuses."
  "A chain limits pieces, not bytes."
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
