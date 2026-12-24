# acpi

Status: preview (0.4.0).

Names: target `vtr::acpi`, include `<vtr/acpi/...>`, namespace `vtr::acpi`.

A reader of the ACPI tables that a machine's firmware leaves in memory, for a kernel that
starts on it: which processors, which interrupt controllers, where PCI's configuration
space is. Header-only, portable, without allocation. It has no AML interpreter.
[USAGE.md](USAGE.md) shows it in use.

- The root pointer (RSDP) and the list of tables (XSDT or RSDT), checked.
- Any table by its signature, its length bounded and its checksum checked.
- The MADT's processors, local and I/O APIC, and the ids of the processors to start.
- The MCFG's window of PCI configuration space.
- Physical memory through a function of the caller's.

API: `vtr/acpi/acpi.hpp`.

- `tables::init(rsdp, translate)`: a `std::expected<void, error>`. It tells no root
  pointer, a damaged one and a missing or damaged list of tables apart, and
  `describe(error)` says it in words. `translate` (`translate_fn`) maps a physical address
  and a length to readable memory, or answers `nullptr`; `identity` is the default.
- `tables`: `find("SIG", index)` (a table's bytes, empty when it is absent or damaged),
  `madt()`, `for_each_processor(f)`, `processor_ids(out, first)`, `mcfg(segment)`,
  `revision()`.
- `load<T>(p)` reads a value at any alignment; `checksum_ok`, `table_header`.

Examples: `examples/acpi_machine.cpp` (what a PC is made of),
`examples/acpi_processors.cpp` (which processors to start, the memory near them, and a
damaged table), `examples/acpi_image.cpp` (in an image; `guides_qemu` boots it with UEFI's
pointer). The first two read `examples/q35-rsdp.bin` and `examples/q35-tables.bin`, the
memory of a QEMU 11.1.4 `q35` (SeaBIOS, six of eight processors, two NUMA nodes) at
0xf5290 and 0xffe23b4.

Untrusted input: firmware tables (pointers, lengths), fuzzed by `acpi_tables_fuzz`.
Footprint gate: `acpi_footprint`.

## Ownership, cancellation, allocation

`tables` holds the translation function and the root table's address; the bytes stay in
firmware memory and spans returned by `find` point into it (valid for as long as the
translation's mapping). Every table is re-validated (length bounds, checksum) on each
lookup. Nothing allocates, blocks or is cancellable; it runs once at boot.

## Limits and frames

A table is read within its own length field, at most 16 MiB. No coroutines, no frames, no
allocation.

## Known hazards

- **Spans point into firmware memory.** They are valid while the translation's mapping
  is; a platform that remaps or reclaims ACPI memory after boot must copy what it keeps,
  and ask `tables` nothing afterwards: each call reads that memory again.
- **`identity` reads any address that a table holds.** A pointer is followed before a
  checksum can prove it wrong, so an image that does not have all of memory mapped gives a
  translation that answers `nullptr` for the rest.

## Not supported

- AML: no power management, no device enumeration through the ACPI namespace. `find` gives
  an SSDT's bytes, and not the DSDT, which the list of tables does not name (its address
  is in the FADT).
- Tables other than the MADT and MCFG are returned as bytes, not decoded (FADT, HPET,
  SRAT).
- MADT entries beyond local APIC, x2APIC and the first I/O APIC (further I/O APICs,
  overrides, NMI sources, an Arm machine's GIC).
- Searching for the RSDP, and listing the tables that a machine has.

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
