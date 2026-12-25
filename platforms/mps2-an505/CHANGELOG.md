# Changelog: mps2-an505

Versions follow [decision 0003](../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- An exception that nobody catches is printed, `uncaught TYPE: TEXT`, before the panic
  (decision 0257 item 20).
- `print_trace()`: the calls that lead to it, also from an interrupt handler (decision
  0257 items 12 to 14). The platform depends on `unwind`.
- `cm_gpsdo_second` with `cm_gpsdo_second_qemu`: the instructions and the stack of a second
  of `gpsdo`'s clocks. The test bounds the instructions, which QEMU counts.
- `platform::interrupt_source`, `cortex_m`'s, whose `wait` opens its line (decision 0237);
  the demos no longer call `enable_line`.
- `cm_setup_twice_qemu` and `cm_setup_lines_qemu`: what `cortex_m::setup` refuses.
- `platform::enable_line`, and the interrupt lines are interrupts 5 to 12, where 80 to 87
  were: line 0 is the board's dual timer, a device that a program can wait for.
  `cm_held_line_demo` with `cm_held_line_qemu` boots it.
- `cm_guides_demo` with `cm_guides_qemu`: the examples of `cortex_m`'s usage guide,
  booted.
- Provide the C ABI `memchr` required by unused compiled library sections retained by
  the all-library freestanding probe. The native memory contract checks the provider.

- The system pages are all the free RAM (decision 0113 item 6): `link.ld` puts the
  16 KiB main stack at the top of RAM and defines the region from the end of .bss to its
  bottom; the 64 KiB `page_region` array is gone. `frame_pool_bytes()` returns the
  region's size. The demo checks the region against the sections' symbols and takes the
  pages back from the page heap; the frames demo sizes its chain from the region. Known
  hazard renamed: "The system pages never grow past the free RAM" (was "The page region
  is sized for the demo").

- First version (decision 0038): the constrained profile's composition root on QEMU
  `mps2-an505` (Cortex-M33, Secure). It provides the vector table, reset, the linker
  script, the C/C++ runtime and fixed coroutine frame pools with no fallback. The demo
  and the stack-overflow and frame-exhaustion images run under `qemu-system-arm`.
