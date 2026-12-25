# Changelog: telemetry

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased

- Changed (decision 0256): a counter and a peak take an unsigned number, or a constant that
  is not negative; a gauge takes any whole number. A signed variable as a count, or a
  fraction, does not compile. No caller in the tree had one. `metric` has constructors now
  and is no aggregate.
- Changed: text format version 3. A gauge below zero has its sign, where it was printed as
  a number near 2^64. A name is cut one byte earlier, at 99 with its group, for the sign.
- Changed: `accumulate` is `[[nodiscard]]`, and adds gauges across zero.
- New: `text(page)` appends the lines to a `std::string`; `emit(group, counter(...),
  gauge(...))` names the numbers on the spot; `report` takes an object with a
  `report(emit)` as well as a callable; `histogram` (`vtr/telemetry/histogram.hpp`).
- Known hazard, in place of "A metric takes any number and keeps a `std::uint64_t`.":
  "A gauge below zero keeps its distance from zero in `value`."
- Known hazard: "A metric copies its value when it is built, and not its name."
- A usage guide (`USAGE.md`) and six examples whose output is tested.
- Known hazards, now in the README; the code is as it was:
  "A metric takes any number and keeps a `std::uint64_t`."
  "A metric copies its value when it is built."
  "Reading what another thread counts is a data race"
- Text format version 2: a `peak` kind (`peak(name, value)`, a line ending in ` peak`) for
  high-water marks; `accumulate` takes the larger of two peaks instead of their sum (the
  sum of per-core peaks was never observed). Phase 7 review finding.

## 0.4.0 (2026-12-09, milestone M2)

- Preview: meets the [M2 definition](../../../plan/milestones.md#m2-definition); the M1c definition still holds.
- Known hazards (README): none listed.

- `metric` with a `kind` (counter or gauge); `counter` is now an alias of `metric`, so `{name, value}` still makes a counter. `gauge(name, value)`.
- Text format version 1, documented as stable: a gauge line ends in ` gauge`; names outside `[a-z0-9_.]` are written with `_`; a cut line keeps its value and kind. `format_line`, `max_line`, `format_version`.
- Compile-time composition (`report`, `text_emitter`) and per-core summation (`accumulate`, saturating).

## 0.3.0 (2026-12-08, milestone M1c)

- Preview: meets the [M1c definition](../../../plan/milestones.md#m1c-definition) (M1, hardened). No interface changes; phase 6c added tests and documented limits and hazards.

## 0.2.0 (2026-12-07, milestone M1b)

- Preview: meets the M1b release criteria ([milestones](../../../plan/milestones.md#m1b-definition)): standalone build, tests on GCC, Clang and ASan, example, benchmark, README, footprint gate.

## 0.1.0 (2026-12-06, milestone M1)

- First version, on the M1 path.
