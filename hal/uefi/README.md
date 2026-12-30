# uefi

Status: experimental (0.1.0). Decisions 0018 (platform), 0025 (HAL).

Names: target `vtr::uefi`, include `<vtr/uefi/...>`, namespace `vtr::uefi`.

The firmware side of booting under UEFI (2.10), header only and architecture-neutral, so
the x86-64 and the AArch64 platform share it. The retry rules and the memory map's
validation are pure functions, tested and fuzzed on the host. It is not a kit for programs
that stay inside the firmware. How to use it: [USAGE.md](USAGE.md).

- the UEFI tables and calls vtr uses, and where the ACPI tables or a device tree begin;
- leaving the boot services in one call, `take_computer` (decision 0265), with UEFI's
  retry rules;
- a whole file of the medium that the program was started from, `read_file`, in the
  firmware's memory or in an array of the caller's;
- memory map validation and selection of conventional regions;
- the firmware console until ExitBootServices;
- the Graphics Output Protocol's framebuffer (decision 0108 item 28): found before
  ExitBootServices in the mode the firmware chose, described for `text_grid`, or why
  there is none (no GOP, PixelBltOnly, masks or geometry no grid can draw in), which is
  an outcome, not an error;
- the real-time clock: GetTime's EFI_TIME as UTC seconds since 1970, or why there is
  none (no clock, a failure, a time that is not a date), an outcome too.

Example: `examples/uefi_first.cpp`, a program with an `efi_main` of its own that greets
with the text of a file and tells the date, the screen and the free memory, booted by
`guides_uefi_qemu`.

Untrusted input: the medium that a file is read from (`uefi_read_file_fuzz`), the firmware's memory map (`memory_map_fuzz`), the GOP mode the firmware describes (`uefi_gop_fuzz`), the time GetTime writes (`uefi_rtc_fuzz`)
Footprint gate: `m1_footprint_uefi`

## Files

- `include/vtr/uefi/uefi.hpp`: the tables and calls used (boot services: memory map, pool,
  AllocatePages, HandleProtocol, LocateHandleBuffer, ExitBootServices, Stall; runtime
  services: ResetSystem (GetTime is `rtc.hpp`'s); the system and configuration tables),
  with `find_rsdp` for the ACPI 2.0 RSDP and `find_dtb` for a device tree.
- `include/vtr/uefi/exit_boot.hpp`: `exit_boot_services(fw)`, the retry rules, over a
  `Firmware` the host test scripts; `boot_firmware` is the real one. The map buffer comes
  from the pool with 32 descriptors of room and is replaced only before the first failed
  ExitBootServices: after that UEFI allows only GetMemoryMap and ExitBootServices (7.4),
  so a map that outgrows the room is an error. At most 8 attempts.
- `include/vtr/uefi/take_computer.hpp`: `take_computer(firmware, image)`, that step for a
  program: the memory map, or why the firmware stays, as a `std::expected`.
- `include/vtr/uefi/read_file.hpp`: `read_file(firmware, image, path)`, with an array of
  the caller's or without, and `file_error` with its `describe`. The path is opened a name
  at a time, and the file read a mebibyte at a time, as some firmware wants it.
- `include/vtr/uefi/memory_map.hpp`: `validate` (well-formed descriptors, the end of RAM,
  conventional totals), `select_conventional<N>` (the largest N conventional regions above
  a floor, largest first, with a count of those left out) and `each_ram_range` (all RAM,
  whatever its type, with neighbours joined, for who sets up page tables); `describe` says
  in words what `validate` refused, as those of `gop.hpp` and `rtc.hpp` do for their
  reasons.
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

## Ownership, cancellation, allocation

`exit_boot_services` allocates the map buffer from the firmware pool (EfiLoaderData, which
the image keeps); the result points into it. `read_file` without an array takes the size
of the file there, once, and the program keeps it too; after an error it has given it
back, and in every case it has closed what it opened. Everything else reads caller memory
and allocates nothing. `memory_map::each` copies each descriptor out, so the buffer needs
no alignment. Nothing suspends, so there is nothing to cancel.

## Limits and frames

`exit_boot_attempts` (8), `exit_boot_allocations` (8: map buffers before a map that keeps
outgrowing them is a failure) and `exit_boot_slack_descriptors` (32). A descriptor may
cover at most 2^40 pages; one ending at or past 2^64 is malformed, and two that share a
page are refused (`overlaps`: the same memory would be given out twice; every pair is
compared, once, at boot). `select_conventional` keeps N regions (the platform uses 32)
between a floor and a ceiling (the platform's mappable RAM). A name in a path has at most
255 characters, as in a FAT directory; a longer one is `no_file`. No coroutines, so no
frames.

## Known hazards

- `firmware_console` and `read_file` must not be used after ExitBootServices (the
  protocols are gone), nor after a `take_computer` that failed; nothing checks that.
- `select_conventional` believes the map. One that `validate` has not accepted can give the
  same memory out twice.
- `read_rtc` ignores the time zone: a PC whose firmware keeps local time is off by its zone.

## Not supported

Of files: writing a file, and a list of what is in a directory. Files of another medium
than the program's own. Other boot services (events, more protocols), runtime services
beyond ResetSystem and GetTime (variables, SetTime, the wakeup alarm, GetTime's
capabilities), a time zone or daylight saving (a firmware keeping local time reads off by
its zone), Secure Boot, memory attributes tables. GOP: no
mode setting (the firmware's choice is kept), no Blt (PixelBltOnly is no display),
masks wider than 8 bits a channel, more than one display.

## Verification

- `exit_boot_test`, `memory_map_test`, `uefi_gop_test` and `uefi_rtc_test`: the retry
  rules over a scripted firmware, each malformed map, each refused screen, each date field.
- `uefi_read_file_test` (11 cases) and `uefi_take_computer_test` (2 cases): a scripted
  firmware with a medium that fails at each step, or lies about a size.
- `memory_map_fuzz`, `uefi_gop_fuzz`, `uefi_rtc_fuzz` and `uefi_read_file_fuzz`, one per
  kind of untrusted input.
- `guides_uefi_qemu` (`platforms/x86_64-uefi`): the guide's program, with no platform.
- Every `kvm-x86_64` QEMU test and `m1_uefi` boot through it.
- Mutations: `tests/mutations.json`. What each test shows: `tests/README.md`.

## Benchmarks

2026-12-08, Intel Core i7-4810MQ, clang 20 optimized, pinned to CPU 2, median of 5 runs,
load average about 3.3 (`memory_map_bench`): validating a 300-descriptor map and selecting
32 regions takes 3.6 µs, once per boot.
