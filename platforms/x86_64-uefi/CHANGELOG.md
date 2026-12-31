# Changelog: x86_64-uefi

Versions follow [decision 0003](../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased

- `multicore<Board>` is made of `Board::on_every_core` where a `Board` names that type:
  `hv::board` does, for a channel of the network adapter for each processor.
- Fixed: every image (hello-web too) ran uncached in the RAM that firmware puts between 3
  and 4 GiB. Hyper-V does so with 4 GiB of memory or more, as do many PCs, and QEMU's `pc`
  machine; q35 does not. That RAM is write-back now. Where the page tables have no room for
  all its edges, the boot prints how many pages stay uncached.
- `boot_info::memory_map`: the firmware's memory map, for who looks beyond `memory()`.
- `multicore_board.hpp`: `multicore<Board>`, a board for `net::run_on_every_core` out of
  one for `net::machine` (decision 0289). A `Board` with a type `other_core` says itself
  what the further cores have, as `hv::board` does.
- `runtime_bench` times `memset`, and `memcpy` and `memcmp` at 18 sizes from 0 to 4 KiB,
  on a cache line and one byte past it. It also checks that `memset` writes its bytes and
  no others.
- Every image names the frames of its panics and of `print_trace()` itself, from its
  function-name table (`../uefi-common/src/frame_names.cpp`, decision 0107 item 10), unless
  it says `NO_TRACE_NAMES` (`fault_demo`, gated by `fault_demo_footprint_no_names`). Every
  web application's image prints a crash's callers too (`vtr_app_uefi` no longer passes
  `SHORT_CRASH_TRACE`).
- An exception that nobody catches is printed, `uncaught TYPE: TEXT`, before the panic
  (decision 0257 item 20).
- `print_trace()`: the calls that lead to it, also through an interrupt. A crash's trace
  names the function that failed and its callers, unless the image says
  `SHORT_CRASH_TRACE` (decision 0257 items 12 to 15).
- `pci_devices.hpp`: `pci_devices()`, the machine's PCI as a `pci::host` (decision 0246).
  `guides_nvme_demo` uses it, and its drives interrupt.
- `setup_demo` with `setup_x2apic_qemu` and `setup_xapic_qemu`: the local APIC set up a
  second time.
- `guides_demo` with `guides_qemu`: the image examples of the usage guides of `acpi`,
  `cxxabi`, `x86_64` and `xhci`, booted; the last makes it this platform's first image
  with USB. `guides_panic_demo` with `guides_panic_qemu`: the program of `unwind`'s.
- `runtime_bench` times the write of the timer's register, and `tick_demo` checks the idle
  source's timer: left armed for a later deadline, written for a nearer one, woken early
  with nothing due, delivered early, and already past. `hyperv_timer_demo` does the same
  with Hyper-V's timer.
- `reset()`: a cold reset through the firmware, which boots the image again (`reset_qemu`,
  `hyperv_reset_qemu`).
- A panic before the firmware's code may execute (a CPU without the x2APIC) halts. It
  called ResetSystem, which faulted and panicked without end where no debug-exit port ends
  the guest first, as on Hyper-V (`no_x2apic_halts_qemu`).
- `guides_hyperv_demo` keeps its diary on the boot disk when the machine has no second one
  and the boot disk carries the diary's mark (`mkvhdx.py --first-bytes switched`).
- An image as a disk for a Generation 2 Hyper-V VM (`tools/image-builder/mkvhdx.py`,
  decision 0204), booted by `hyperv_vhdx_qemu`; the README has the steps on Hyper-V.
- `gheap_qemu`: the general heap (`gheap`) under churn on the system pages, with the page
  tables checked after it; also on `aarch64-uefi` and `aarch64-kernel`.
- `hyperv_demo` and `hyperv_smp_demo`: `hal/hyperv` booted under QEMU/KVM's `hv-*`
  properties, with each property or CPU feature it needs missing in turn.
- `mapped_page_sizes`: the page sizes that map `memory()` (4 KiB and 2 MiB), for
  `alloc::mapped_provider`; `paging_qemu` checks it against the page tables.
- `rtc_seconds()`: the firmware's RTC through GetTime in the runtime services, which the
  platform keeps mapped; linked only into an image that calls it.
- `display()` and `vtr::platform-display` (decision 0108 item 28): the firmware's GOP
  framebuffer, found before ExitBootServices by the opt-in entry
  `vtr_display_efi_main`, mapped write-combining, described for `text_grid`. An image
  that does not link the opt-in is unchanged (`display_footprint_absent`).
- `pci_bridge()`: the identity host bridge, for `virtio::pci_transport::probe` (decision
  0039); `map_mmio` takes a `phys_addr`.
- Several cores (decision 0037): `cores`, `this_core`, `this_core_id`,
  `interrupts_taken` and `start_cores(n, main)` (APIC ids from the MADT, the trampoline
  page found below 1 MiB at boot). An image that starts cores gets per-core coroutine
  frame pools (`uefi-common/src/core_frames.cpp`); one that does not is unchanged.
  `smp_qemu` and `smp_overflow_qemu` boot four and two cores.
- The runtime moved to `platforms/uefi-common` (shared with `aarch64-uefi`) and the
  linker script to `tools/image-builder/uefi.ld`; the platform header adds the
  arch-neutral names of decision 0036. `runtime_bench` refills its buffers before each
  size: memcmp's published numbers past 8 bytes measured an early exit (corrected:
  about 6 times faster than bytewise at every size, not 2 to 6).

- Firmware ranges above RAM and 4 GiB are mapped before runtime code is made executable
  (ResetSystem or the RSDP there faulted); a runtime range that cannot be mapped is a
  panic at boot. A firmware Stall that fails, or a TSC frequency neither reported nor
  measurable, is a panic instead of a garbage clock. `mmio_qemu` covers both.

## 0.4.0 (2026-12-09, milestone M2)

- Preview: meets the [M2 definition](../../plan/milestones.md#m2-definition); the M1c definition still holds.
- Known hazards (README): none listed as titled items (the README's hazard prose stands).

- Split (decision 0025): the CPU code went to `hal/x86_64`, the firmware code to `hal/uefi`; this is the composition root (`efi_main`, memory provider and heap, runtime, `finish`). `platform.hpp` keeps every public name. A fatal exception now ends through the panic handler, so its report gains a `vtr panic: fatal CPU exception` line before the exit (status 35, as before).
- Fix: `map_mmio` left a range inside a GiB already mapped write-back (the low GiBs, RAM) write-back, relying on the firmware's MTRRs; its pages are now mapped uncached at 4 KiB granularity. `detail::page_uncached` added for tests.
- The machine concepts (decision 0025): `identity_dma` declares `coherent`; `uncached_mmio`, `apic_lines` and `serial_console` wrap `map_mmio`, `msi_for_line` with `set_interrupt_sink`, and `print`; `msi_message` is `machine::msi_message`.
- Fix: after a failed ExitBootServices the retry could call FreePool and AllocatePool, which UEFI 2.10 7.4 does not allow. The map buffer now has 32 descriptors of room and is never replaced after a failure (`exit_boot.hpp`, host test `exit_boot_test`).

## 0.3.0 (2026-12-08, milestone M1c)

- Preview: meets the [M1c definition](../../plan/milestones.md#m1c-definition) (M1, hardened).

- The image runs on its own 256 KiB stack (`main_stack_bytes`) with an unmapped guard page, not the firmware's. A TSS gives #DF, NMI and #MC their own stacks (IST), so a stack overflow is reported (`vtr: stack overflow`) and exits with a failure status instead of triple-faulting.
- Memory: `platform::memory()` is now a `region_provider` over every conventional region above 1 MiB (was the largest only: 166 of 216 MiB under QEMU with 256 MiB). The heap is `heap_bytes`, which a composition may define (default 16 MiB). The memory map is read into a pool buffer sized by the firmware instead of a fixed 64 KiB in `.bss`, grown on retry; `boot_info::memory_map_allocations`.
- Runtime: memcmp compares words (2 to 6 times faster), backward memmove copies words instead of `std; rep movsb` (10 to 13 times faster), memcpy copies words under 512 bytes (up to 3.6 times faster). Measured by the `runtime_bench` image.
- Page permissions: text read-execute, rodata read-only (CR0.WP), everything else no-execute (EFER.NXE), the null page unmapped; runtime-services code stays executable. Page faults are reported by kind (null dereference, write to read-only, execution of no-execute, stack overflow).

## 0.2.0 (2026-12-07, milestone M1b)

- Preview: meets the M1b release criteria ([milestones](../../plan/milestones.md#m1b-definition)): standalone build, tests on GCC, Clang and ASan, example, benchmark, README, footprint gate.
- TSC frequency from kvmclock (platform stage 42 to 11 ms); RDSEED/RDRAND entropy.
- Timer deadlines no longer fire early; idle race fixed.

## 0.1.0 (2026-12-06, milestone M1)

- First version, on the M1 path.
