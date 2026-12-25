# Changelog: aarch64

Versions follow [decision 0003](../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- A backtrace from an interrupt or a fault goes on into the interrupted code, in an image
  that links `vtr_interrupted_frames` (decision 0257 item 13). The usage guide's crash
  names its function and line through `tools/symbolize/symbolize.py`.
- `bind_checked_spi(id, line, edge)`, for a platform that takes the program's source itself.
- Breaking: `bind_spi(id, line)` binds an edge-triggered SPI only. A level SPI takes
  `bind_level_spi(source, id, line)`, whose `source` is an `aarch64::interrupt_source`,
  new: its `wait` unmasks the line (decision 0237), and an `exec::interrupt_source` does
  not compile there. A driver no longer calls `rearm_spi` before it waits.
  Usage guide unchanged: its program has software lines only.

- A usage guide (`USAGE.md`), whose example is booted on QEMU's virt, in place of the
  example that printed a page table.

- `print` and `write` wait 100 ms once for a UART that takes nothing, then drop text and
  say how much, where each character waited for up to 100,000 reads. New:
  `console_try_again`, for a panic. New hazard: "A console that takes nothing loses text".
  Breaking: a board's UART is a `board_console` (`room` and `send`), not a `console_put`,
  and `write_some` no longer waits for one.

- `write_some`, `paced_line_unfinished`, `serial_fifo_drain` and `serial_console`'s paced
  members: the PL011 written without waiting, what its transmit FIFO has room for, for the
  event log's paced console; `write` and `print` end a line it left open with a newline
  first.

- `map_write_combining` and `page_non_cacheable`: a range mapped Normal Non-cacheable,
  for the display's framebuffer (decision 0108 item 28); `map_write_combining` cleans and
  invalidates the range's lines (DC CIVAC) after mapping it, so none the firmware left
  dirty through its write-back mapping is evicted over the new stores.

- `interrupt_hook.hpp`: `VTR_AARCH64_INTERRUPT_HOOK`, an image's own code on one
  exception vector. The vectors call `vtr_a64_route`, a weak alias of `vtr_a64_exception`.

- `vtr_unwind_capture` and `vtr_unwind_restore` for the `unwind` library (decision 0096
  item 2); `vtr_a64_switch_translation` gained its unwind entry (13j's E2 check).

- 13b review fixes: a core PSCI starts at EL2 drops to EL1 as a spin-table core does
  (P13B-2); entered with the caches off, `setup` invalidates the image's lines before
  turning them on (P13B-7).
- Phase 13b (decision 0059): `gicv2.hpp` and `pl011.hpp` moved to `hal/arm`
  (`vtr::arm::gic`, `vtr::arm::pl011`; `aarch64::gic` stays as an alias). Cores started
  by the spin table (`core_spec::release`, entered at EL2) as well as PSCI;
  `machine_description::core_init` and `wake` for a machine without a GIC.
  `interrupt_core` is a per-core doorbell word plus SGI 0 (or `wake`), for any line below
  64; wired SPIs through `bind_spi` and `rearm_spi`.

- Phase 13b (decision 0050): a machine without a GIC (the BCM2836 path) names its own IRQ
  handler in `machine_description::irq`, which reports through `timer_interrupt`,
  `device_interrupt(line)`, `foreign_interrupt` and `spurious_interrupt`; `console_init`
  takes a board UART's functions; `system_reset` (PSCI SYSTEM_RESET); the tables switch
  turns on the caches and the MMU with SCTLR's C and I bits set.
- Decision 0039: `map_mmio` and `device_mmio` take a `phys_addr`; `identity_dma` is
  `machine::linear_dma_domain<identity_memory>`, and `noncoherent_dma` the same over
  `noncoherent_memory`, whose maintenance is `clean_dcache` (DC CVAC) and
  `clean_invalidate_dcache` (DC CIVAC) by line, then DSB SY (`src/cache.cpp`;
  `start_cores` uses the clean too). `msi_for_line` gives a `dma_addr`.
- First version (decision 0036): identity page tables, exception vectors with SIMD
  state saved, SP_EL0/SP_EL1 stacks with a guarded main stack, GICv2 and the v2m MSI
  frame, the generic timer clock, FEAT_RNG entropy, the PL011 console, PSCI and
  semihosting exit. Boots the M1 application on QEMU `virt`.
- Several cores (decision 0037): `start_cores` turns cores on with PSCI CPU_ON, each with
  its stacks in a window above the identity map with guard pages, its GIC CPU interface,
  its timer and its share of the v2m SPIs; `this_core` and `this_mpidr`. Interrupt
  counts, the sink and MSI messages are per core (a block at TPIDR_EL1).
  `identity_map::map_window` and `translate`; `gicv2::init_cpu`, `this_cpu_mask` and
  `route`.
