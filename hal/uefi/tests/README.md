# uefi: what the tests show

- `exit_boot_test`: the retry calls no pool service after a failure, a map that outgrows
  its room then fails loudly, the attempts are bounded, and so are the buffers before the
  first exit.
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
  round-trips through the civil calendar.
- `uefi_read_file_test`: both forms of `read_file` over a scripted firmware with a FAT
  medium (`fake_medium.hpp`), the same answer from each, every file closed and no memory
  lost: paths with `/`, `\` and `.`, names of 255 and 256 letters, directories, a program
  from no medium, a failure of each call, a size that is too small, too large or beyond
  all memory, reads that give less or claim more, and an array that is one byte short;
  `uefi_read_file_fuzz`: any medium gives a file as long as was told, or a reason.
- `uefi_take_computer_test`: the memory map after two refusals, and the reason of a
  firmware that stays or has no memory.
- `guides_uefi_qemu` (`platforms/x86_64-uefi`): `examples/uefi_first.cpp` with an
  `efi_main` of its own and no platform prints a file of its stick, the clock and the
  screen, leaves the boot services, prints the memory and powers off.
- Booted: every `kvm-x86_64` QEMU test and `m1_uefi` go through it; the display through
  `display_*_qemu` (q35 VGA at 1024x768 and 1280x800, none) and `a64_display_*_qemu`
  (virt with ramfb, none) in the platforms, each screendump compared pixel for pixel with
  `tools/test-runner/screen_text.py`'s rendering.
