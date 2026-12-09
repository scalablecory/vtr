# Changelog: uefi

Versions follow [decision 0003](../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (2026-12-08, phase 7)

- Experimental: split out of `platforms/x86_64-uefi` 0.3.0 (decision 0025), namespace `vtr::uefi`. The memory-map rules are functions returning errors (`validate`, `select_conventional`) instead of platform code that panicked, with a host test and a fuzz target; a range ending past 2^64 is now refused (the platform computed a wrapped end). New: `find_rsdp`, `boot_firmware`, `firmware_console` (ConOut as a `machine::console`).
- Phase 7 review fixes (2026-12-09): overlapping descriptors are refused (`map_error::overlaps`; both were given to the provider); `select_conventional` takes a ceiling; the map buffers before the first ExitBootServices are bounded (`exit_boot_allocations`).
