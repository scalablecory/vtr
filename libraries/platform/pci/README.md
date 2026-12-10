# pci

Status: preview (0.4.0).

PCI configuration space over a platform-supplied `config_access` (port I/O, ECAM or a
simulation): bridge-aware enumeration, BAR decoding and sizing, capability walking and
MSI-X setup (`vtr/pci/pci.hpp`). Header-only, portable, no allocation. Message addresses
and vectors for MSI-X come from the platform.

Entry points: `pci::enumerate(access, f)` calls `f(device<C>&)` for every function
reachable from bus 0; `device::read_bar`, `find_capability`, `read_msix`, `enable_msix`,
`set_command`. A BAR's base is a `bus_addr`; `host_bridge` (up to four windows,
`identity()` for a PC) gives the physical address the CPU maps it at, or nothing outside
its windows (decision 0039). Example: `examples/pci_example.cpp`.

Untrusted input: configuration space (what a device or device model answers), fuzzed by `pci_config_fuzz`
Footprint gate: `pci_footprint`

## Ownership, cancellation, allocation

A `device<C>` is a value (an accessor pointer and an address); it owns nothing. BAR
sizing writes all-ones with decoding disabled and restores the BAR and command register
before returning. Enumeration recurses into bridges only towards higher bus numbers, at
most 8 deep, and scans each bus once (a 256-bit set on the stack); the capability walk
stops after 48 entries. Nothing allocates, blocks or is cancellable.

## Limits and frames
Enumeration recurses at most 8 bridges deep and scans each of the 256 buses once; a
capability walk stops after 48 entries (a looping list cannot hang it). No coroutines,
no frames, no allocation.

## Known hazards
- **BAR sizing briefly disables decoding.** Sizing writes all-ones to a BAR with memory
  and I/O decoding off, then restores both. It is meant for boot, before the device is
  in use; sizing a device a driver is using would cut its accesses for that moment.

## Not supported

- Assigning resources: BARs and bridge windows are read as firmware left them, never
  programmed.
- Legacy INTx routing and MSI (only MSI-X is configured).
- PCIe extended configuration space (offsets 256 and up) and extended capabilities.
- Hot plug.

## Verification

- `tests/pci_test.cpp`: a simulated configuration space with a bridge, BAR sizing of
  32- and 64-bit BARs, MSI-X, and two bridges naming the same bus (scanned twice,
  exponentially in depth, until 2026-12-07).
- `pci_config_fuzz`: register values and sizing answers from the fuzzer; corpus in
  `fuzz/corpus/`, replayed by `pci_config_fuzz_replay`.
- Under QEMU in the image (virtio-net found and configured through this library).

## Benchmarks

Boot-time code. Each configuration access is a port I/O on hardware (hundreds of
nanoseconds under KVM), which dominates; this measures the scan itself. 2026-12-07, Core
i7-4810MQ, clang 20 optimized, fastest of 5 (`tools/bench/collect.py pci_bench`):

| Benchmark | ns/op |
|---|---|
| enumerate bus 0 (4 functions) | 77 |
