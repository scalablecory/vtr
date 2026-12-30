# aarch64-uefi

Status: experimental (0.1.0). Decision 0036. How far each function of the board has come:
[its support page](../support/aarch64-uefi.md).

The no-OS platform for AArch64 under UEFI: QEMU's `virt` machine (`acpi=off`,
`gic-version=2`, `-cpu max`) with AAVMF, run under TCG on the x86-64 development host. The
composition root only: the CPU is `hal/aarch64` (translation tables, vectors, GICv2 and
v2m, the generic timer, PL011, FEAT_RNG), the firmware `hal/uefi` (the device tree from
the configuration table, ExitBootServices, the memory map), the machine description
`devicetree`. It reads the device tree, exits boot services, maps RAM and the image, sets
up the CPU, switches to its own stack and calls `vtr::platform::app_main()`.

## Files

- `include/vtr/platform/multicore_board.hpp`: `multicore`, a board with all of the
  machine's cores for `net::run_on_every_core` (decision 0289), and `mmio_again`.
- `include/vtr/platform/platform.hpp`: the same platform names as `x86_64-uefi` (decision
  0036: `clock`, `entropy`, `interrupt_lines`, `mmio`, `config_access` and `pci_config()`
  (ECAM), `identity_dma`, `idle_source`, `memory()`, `print`, `finish()`, ...) over
  `hal/aarch64`, plus the arch names (`counter_clock`, `gic_lines`), boot information
  (`boot_info`: the tree, the memory, the ECAM window, timing).
- `include/vtr/platform/pci_devices.hpp`: `pci_devices()`, the machine's PCI as one object
  for the drivers that start in one call (decision 0246).
- `src/entry.cpp`: `efi_main`; `describe()`, which takes the UART (`stdout-path`, else the
  first PL011), the GIC and its v2m frame, the timer interrupt, PSCI's conduit, the ECAM
  window and the CPU count from the tree and refuses a tree without a GICv2; the memory
  provider; `finish()`; `rtc_seconds()`, the device tree's PL031 (AAVMF's RTC)
  mapped on first use, linked only into an image that calls it.
- `src/smp.cpp`: `start_cores`, linked only into an image that calls it.
- `../uefi-common/src/runtime.cpp` (shared with `x86_64-uefi`): the C functions, frame
  pools, the panic handler.
- `../uefi-common/src/trace.cpp` (shared): `print_trace()` and the crash's trace through
  the exception entry, as on `x86_64-uefi`.
- `../uefi-common/src/frame_names.cpp` (shared): each frame's name from the image's table
  (decision 0107 item 10), as on `x86_64-uefi`, unless the image says `NO_TRACE_NAMES`.
  The table's bytes (`.vtrn`): `hello_minimal` 17,483, `web_app_uefi` 21,703, `hello_web`
  62,483 (its source lines included).
- `../uefi-common/src/display.cpp` (shared with `x86_64-uefi`): `display()` and the
  opt-in entry `vtr_display_efi_main` (link `vtr::platform-display`), as on x86-64; the
  framebuffer is mapped Normal Non-cacheable (`hal/aarch64`'s `map_write_combining`),
  and its range cleaned and invalidated (DC CIVAC) before the first paint, so no line the
  firmware left dirty through its write-back mapping lands over the grid later.
  AAVMF offers a linear framebuffer with `ramfb` (800x600, XRGB, in reserved RAM);
  its virtio-gpu GOP is PixelBltOnly, which is no display.
- `smoke/boot_smoke.cpp`, `demo/tick_demo.cpp` (timer ticks, a GIC-raised interrupt handoff,
  entropy), `demo/fault_demo.cpp` (one image per fault, `VTR_FAULT` 1 to 5).

Only the `qemu-aarch64` preset builds this directory (`tools/check.py test -p
qemu-aarch64 ...`). The M1 web app (`examples/web-app/uefi.cpp`) builds against it
unchanged and its tests take `--arch aarch64`.

Example: `demo/tick_demo.cpp` (`a64_tick_demo_qemu`); the M1 web app is the full
composition.

Untrusted input: none (the firmware handoff is trusted; the device tree it leads to is parsed by `devicetree`, which is fuzzed)
Footprint gate: `a64_footprint`

## Ownership, interrupts, allocation

The platform owns the machine after `ExitBootServices` through `hal/aarch64`. The device
tree is parsed before ExitBootServices with the size its header gives (16 MiB at most;
AAVMF grows QEMU's tree), and stays in boot-services memory the platform keeps out of the
memory provider. The memory provider and the system pages are as on x86-64: `memory()`
hands out 2 MiB chunks, which the system page heap takes as it grows and gives back. Exit
status reaches the host through semihosting (33 success, 35 failure, as the x86
isa-debug-exit statuses); without semihosting the trap is skipped and PSCI SYSTEM_OFF ends
the run.

## Known hazards

- Under TCG the machine is several times slower than KVM: timeouts of the QEMU tests are
  three times the x86 ones (`vtr_qemu_test`). Timing-sensitive checks (the tick demo's
  window of 500 to 1500 ms) can fail on a heavily loaded host.
- The hardware assumptions of `hal/aarch64` (coherent identity DMA, EL1 entry, coherent
  caches across cores, the firmware's UART baud rate and CNTFRQ_EL0, and that DC CIVAC
  over the framebuffer's Non-cacheable mapping drops the firmware's write-back lines) are
  unverified on hardware until phase 15: TCG models no caches.

## Not supported

ACPI boot (the tree is required), GICv3, more than eight cores (`start_cores`, decision
0037, starts the device tree's `cpu` nodes with the PSCI enable method), EL2 entry, UEFI runtime
services after ExitBootServices (the RTC is read from its PL031 instead), Secure Boot; of the display, mode setting, a Blt-only
GOP (virtio-gpu) and a framebuffer that overlaps RAM the platform mapped cacheable
(`unmappable`).

## Benchmarks

The shared runtime's AArch64 paths (word loops), timed in the guest (`a64_runtime_bench`,
run by `a64_runtime_bench_qemu`, which also checks every size to 300 bytes at every
alignment) against bytewise loops. 2026-12-09, QEMU 8.2 TCG on an Intel Core i7-4810MQ,
load average 2.0, fastest of 3 rounds. TCG translates each guest instruction, so these
compare the two loops, not an Arm core's speed. ns per call:

| Size | memcpy | bytewise | memmove backward | bytewise | memset | bytewise | memcmp (equal) | bytewise |
|---|---|---|---|---|---|---|---|---|
| 8 B | 93 | 136 | 109 | 145 | 92 | 125 | 98 | 186 |
| 64 B | 92 | 453 | 99 | 507 | 72 | 393 | 162 | 782 |
| 512 B | 228 | 2558 | 183 | 2749 | 139 | 2165 | 767 | 4266 |
| 1500 B | 598 | 7422 | 480 | 8049 | 347 | 6252 | 1796 | 12248 |
| 64 KiB | 22633 | 326721 | 17527 | 347161 | 13173 | 269857 | 75688 | 532650 |

## Verification

`a64_boot_smoke_qemu`, `a64_tick_demo_qemu`, `a64_null_deref_qemu`, `a64_write_text_qemu`,
`a64_exec_data_qemu`, `a64_stack_overflow_qemu`, `a64_undefined_qemu` (each fault
diagnosed and the run failed with status 35), `a64_memory_qemu` (as `memory_qemu`, from
`../uefi-common/demo/memory_demo.cpp`), `a64_paging_qemu` (as `paging_qemu`, from
`../uefi-common/demo/paging_demo.cpp`), `a64_gheap_qemu` (as `gheap_qemu`, from
`../uefi-common/demo/gheap_demo.cpp`), `freestanding_link_probe_qemu`, `a64_footprint`
(no x86 or ACPI code in an AArch64 image), `a64_display_ramfb_qemu` (the screendump equals
`tools/test-runner/screen_text.py`'s rendering pixel for pixel), `a64_display_none_qemu`
and `a64_display_bltonly_qemu` (no display, no error), `a64_display_footprint_absent` (an
image without the opt-in links none of the display), `a64_rtc_footprint_absent` (nor,
without a call, the RTC's reading; `hello_web_qemu` reads it), `a64_runtime_bench_qemu`
(the runtime's word loops against bytewise references), and the M1 tests `m1_uefi`,
`m1_uefi_shipped`, `m1_uefi_idle`, `interop_uefi` (DHCP from dnsmasq and udhcpd, mDNS with
Avahi, HTTP with wrk, netem impairment), all in the `qemu-aarch64` preset.
