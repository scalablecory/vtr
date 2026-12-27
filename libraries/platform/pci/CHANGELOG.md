# Changelog: pci

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased

- `host::bridge()` and `host::mapper()`, for a driver whose registers lie in several BARs
  (decision 0265).
  Usage guide unchanged: only a driver calls them.
- What a function is, in words (decision 0250): `pci::kind` with the usual names,
  `device::kind`, `is`, `bridge`, `msi` and `msix`, and `describe` for a kind, an
  `interrupt_kind` and a `reset_state`. A kind is a match for `host::first` and `all`.
- `vtr/pci/reset.hpp`: `reset_below` saves what is behind a port, resets it and writes it
  back, whoever had set it up; `subtree_reset` and `saved_functions` are its parts, and
  `port_above` finds the port. `reset_state` has two values more, `no_port` and `no_room`.
  New hazards: "`reset_below` resets all that is behind the port",
  "After `reset_below` an MSI-X table is empty" and
  "What did not answer before a reset is not restored by it".
- `topology_view` over a span of the caller's nodes; `enumerate` from a given first bus.
- `register_window::most` left out means all of the BAR. Before, it meant no registers.
- `sim_config`: a reset goes back to the registers before the program's first write, where
  nobody called `snapshot()`; `access()` gives a copyable reference for a `host`.
- `vtr/pci/host.hpp` (decision 0246): `host`, a machine's PCI as one object. `all` and
  `first` find functions, `open` gives a driver its registers or throws an `open_error` in
  words, `send_interrupts` takes MSI-X or MSI. New hazard:
  "A card that was pulled out gets two BARs back at most".
  Usage guide unchanged: the guides of the drivers show it.
- `vtr/pci/testing/sim_slots.hpp`: the slots of a simulated PC, for the models of cards, and
  `vtr/pci/testing/sim_pc.hpp`, the PC around them.
- `USAGE.md`, the usage guide, with four examples in the place of the old one, and the
  common sections in the README, which names a hazard more:
  "A reset's `done` speaks for device 0 of the secondary bus".
- `subtree_restore` (a stepper) and `restore_subtree` (blocking): after a secondary bus
  reset they program everything below the bridge a level at a time and wait for each
  level, so that a slow device behind a switch gets its addresses; what never answers is
  counted.
- Breaking: `topology_view::restore` returns how many functions did not answer, and does
  not write to those. Before, a device behind a switch that was not ready lost its
  addresses with no sign.
- Fixed: `secondary_reset` was `done` with a device whose vendor ID reads 0, which the
  scans take for absent; it now waits, and times out.
- `enable_error_reporting` is false for a root port or event collector without AER, which
  cannot raise an interrupt for an error; what else it turns on is on.
- Fixed: `assign` turned on memory (or I/O) decoding in a bridge whose own BAR of that
  kind had no address, which then answered at the BAR's old value. Its windows of that
  kind now stay closed, and what is below is counted as unassigned. Hazard: the README's
  "One function can leave its siblings without addresses".
- `topology.hpp` keeps the declarations and their contracts; the bodies moved to
  `detail/topology_impl.hpp`, which it includes. No change in behaviour or API.
- The read-only `enumerate` passes over a function whose vendor ID reads zero or 0001 (a
  retry), as `assign` does. `mask_msi` on a capability above 0xef no longer wraps into
  the header (it could write the command register). `max_capabilities`: the bound for a
  caller that walks every match of `find_capability`.
- `pci_config_fuzz`: its configuration space keeps the status bits, so the capability
  walks run after a BAR was sized (the sizing cleared the capability-list bit); it also
  masks an MSI vector and checks the header is left alone.
- Enumeration with assignment (decision 0090): `pci::assign` numbers buses through
  bridges and root ports, sizes and places BARs and bridge windows from `resources`
  (`resources_of(host_bridge, ...)`) and programs them, into a fixed-capacity
  `topology<N>` that answers `find`, `intx` (the swizzle), `program` and `restore`.
- `pcie.hpp`: the PCI Express capability and link state (`read_link`), error reporting
  (`read_errors`, `clear_errors`, `enable_error_reporting`, AER), and the secondary bus
  reset (`secondary_reset` stepper, `reset_secondary_bus`) with bounded waits.
- `device`: extended capability walk, MSI (`read_msi`, `enable_msi`, `disable_msi`,
  `mask_msi`), `msix_info::table_fits`, `bar_count` (bridges' two BARs are sized),
  `write16` with the other half's write-1-to-clear bits. Offsets are `unsigned`; past
  4 KiB they read all ones and write nothing.
- Breaking: `enable_msix(m, true)` also sets INTx Disable. BAR sizes are the mask's
  lowest set bit (a mask with holes no longer gives a size that is not a power of two);
  a 64-bit BAR in the last slot reads as 32-bit. `host_bridge::add` takes the window's
  kind; `to_phys` uses memory windows only, `io_to_phys` the I/O ones.
- `vtr/pci/testing/sim_config.hpp`: a simulated configuration space (write masks,
  write-1-to-clear, routing by programmed bus numbers, secondary bus reset with retries,
  link state, a clock) for host tests and simulated devices.
- `pci_topology_fuzz` with an assignment oracle; corpus `fuzz/topology_corpus/`.
- Known hazards (README): `assign` reprograms everything;
  a BAR that did not fit has no address but still decodes if enabled;
  `reset_secondary_bus` blocks.
- Breaking (decision 0039): `bar::base` is a `bus_addr`. `host_bridge` holds up to four
  bus-to-physical memory windows and translates a BAR range through them, or refuses it;
  `host_bridge::identity()` is a PC's. Depends on `core`.
- `ecam_access`: configuration through a mapped ECAM window (the Arm platforms'),
  bounded to the window's buses; outside it reads all ones.

## 0.4.0 (2026-12-09, milestone M2)

- Preview: meets the [M2 definition](../../../plan/milestones.md#m2-definition); the M1c definition still holds. Moved to `libraries/platform/` (decision 0024).
- Known hazards (README): BAR sizing briefly disables decoding.

## 0.3.0 (2026-12-08, milestone M1c)

- Preview: meets the [M1c definition](../../../plan/milestones.md#m1c-definition) (M1, hardened). No interface changes; phase 6c added tests and documented limits and hazards.

## 0.2.0 (2026-12-07, milestone M1b)

- Preview: meets the M1b release criteria ([milestones](../../../plan/milestones.md#m1b-definition)): standalone build, tests on GCC, Clang and ASan, example, benchmark, README, footprint gate, fuzz target.
- Scan each bus once; fuzz target, one-hour campaign.

## 0.1.0 (2026-12-06, milestone M1)

- First version, on the M1 path.
