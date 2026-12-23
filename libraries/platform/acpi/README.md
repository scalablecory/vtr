# acpi

Status: preview (0.4.0).

Read-only ACPI table discovery (`vtr/acpi/acpi.hpp`): RSDP and XSDT/RSDT validation, table
lookup with checksums and bounds checks, and MADT processor/interrupt-controller summary.
No AML. Header-only, portable, no allocation; physical memory is reached through a
caller-supplied translation (`translate_fn`; the x86-64 platform identity-maps).

Entry points: `acpi::tables::init(rsdp_phys, translate)`, `find("SIG", index)` (a table's
bytes, empty if absent or corrupt), `madt()`. Example: `examples/acpi_example.cpp`.

Untrusted input: firmware tables (every pointer and length in them), fuzzed by `acpi_tables_fuzz`
Footprint gate: `acpi_footprint`

## Ownership, cancellation, allocation

`tables` holds the translation function and the root table's address; the bytes stay in
firmware memory and spans returned by `find` point into it (valid for as long as the
translation's mapping). Every table is re-validated (length bounds, checksum) on each
lookup. Nothing allocates, blocks or is cancellable; it runs once at boot.

## Limits and frames
A table is read within its own length field, re-validated on every lookup. No
coroutines, no frames, no allocation.

## Known hazards
- **Spans point into firmware memory.** They are valid while the translation's mapping
  is; a platform that remaps or reclaims ACPI memory after boot must copy what it keeps.

## Not supported

- AML (the DSDT and SSDTs are found but not interpreted): no power management, no device
  enumeration through ACPI namespace.
- Tables other than the MADT and MCFG are returned as bytes, not decoded (FADT, HPET,
  SRAT).
- MADT entries beyond local APIC, x2APIC and I/O APIC (overrides, NMI sources).

## Verification

- `tests/acpi_test.cpp`: synthetic RSDP/XSDT/MADT, enabled processors and their APIC ids
  (disabled and malformed entries skipped or ending the walk, a list with room for fewer
  than there are), corrupted checksums, an RSDP whose claimed length runs past mapped
  memory (not read past the mapping). Mutation: `tests/mutations.json`, killed.
- `acpi_tables_fuzz`: a memory image whose pointers and lengths the fuzzer controls;
  corpus in `fuzz/corpus/`, replayed by `acpi_tables_fuzz_replay`.
- Boots in the image under QEMU (the x86-64 platform reads the MADT).

## Benchmarks

Boot-time code; the benchmark guards against a walk gone quadratic. 2026-12-07, Core
i7-4810MQ, clang 20 optimized, fastest of 5 (`tools/bench/collect.py acpi_bench`):

| Benchmark | ns/op |
|---|---|
| init and read MADT (8 tables, 16 CPUs) | 150 |
