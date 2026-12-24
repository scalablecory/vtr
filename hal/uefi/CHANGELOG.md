# Changelog: uefi

Versions follow [decision 0003](../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased

- The three `describe`s have one form: `describe(rtc_absent)` returns a `const char*` too,
  and `describe(map_error)` says which of the six faults a memory map has, where it said
  "malformed UEFI memory descriptor" for all.
- A usage guide (`USAGE.md`) and its program, `examples/uefi_first.cpp`, booted without a
  platform by `guides_uefi_qemu`; `memory_map_example` is gone. The README has the common
  shape. It no longer says that unusable memory counts as RAM. Two hazards are new in it:
  `select_conventional` believes the map, and `read_rtc` ignores the time zone.
- `rtc.hpp`: GetTime's EFI_TIME as UTC seconds since 1970 (`unix_seconds`, `read_rtc`),
  or why there is none (`rtc_absent`), fuzzed by `uefi_rtc_fuzz`. The component now
  depends on `timebase` for the civil calendar.
- `gop.hpp`: the Graphics Output Protocol's framebuffer, found before ExitBootServices,
  described for `text_grid` (decision 0108 item 28). The component now depends on
  `text-grid` for the description's types. Boot services: AllocatePages,
  HandleProtocol, LocateHandleBuffer.
- Every EFI_MEMORY_TYPE is named. RAM (`ram_type`) is loader, boot-services,
  conventional and ACPI memory only: unusable (8), persistent (14) and unaccepted (15)
  memory no longer raise `ram_end`. `firmware_type` names the ranges the image maps
  wherever they are.
- `gop.hpp`: a framebuffer's size is the span its lines draw, not the firmware's
  FrameBufferSize (a whole BAR was mapped and reserved); a GOP with a null Mode is
  `no_mode`, as the enum says (it was `no_gop`).

## 0.1.0 (2026-12-08, phase 7)

- Experimental: split out of `platforms/x86_64-uefi` 0.3.0 (decision 0025), namespace `vtr::uefi`. The memory-map rules are functions returning errors (`validate`, `select_conventional`) instead of platform code that panicked, with a host test and a fuzz target; a range ending past 2^64 is now refused (the platform computed a wrapped end). New: `find_rsdp`, `boot_firmware`, `firmware_console` (ConOut as a `machine::console`).
- Phase 7 review fixes (2026-12-09): overlapping descriptors are refused (`map_error::overlaps`; both were given to the provider); `select_conventional` takes a ceiling; the map buffers before the first ExitBootServices are bounded (`exit_boot_allocations`).
