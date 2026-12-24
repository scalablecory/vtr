# 0090: PCIe enumeration and resource assignment, and what PCI functions attach to

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-17)
- Date: 2026-12-13
- Phase: 13f
- Governs: `libraries/platform/devicetree/`, `libraries/platform/pci/`,
  `platforms/aarch64-kernel/`

May be renumbered at merge if another record takes 0090 first.

## Context
Until now `pci` read configuration as firmware left it (`pci::enumerate`, decision 0039's
`host_bridge`): enough under UEFI, where the firmware numbers buses and places BARs, but
not on the kernel-image platform (decision 0050), where nothing has touched PCI before the
image runs. QEMU's `virt` with `-kernel` leaves every bridge unnumbered and every BAR at
0. Phase 13f's longest chain starts here: xHCI (`qemu-xhci`, VL805 behind the Pi 4's
root port) and the RP1 endpoint (behind the Pi 5's root port) both need a function behind
a root port with its BARs assigned, its interrupts routed, its DMA domain known and its
link resettable. Configuration space is device input, so everything that reads it must
survive any answer.

## Alternatives
1. **Keep firmware's assignment, add only what is missing.** Works only where firmware
   enumerates (UEFI). The Pi's firmware does not program the PCIe bridge's BARs for an
   OS; the kernel platform would have nothing.
2. **Assign only what firmware left empty.** Linux's default on most platforms. Needs to
   trust firmware's windows and numbers and to fit new BARs around them; more states and
   more code than starting over, for no gain at boot before any driver runs.
3. **Reassign everything at boot (chosen).** Every function quiesced, every bus numbered,
   every BAR and window placed and programmed from the host bridge's apertures. One code
   path for every platform, and the whole result is in one table the platform and
   drivers query.

For the table: a heap tree (no general heap in freestanding profiles), a per-bus callback
(drivers would re-derive parents for INTx swizzle and reset), or a fixed-capacity array in
parent-before-child order (chosen: `topology<N>`, about 260 bytes a function, sized by the
composition; overflow is counted, never silent).

For waits after a secondary bus reset (100 ms to over 1 s by the specification): a
blocking call (stalls the single cooperative core), or a stepper that says when to call
again (chosen, with a blocking wrapper for boot).

## Decision
- `pci::assign(config, resources, topology)` quiesces every function (I/O, memory and bus
  mastering off), numbers buses depth first from `first_bus + 1` (each bus's bridges are
  closed before any of them is numbered, so stale numbers cannot claim a bus twice),
  sizes BARs and bridge windows, places them largest alignment first (no padding between
  BARs; each bridge window is rounded to its granule and aligned to its largest child),
  and programs everything. Bridges forward and master; functions keep decoding off for
  their drivers. Below PCIe root and downstream ports only device 0 is scanned.
- Placement policy: I/O from 0x1000 to 64 KiB; non-prefetchable memory (and every
  32-bit or non-prefetchable BAR) below 4 GiB; 64-bit prefetchable BARs in the host's
  64-bit window when every bridge on the path has a window that reaches it, else in
  memory. What does not fit stays unassigned and counted (`node::complete()` false).
- `host_bridge` windows carry their kind (I/O, 32- or 64-bit memory) from the tree's
  `ranges`; `resources_of` turns them into the apertures.
- Interrupts: `topology_view::intx` swizzles INTx through every bridge to the root bus
  function and pin; the platform maps that through the host's `interrupt-map`
  (`devicetree::blob::map_interrupt`, `platform::pci_bind_intx`). MSI and MSI-X take
  messages from the platform's interrupt lines (GICv2m on `virt`, decision 0036).
- DMA (hardware assumption, recorded per CLAUDE.md): with no IOMMU, every function below
  a host bridge shares one domain. On `virt` it is the identity, coherent domain
  (`dma-coherent`, no `iommu-map`, no `dma-ranges`): `platform::pci_dma()` offers
  `identity_dma` only when the tree says exactly that, and nothing otherwise. An IOMMU
  (QEMU's `iommu=smmuv3`, the Pi 5's) is not supported: per-function domains would
  attach here when one is.
- Reset: `pci::secondary_reset` steps through assert (2 ms), the link (1 s bound), the
  settle time (100 ms, 1 s below a conventional bridge) and device readiness (1 s bound,
  with CRS Software Visibility on where the root port offers it);
  `pci::subtree_restore` programs the subtree again a level at a time and waits for each
  level's functions with the same bounds, since what is behind a switch cannot be reached
  before the switch has its bus numbers; `topology_view::restore` does it without waiting
  and returns how many functions did not answer.
- Error reporting: `read_errors`/`clear_errors` over the status registers, PCIe Device
  Status and AER (clearing only the bits read), `enable_error_reporting` for functions
  and root ports.

## Consequences
- One enumeration for the kernel platform's `virt` now, the Pi 4/5 root ports later, and
  any UEFI platform that chooses to reassign.
- Calling `assign` on a bus whose functions are in use breaks them: it is for boot.
- Not supported: hot plug (no window reserve for empty slots), ARI, SR-IOV, expansion
  ROMs, 32-bit I/O above 64 KiB, a host whose buses do not start at 0, an IOMMU.
- Revisit for hot plug (xHCI does not need it; Thunderbolt-like topologies would) or when
  a platform with an IOMMU is composed.

## Evidence
- Host: `pci_test` (topology, capability, MSI, link, AER and reset cases over
  `pci::testing::sim_config`, which routes configuration by the bus numbers programmed);
  `pci_topology_fuzz` with an oracle that every assignment lies inside its window,
  aligned and disjoint.
- QEMU 11.1.4 `virt`: `kernel_pci_virt_qemu` (12 functions behind root ports, a
  PCIe-to-PCI bridge and a PCI bridge; INTx, MSI and MSI-X from the e1000e; reset and
  restore), `kernel_pci_aer_virt_qemu` (an injected correctable error reported by the
  root port), `kernel_validate_virt_qemu` (link state).
- PCI Express Base 6.0 (6.6.1 reset timing, 7.5.3 PCIe capability, 7.8.4 AER),
  PCI-to-PCI Bridge Architecture 1.2 (3.2 type 1 header, 9.1 INTx swizzle), PCI Local Bus
  3.0 (6.8 MSI), IEEE 1275 PCI binding and the Devicetree Specification 2.4.3
  (interrupt-map).
