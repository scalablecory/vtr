# Changelog: riscv32-virt

Versions follow [decision 0003](../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- An exception that nobody catches is printed, `uncaught TYPE: TEXT`, before the panic
  (decision 0257 item 20).
- `print_trace()`: the calls that lead to it, also from an interrupt hook (decision 0257
  items 12 to 14). The platform depends on `unwind`.
- Breaking: `route_device_lines` takes the program's `riscv::plic::interrupt_source` first,
  whose `wait` opens its line (decision 0237).
- `rv_guides_demo` with `rv_guides_qemu`: the example of `riscv`'s usage guide, booted.
- `rv_spi_nor_demo`, an image for QEMU's `sifive_u` with a serial NOR flash part, and its
  twin `rv_spi_nor_sim`. The board's addresses are in a header per board; images for
  `virt` have the same code as before.

- Provide the C ABI `memchr` required by unused compiled library sections retained by
  the all-library freestanding probe. The native memory contract checks the provider.

- The system pages are all the free RAM (decision 0113 item 6): `link.ld` puts the stack
  guard and the 16 KiB main stack at the top of RAM and defines the region from the end
  of .bss to the guard; the 64 KiB `page_region` array is gone. `frame_pool_bytes()`
  returns the region's size. The demo checks the region against the sections' symbols
  and takes the pages back from the page heap; the frames demo sizes its chain from the
  region. Known hazard renamed: "The system pages never grow past the free RAM" (was
  "The page region is sized for the demo").

- Review 2026-12-10: harts other than 0 park in `_start` (RV-8); tests for the guard's
  extent and load faults, the idle wait's mask order, halting without semihosting, the
  held PLIC claim, the threshold, a stray source and the setup panics.
- Device lines through QEMU virt's PLIC (`route_device_lines`, `enable_line`; the
  goldfish RTC's address and source) and the `rv_plic_qemu` demo.

- First version (decision 0041): reset, the linker script (512 KiB of RAM, as on the
  RP2350) and the runtime for QEMU's riscv32 `virt` with no firmware; the constrained
  demo, the overflow and frame-exhaustion failures, a runtime benchmark and a footprint
  gate.
