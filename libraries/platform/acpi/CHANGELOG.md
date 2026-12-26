# Changelog: acpi

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased

- The examples `acpi_machine` and `acpi_processors` name a file that they cannot read, or a
  word that is no address, and say why they stop.
- The questions of a starting kernel have calls (decision 0250): a loop over the tables,
  `memory_nodes()` and `processor_nodes()` from the SRAT, `interrupt_input(irq)` with the
  MADT's overrides, `list_processors`, which says whether its list is complete, and
  `search` for the root pointer. `entries` goes through the records of a table.
  `basic_tables` takes a lambda that captures; `tables` is the one with a function, and
  its calls are as before. `load` is in `entries.hpp`, which `acpi.hpp` includes.
- `tables::init` returns a `std::expected<void, error>` in place of a `bool`: `error`
  tells no root pointer, a damaged one and a missing or damaged list of tables apart, and
  `describe(error)` says it in words. A caller that returned the `bool` adds
  `.has_value()`; an `if` stays as it is.
- `USAGE.md`, the usage guide, with three examples; they replace the one on made-up tables
  and read those of a QEMU q35. The README has the common sections and names the hazard
  "`identity` reads any address that a table holds".
- Fixed: `tables::processor_ids` with a span of one wrote a second id past its end.
- `tables::mcfg(segment)`: a PCI segment's ECAM window from the MCFG (base, first and last
  bus), the first entry naming it; a malformed one (no base, a base off a 1 MiB boundary,
  buses out of order, a window past 2^64) gives none.
- `madt::for_each_processor` enumerates the enabled processors (local APIC and x2APIC
  entries) with their APIC ids, for multicore start (decision 0037).

## 0.4.0 (2026-12-09, milestone M2)

- Preview: meets the [M2 definition](../../../plan/milestones.md#m2-definition); the M1c definition still holds. Moved to `libraries/platform/` (decision 0024).
- Known hazards (README): spans point into firmware memory.

## 0.3.0 (2026-12-08, milestone M1c)

- Preview: meets the [M1c definition](../../../plan/milestones.md#m1c-definition) (M1, hardened). No interface changes; phase 6c added tests and documented limits and hazards.

## 0.2.0 (2026-12-07, milestone M1b)

- Preview: meets the M1b release criteria ([milestones](../../../plan/milestones.md#m1b-definition)): standalone build, tests on GCC, Clang and ASan, example, benchmark, README, footprint gate, fuzz target.
- Map the RSDP over its full length before summing it.
- Fuzz target over the tables, one-hour campaign.

## 0.1.0 (2026-12-06, milestone M1)

- First version, on the M1 path.
