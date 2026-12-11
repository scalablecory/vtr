# Changelog: aarch64

Versions follow [decision 0003](../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- Phase 13b (decision 0048): a machine without a GIC (the BCM2836 path) names its own
  IRQ handler in `machine_description::irq`, which reports through `timer_interrupt`,
  `device_interrupt(line)`, `foreign_interrupt` and `spurious_interrupt`;
  `console_init(console_put)` takes a board UART's put function; `system_reset` (PSCI
  SYSTEM_RESET); the tables switch turns on the caches and the MMU with SCTLR's C and I
  bits set.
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
