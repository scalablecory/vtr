# uefi

Status: experimental (0.1.0). Decisions 0018 (platform), 0025 (HAL).

The firmware side of booting under UEFI (2.10), header only and architecture-neutral, so
an aarch64 platform can reuse it. Split out of `platforms/x86_64-uefi` (decision 0025).
The retry rules and the memory map's validation are pure functions, tested and fuzzed on
the host.

- the UEFI tables and calls vtr uses, and the ACPI RSDP lookup;
- leaving the boot services, with UEFI's retry rules;
- memory map validation and selection of conventional regions;
- the firmware console until ExitBootServices;
- the Graphics Output Protocol's framebuffer (decision 0108 item 28): found before
  ExitBootServices in the mode the firmware chose, described for `text_grid`, or why
  there is none (no GOP, PixelBltOnly, masks or geometry no grid can draw in), which is
  an outcome, not an error;
- the real-time clock: GetTime's EFI_TIME as UTC seconds since 1970, or why there is
  none (no clock, a failure, a time that is not a date), an outcome too.

Example: `examples/memory_map_example.cpp` reads an OVMF-shaped map the way the platform
does at boot.

Untrusted input: the firmware's memory map (`memory_map_fuzz`), the GOP mode the firmware describes (`uefi_gop_fuzz`), the time GetTime writes (`uefi_rtc_fuzz`)
Footprint gate: `m1_footprint_uefi`

## Files

- `include/vtr/uefi/uefi.hpp`: the tables and calls used (boot services: memory map, pool,
  AllocatePages, HandleProtocol, LocateHandleBuffer, ExitBootServices, Stall; runtime services: ResetSystem (GetTime is `rtc.hpp`'s); the system and configuration
  tables), with `find_rsdp` for the ACPI 2.0 RSDP.
- `include/vtr/uefi/exit_boot.hpp`: `exit_boot_services(fw)`, the retry rules, over a
  `Firmware` the host test scripts; `boot_firmware` is the real one. The map buffer comes
  from the pool with 32 descriptors of room and is replaced only before the first failed
  ExitBootServices: after that UEFI allows only GetMemoryMap and ExitBootServices (7.4),
  so a map that outgrows the room is an error. At most 8 attempts.
- `include/vtr/uefi/memory_map.hpp`: `validate` (well-formed descriptors, the end of RAM,
  conventional totals) and `select_conventional<N>` (the largest N conventional regions
  above a floor, largest first, with a count of those left out).
- `include/vtr/uefi/console.hpp`: `firmware_console`, ConOut as a `machine::console`,
  until ExitBootServices.
- `include/vtr/uefi/gop.hpp`: the GOP structures; `read_mode` (one mode into a
  `framebuffer`, or a `display_absent` reason), `choose_framebuffer` (the console's GOP
  first, else the first usable one), `locate_framebuffer` (LocateHandleBuffer and
  HandleProtocol on at most `max_gop_handles` handles; a GOP with a null Mode is
  `no_mode`), `reserve_framebuffer` (the span the lines draw, not FrameBufferSize, as
  reserved memory, so the map gives none of it out), `view_of` (a mapped framebuffer
  as a `text_grid::framebuffer_view`). The platforms' `display()` is built on it.
- `include/vtr/uefi/rtc.hpp`: EFI_TIME (`time`), `rtc_absent` and its `describe`,
  `unix_seconds` (the fields checked, the zone ignored as Linux's rtc-efi ignores it) and
  `read_rtc` (GetTime through a runtime services table). x86_64-uefi's `rtc_seconds()` is
  built on it.

## Ownership, allocation

`exit_boot_services` allocates the map buffer from the firmware pool (EfiLoaderData, which
the image keeps); the result points into it. Everything else reads caller memory and
allocates nothing. `memory_map::each` copies each descriptor out, so the buffer needs no
alignment.

## Limits

`exit_boot_attempts` (8), `exit_boot_allocations` (8: map buffers before a map that keeps
outgrowing them is a failure) and `exit_boot_slack_descriptors` (32). A descriptor may
cover at most 2^40 pages; one ending at or past 2^64 is malformed, and two that share a
page are refused (`overlaps`: the same memory would be given out twice; every pair is
compared, once, at boot). `select_conventional` keeps N regions (the platform uses 32)
between a floor and a ceiling (the platform's mappable RAM).

## Known hazards

- `firmware_console` must not be used after ExitBootServices (the protocol is gone);
  nothing checks that.
- Unusable (type 8) and persistent memory count as RAM for `ram_end`, and runtime-services
  or reserved ranges above both RAM and 4 GiB are not mapped by the x86-64 platform
  (phase 7 review; phase 8's carried list: OVMF puts them below 4 GiB).

## Not supported

Other boot services (events, file access; of the protocols, GOP only), runtime services
beyond ResetSystem and GetTime (variables, SetTime, the wakeup alarm, GetTime's
capabilities), a time zone or daylight saving (a firmware keeping local time reads off by
its zone), Secure Boot, memory attributes tables. GOP: no
mode setting (the firmware's choice is kept), no Blt (PixelBltOnly is no display),
masks wider than 8 bits a channel, more than one display.

## Verification

- `exit_boot_test`: the retry calls no pool service after a failure, a map that outgrows
  its room then fails loudly, the attempts are bounded, and so are the buffers before the
  first exit (a map outgrowing every one looped forever: phase 7 review).
- `memory_map_test`: the end of RAM ignores MMIO, reserved and runtime-services ranges;
  each malformation is refused (descriptor size, partial descriptor, too many pages,
  unaligned start, a range past 2^64, overlapping descriptors); regions are cut at the
  floor and the ceiling (RAM ending at 2^64 - 4 KiB is valid) and the largest kept;
  the firmware console converts newlines and non-ASCII and loses nothing across chunks.
- `memory_map_fuzz`: arbitrary maps and descriptor sizes; checks that selection is
  ordered, above the floor and within the validated total.
- `uefi_gop_test`: each pixel format, each refused mode with its reason (a null Mode
  `no_mode`), the console's GOP chosen over another, handles past `max_gop_handles`
  ignored, the size the span drawn (a whole-BAR FrameBufferSize not mapped or reserved),
  the handle buffer freed, no GOP as an outcome;
  `uefi_gop_fuzz`: any mode description is a framebuffer a grid fits in, or a reason.
- `uefi_rtc_test`: EFI_TIME as Unix seconds (1900 to 9999, the zone ignored), each field
  past its range refused, GetTime's statuses; `uefi_rtc_fuzz`: an accepted time
  round-trips through the civil calendar. Mutations: `tests/mutations.json`.
- Booted: every `kvm-x86_64` QEMU test and `m1_uefi` go through it; the display through
  `display_*_qemu` (q35 VGA at 1024x768 and 1280x800, none) and `a64_display_*_qemu`
  (virt with ramfb, none) in the platforms, each screendump compared pixel for pixel with
  `tools/test-runner/screen_text.py`'s rendering.

## Benchmarks

2026-12-08, Intel Core i7-4810MQ, clang 20 optimized, pinned to CPU 2, median of 5 runs,
load average about 3.3 (`memory_map_bench`): validating a 300-descriptor map and selecting
32 regions takes 3.6 µs, once per boot.
