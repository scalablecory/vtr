# Changelog: x86_64

Versions follow [decision 0003](../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased

- Without the x2APIC, an interrupt is sent and ended through Hyper-V's MSRs where it
  recommends them: one write each that leaves the guest, in place of a read and two writes
  to send. The boot core prints which way it is. On a real Hyper-V with 4 processors an
  interrupt to a core that sleeps took 27,000 and 29,000 cycles, and 49,000 and 44,000
  before (the middle of each run's loaded spans; two runs each by turns, 2026-12-31, on a
  PC in use). The one channel of the network card stayed the limit of the requests
  answered.
  Usage guide unchanged: the boot chooses, not the guide's reader.
- Fixed: RAM between 3 and 4 GiB was mapped uncached, as if only devices were there: a
  load from it took 83 to 88 ns where the cache takes 1. `map_ram` makes it write-back; a
  composition calls it for each RAM range after `setup_cpu`, and is told how many pages stay
  uncached for want of page tables. `map_mmio` of a device beside that RAM takes no page
  table, and works after other cores run, as its pages are uncached already.
- The panic on a CPU without the x2APIC or the TSC-deadline timer says what an image for
  Hyper-V needs.
  Usage guide unchanged: `x86_64-uefi` calls it, not a reader.
- `interrupt_sink()`: the sink that is set, for who replaces it for a while.
  Usage guide unchanged: `hyperv::machine` calls it, not a reader.
- A backtrace from an interrupt or a fault goes on into the interrupted code, in an image
  that links `vtr_interrupted_frames` (decision 0257 item 13).
  Usage guide unchanged: `unwind`'s shows it.
- Fixed: `setup_local_apic_without_timer` in x2APIC mode after a call without it sent
  interrupts through the memory-mapped registers, which no longer answered. Asked for those
  registers in x2APIC mode, it panics.
- `set_tsc_frequency` says that it is called once. It does not check.
  Usage guide unchanged: a platform's start calls both, not the guide's reader.
- A usage guide (`USAGE.md`), whose example, a strobe light, is booted on QEMU, in place of
  the example that seeded a generator on the host.
- `idle_source::wait` leaves an earlier tick armed when the next deadline is later, instead
  of writing the TSC-deadline register at every idle: one VM exit fewer a request in a guest
  with one connection. A wait may end once too early for it, never late.
- `print` and `write` wait once for a serial port that takes nothing, then drop text and say
  how much, where each byte waited for up to 100,000 reads of the port. New:
  `console_try_again`, for a panic. New hazard: "A console that nobody empties loses text".
  The wait is for each text (`machine::serial_line`): a far end that takes a character now
  and then no longer holds the core for minutes.
- `find_hypervisor_leaves` asks a Hyper-V that has no KVM leaves twice, not 256 times.
- KVM's CPUID leaves are found wherever the hypervisor puts them (`hypervisor.hpp`,
  `kvm_features`): with any of QEMU's `hv-*` properties on they move, and the TSC
  frequency and the MSI extended destination ids silently fell back. `reported_tsc_hz`
  also reads Hyper-V's frequency register.
- `local_apic.hpp`: `vtr_local_apic_fallback`, a weak function called where the CPU lacks
  the x2APIC or the TSC-deadline timer (the default panics as before), and
  `setup_local_apic_without_timer` with the memory-mapped APIC, for `hal/hyperv`.
- `write_some`, `paced_line_unfinished`, `serial_fifo_drain` and `serial_console`'s paced
  members: COM1 written without waiting, a FIFO's worth when it is empty, for the event
  log's paced console; `write` and `print` end a line it left open with a newline first.

- `map_write_combining` and `page_write_combining`: a range mapped write-combining
  through PAT entry 4, for the display's framebuffer (decision 0108 item 28).

- `interrupt_hook.hpp`: `VTR_X86_64_INTERRUPT_HOOK`, an image's own code on one IDT
  vector. The stubs call `vtr_isr_route`, a weak alias of `vtr_isr_dispatch`.

- `vtr_unwind_capture` and `vtr_unwind_restore` for the `unwind` library (decision 0096
  item 2), in the no-OS build and on the host (`x86_64_unwind_frames_test`).

- `pci_config_access`: configuration through an ECAM window for the buses it covers,
  through ports for the rest. `port_config_access` now reads all ones past offset 255 and
  ignores writes there (it aliased the low 256 bytes). `map_mmio` makes the whole 2 MiB
  pages of a range in a write-back GiB uncached without splitting them, so large windows
  fit the page-table pool.
- Breaking (decision 0039): `map_mmio` and `uncached_mmio` take a `phys_addr`;
  `identity_dma` is `machine::linear_dma_domain<identity_memory>` (coherent, virtual is
  physical); `msi_for_line` gives a `dma_addr`.
- Several cores (decision 0037): `start_cores` starts more cores with INIT-SIPI-SIPI
  through a real-mode trampoline, each with its own GDT, TSS, exception stacks, guarded
  main stack and local APIC; `this_core` and `this_apic_id`. Interrupt counts, the sink,
  MSI messages and self interrupts are per core (a block at IA32_GS_BASE). Changing a
  present page mapping once other cores run panics (no TLB shootdown).
- The console's formatter is `vtr/core/printf.hpp` and `tsc_scale` is
  `time::tick_scale` (shared with hal/aarch64); behaviour unchanged.

- `map_mmio` returns nullptr (as `machine::mmio_mapper` says) for an empty, wrapping or
  out-of-range request and when its page tables would not fit the pool, changing nothing.
- `map_firmware` maps firmware ranges (runtime services, ACPI, reserved) above RAM and
  4 GiB.
- `time_tsc` ignores a run whose stall failed and returns 0 for an implausible rate
  (`calibrate_tsc` falls back to it); `kvmclock_hz` refuses a shift of 64 or more.
- MSIs reach APIC ids above 255 through KVM's extended destination ID (`msi_address`);
  without it, setup panics.
- The formatter reads the `hh`, `h`, `j` and `t` lengths. The RDSEED/RDRAND probe runs
  CPUID once.

## 0.1.0 (2026-12-08, phase 7)

- Experimental: split out of `platforms/x86_64-uefi` 0.3.0 (decision 0025), namespace `vtr::x86_64`. `setup_cpu` takes the image's section layout instead of reading linker symbols; TSC calibration takes the firmware delay as a callable (`calibrate_tsc`); a fatal exception panics through `vtr_panic_handler` instead of calling the platform's `finish`. The entropy instructions and the clock arithmetic also build for the host, where `x86_64_entropy_test` runs this CPU's RDSEED/RDRAND through the entropy contract.
- Phase 7 review fixes (2026-12-09): `tsc_scale` conversions saturate (a far deadline wrapped into the past, and the idle loop spun); RAM is mapped up to `max_mapped_ram` without the GiB count wrapping; `format(nullptr, 0)` counts instead of printing to the serial port (`x86_64_console_test`).
