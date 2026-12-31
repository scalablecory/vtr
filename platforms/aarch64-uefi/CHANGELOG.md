# Changelog: aarch64-uefi

Versions follow [decision 0003](../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- `multicore<Board>` is made of `Board::on_every_core` where a `Board` names that type.
- `multicore_board.hpp`: `multicore<Board>`, a board for `net::run_on_every_core` out of
  one for `net::machine` (decision 0289). A `Board` with a type `other_core` says itself
  what the further cores have.
- Every image names the frames of its panics and of `print_trace()` itself, from its
  function-name table (decision 0107 item 10), unless it says `NO_TRACE_NAMES`.
- An exception that nobody catches is printed, `uncaught TYPE: TEXT`, before the panic
  (decision 0257 item 20).
- `print_trace()`, and a crash's trace with the function that failed and its callers, as
  on `x86_64-uefi` (decision 0257 items 12 to 15). The trace says where a caller can be
  wrong.
- `pci_devices.hpp`: `pci_devices()`, the machine's PCI as a `pci::host` (decision 0246).
- `mapped_page_sizes`, as on `x86_64-uefi`; `a64_paging_qemu` checks it against the page
  tables.
- `rtc_seconds()`: the device tree's PL031 (the RTC AAVMF's GetTime reads; the runtime
  services are not mapped after ExitBootServices), mapped on first use; linked only into
  an image that calls it. The platform depends on `arm` and `regs`.
- `display()` and `vtr::platform-display` (decision 0108 item 28): the firmware's GOP
  framebuffer (ramfb under AAVMF), mapped Normal Non-cacheable, described for
  `text_grid`; an image without the opt-in is unchanged (`a64_display_footprint_absent`).
- `pci_bridge()` (decision 0039): the PCIe host's 32- and 64-bit memory windows from the
  device tree's `ranges`, counted in `boot_info::pci_windows_ignored` past four; BARs are
  translated through them before they are mapped.
- First version (decision 0036): AArch64 UEFI boot on QEMU `virt` with AAVMF; the machine
  described by the firmware's device tree; the platform names shared with
  `x86_64-uefi`, so the M1 application builds for both from one source.
- Several cores (decision 0037): the same core names as `x86_64-uefi`, the cores from
  the device tree's `cpu` nodes (PSCI enable method), at most eight;
  `a64_smp_qemu` and `a64_smp_overflow_qemu`.
