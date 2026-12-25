# pci

Status: preview (0.4.0).

Names: target `vtr::pci`, include `<vtr/pci/...>`, namespace `vtr::pci`.

PCI and PCI Express configuration over a platform-supplied `config_access` (port I/O,
ECAM or a simulation): reading what firmware set up, or enumerating and assigning a whole
hierarchy below a host bridge, then the per-function pieces drivers need. Header-only,
portable, no allocation. It does not map memory, take interrupts or own a function:
message addresses, mappings and interrupt maps come from the platform (decisions 0039,
0090). [USAGE.md](USAGE.md) shows it in use.

- Enumeration with assignment: buses numbered depth first through bridges and root
  ports, BARs and bridge windows sized, placed from the host's apertures and programmed.
- A fixed-capacity topology: parents, BARs, windows, the INTx swizzle, restore after
  reset.
- Capability walks, standard and extended.
- MSI (32/64-bit, multiple messages, per-vector masks) and MSI-X.
- The PCI Express capability: port type, link capabilities and status.
- Error reporting: status, PCIe Device Status and AER; enable, read, clear.
- Secondary bus reset of a bridge, and the restore of all that is below it a level at a
  time, with every wait bounded, as steppers or blocking.
- A simulated configuration space for host tests (`vtr/pci/testing/sim_config.hpp`).

API: `vtr/pci/pci.hpp`, `vtr/pci/topology.hpp`, `vtr/pci/pcie.hpp`.

- `enumerate(access, f)`: a hierarchy that firmware has numbered, read only.
- `assign(access, resources, topology)`, `resources_of(host_bridge, first_bus, last_bus)`;
  `topology_view::find`, `intx`, `program`, `restore`; `subtree_restore`,
  `restore_subtree`.
- `device`: `read_bar`, `find_capability`, `find_ext_capability`, `read_msi` and
  `enable_msi`, `read_msix` and `enable_msix`, `set_command`; `write_msix_entry`.
- `read_link`, `read_errors`, `clear_errors`, `enable_error_reporting`,
  `secondary_reset`, `reset_secondary_bus`.
- A BAR's base is a `bus_addr`; `host_bridge` (up to four windows, each I/O, 32- or 64-bit
  memory) gives the physical address the CPU maps it at. `ecam_access` reads
  configuration space through a mapped window.

Examples: `examples/pci_list.cpp` (a small `lspci`, on `examples/q35.txt`, the registers
of a QEMU 11.1.4 `q35` in the form of `lspci -xxx`), `examples/pci_assign.cpp` (addresses
for every device, and a disk started), `examples/pci_reset.cpp` (a device that hangs),
`examples/pci_image.cpp` (through a mapped window; booted by
`kernel_guides_virt_qemu`).

Untrusted input: configuration space, fuzzed by `pci_config_fuzz`, `pci_topology_fuzz`.
Footprint gate: `pci_footprint`.

An image that never enumerates links none of it: `kernel_pci_footprint`
(platforms/aarch64-kernel).

## Files

- `include/vtr/pci/pci.hpp`: addresses, `config_access`, `device` (registers, BARs,
  capability walks, MSI, MSI-X), `host_bridge`, `ecam_access`, the read-only `enumerate`.
- `include/vtr/pci/topology.hpp`: `resources`, `node`, `topology<N>`, `assign`,
  `subtree_restore`.
- `include/vtr/pci/detail/topology_impl.hpp`: their member functions.
- `include/vtr/pci/pcie.hpp`: the PCI Express capability, link state, error reporting,
  secondary bus reset.
- `include/vtr/pci/host.hpp`: `host`, a machine's PCI as one object for the drivers that
  start in one call, `opened` and `open_error`; `include/vtr/pci/detail/host_impl.hpp`
  has its bodies.
- `include/vtr/pci/testing/sim_config.hpp`: the simulated configuration space.
- `include/vtr/pci/testing/sim_slots.hpp`: a simulated PC's slots, for the models of cards
  under a `host`: register windows, bus mastering, MSI and MSI-X, a card pulled out.
- `include/vtr/pci/testing/sim_pc.hpp`: what the drivers' simulated PCs share: a `host`
  over those slots, the memory that the cards reach, and an event source for a program.

## Ownership, cancellation, allocation

A `device<C>` is a value (an accessor pointer and an address); it owns nothing. A
`topology<N>` holds N nodes (about 260 bytes each) and is not copyable; `assign` fills it
and nothing else keeps state. BAR sizing writes all-ones with decoding disabled and
restores the BAR and command register. `secondary_reset` holds a device value and its
saved registers; abandoning it mid-reset leaves Secondary Bus Reset as it was at the last
poll (set while asserting), so a caller that gives up polls it to the end or clears the
bit. `subtree_restore` refers to the access and the topology, which must outlive it.
Nothing allocates, blocks (except `reset_secondary_bus` and `restore_subtree`, through the
caller's sleep) or is cancellable.

A `host` holds copies of the access, the bridge, the mapper and the DMA domain, does not
move, and outlives each `opened` that it gave. An `opened` owns nothing: its driver ends
the function's DMA with `stop_dma()`.

### Errors

`host::open` is the only function that throws: `io_failure` (`not_connected`) when nothing
answers at the address, `invalid_argument` (`unsupported`) when the function lacks the
registers or they cannot be reached. The function's DMA and interrupts are off then, and
its memory decoding is as it was. All else returns values: `send_interrupts` gives
`interrupt_kind::none` where the function can send none.

## Limits and frames

- `assign`: at most N functions (the rest counted as dropped), buses up to
  `resources::last_bus`, bridges 32 levels deep (deeper ones closed and counted);
  configuration reads at most 32 devices x 8 functions a bus, one device below a PCIe
  downstream port. Placement is O(64 x N) per bridge and space.
- I/O assigned from 0x1000 to 64 KiB only; non-prefetchable memory below 4 GiB.
- Capability walks: 48 standard entries, 960 extended; offsets past 4 KiB read all ones.
- `enumerate`: 8 bridges deep, each bus once. No coroutines, no frames. `host::all`: any
  depth, each bus once, in the order of their numbers.
- Reset waits (defaults, `reset_timing`): assert 2 ms, link 1 s, settle 100 ms (1 s
  below a conventional bridge), ready 1 s, polls 1 ms apart.

## Known hazards

- **`assign` reprograms everything.** It quiesces every function and moves every BAR and
  bus number: called on a hierarchy with drivers running, it cuts them off. Call it once
  at boot, before any driver probes.
- **A BAR that did not fit has no address but still decodes if enabled.** `assign` leaves
  decoding off; a driver that enables a function whose `node::complete()` is false may
  decode at the BAR's reset value. The `pci_function` probes of e1000 and NVMe check the
  bridge translation, which refuses address 0 on `virt`, but do not consult the topology.
- **One function can leave its siblings without addresses.** A bridge's window holds all
  that lies below it or nothing: a device that asks for more than the aperture has takes
  every function behind the same bridge with it, and so does the bridge's own BAR of that
  kind (memory or I/O). They are counted, and `node::complete()` is false for them.
  Without an IOMMU a hostile device there can do worse by DMA; support for one would be
  the reason to give each device a share.
- **A reset's `done` speaks for device 0 of the secondary bus.** Behind a switch a device
  may need longer. `topology_view::restore` does not wait: it leaves out what does not
  answer, and returns how many that are. `subtree_restore` waits for each level.
- **BAR sizing briefly disables decoding** (`read_bar`): meant for boot. `host::open` and
  `host::send_interrupts` do it, so no driver may run on that function.
- **A card that was pulled out gets two BARs back at most.** `register_window::before`
  restores the driver's own registers and the MSI-X table; firmware's other addresses on
  that function are lost.
- **`reset_secondary_bus` blocks** for at least 100 ms (1 s behind a conventional
  bridge), and `restore_subtree` as long again for each level of links below; a
  cooperative caller at run time drives `secondary_reset` and `subtree_restore` from its
  timer.

## Not supported

- Hot plug: no window space is reserved for an empty slot.
- ARI, SR-IOV, expansion ROM BARs, Enhanced Allocation.
- 32-bit I/O space above 64 KiB; a host bridge whose bus numbers do not start where its
  ECAM window does (the kernel platform refuses one not starting at 0).
- An IOMMU: every function shares the host bridge's DMA domain (decision 0090).

## Verification

- `pci_test`: bus and window assignment over `sim_config` checked by an oracle
  (`tests/topology_test.cpp`); extended capabilities, MSI, MSI-X, link state, AER and
  every outcome of the reset stepper (`tests/pcie_test.cpp`); ECAM addressing, the
  read-only scan, BAR sizing and host bridge windows (`tests/pci_test.cpp`); `host`'s
  loops, opening and interrupts (`tests/pci_host_test.cpp`). The cases
  each source covers are listed in `tests/README.md`.
- `pci_config_fuzz`, `pci_topology_fuzz` (corpora in `fuzz/corpus/`,
  `fuzz/topology_corpus/`, replayed by `*_fuzz_replay`).
- QEMU 11.1.4 `virt` (platforms/aarch64-kernel): `kernel_pci_virt_qemu`,
  `kernel_pci_aer_virt_qemu`, `kernel_validate_virt_qemu`; under UEFI and on q35 the
  virtio, e1000 and NVMe compositions use the read-only path.
- Mutations: `tests/mutations.json`; `tests/README.md` says what they do not cover.

## Benchmarks

Boot-time code. Each configuration access is a port I/O on hardware (hundreds of
nanoseconds under KVM), which dominates; this measures the scan itself. 2026-12-07, Core
i7-4810MQ, clang 20 optimized, fastest of 5 (`tools/bench/collect.py pci_bench`):

| Benchmark | ns/op |
|---|---|
| enumerate bus 0 (4 functions) | 77 |
