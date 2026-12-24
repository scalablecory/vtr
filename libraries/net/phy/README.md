# phy

Status: experimental (0.1.0). Decision 0066.

Names: target `vtr::phy`, include `<vtr/phy/...>`, namespace `vtr::phy`.

Generic Ethernet PHY drivers over MDIO: what a MAC driver or a composition needs to bring
a link up and follow it (identify, reset, negotiate, read speed, duplex and pause), from
the standard IEEE 802.3 registers alone. Portable and header-only: a PHY driver is generic
over an MDIO bus concept, which the MAC's driver provides (`hal/cadence` `gem_mdio`). It
is not a vendor PHY library: no vendor registers, cable tests, PHY interrupts or EEE.
[USAGE.md](USAGE.md) shows it in use.

- Clause 22 PHYs (10, 100, 1000BASE-T): identify, bounded reset, advertisement and
  restart of auto-negotiation, forced 10/100, loopback, link status.
- The negotiated mode resolved by the priority of Annex 28B.3, pause by table 28B-3.
- `link_changed()`: a drop since the last poll reported even when the link is back.
- Clause 45 PHYs: identify by the devices in package, status from the PMA/PMD, PCS and
  AN MMDs, speed from PMA/PMD control 1, reset, loopback, restart of negotiation.
- Clause 45 registers over a clause 22 bus (registers 13 and 14, 22.2.4.3.11).
- Every bus failure reported as an error, never read as a state.
- `poll_backoff`: the interval between a composition's link polls, doubled (to a cap)
  while the bus fails, so a stuck MDIO port is not waited on every second.

API: `vtr/phy/mdio.hpp` (`mdio_bus`, `mdio45_bus`, `mmd_over_c22<B>`, `mdio_error`),
`vtr/phy/phy.hpp` (`c22_phy<B>`, `c45_phy<B>`, `find_c22`, `link_status`, `phy_id`,
`resolve_autoneg`, `resolve_pause`, `poll_backoff`, the `c22::` and `c45::` register
constants).

Untrusted input: the PHY's registers (a device may answer anything), fuzzed by `phy_registers_fuzz`.
Footprint gate: `phy_footprint`.

## Files
- `include/vtr/phy/mdio.hpp`: the MDIO bus concepts, the MMD numbers, clause 45 over
  clause 22.
- `include/vtr/phy/phy.hpp`: the register constants, identification, the resolution
  tables, `c22_phy`, `c45_phy`, `find_c22`, declared with their contracts.
- `include/vtr/phy/detail/phy_impl.hpp`: the bodies of `resolve_autoneg`, `c45_speed`,
  `find_c22` and the two PHYs' member functions.
- `tests/sim_phy.hpp`: a register model of clause 22 and 45 PHYs on one bus (latched
  link, negotiation against a partner, reset, MMD indirect access, QEMU's GEM PHY
  behaviour, bus failures); the cadence tests use it too.

## Ownership, cancellation, allocation
A PHY driver holds a bus reference, an address and the last link state reported
(`sizeof(c22_phy<B>)` is 24 on a 64-bit machine, 12 of them the `link_status`). Nothing
allocates; nothing suspends: every call is a bounded sequence of bus accesses, so there
is nothing to cancel.

### Errors
Every operation is `noexcept` and returns a `std::expected`: `bus` when an access failed
(the bus's own `mdio_error` is not passed on), `absent` (from `identify` and `find_c22`
alone), `reset_timeout`, `unsupported`.
They are values because a caller that polls a link goes on after each of them. After an
error in `start_autoneg` or `force`, some of the PHY's registers may be written and others
not: call it again. A bus whose `read` or `write` throws ends the program.

## Limits and frames
- `reset_polls` (100000): reads of the reset bit before a reset is reported as
  `reset_timeout`.
- Addresses 0 to 31, clause 22 registers 0 to 31. `mmd_over_c22` answers `bad_frame` to
  others without a bus access; the PHY classes pass them on, and the bus refuses them.
- No coroutine frames.

## Known hazards
- **A vanished PHY reads as a link.** A PHY that never answers is a bus failure only if
  the bus says so; a bus that returns all ones for an absent PHY reads as `absent` from
  `identify`, but `status` of a vanished PHY reads 0xffff as "every bit set".
  `link_changed` then reports what the bits say (a link of the highest common mode); the
  fuzz target checks only that the state is consistent. `start_autoneg`, `force` and
  `set_loopback` succeed there too. A composition that must notice a vanished PHY calls
  `identify` before and after it reads the link.
- **A PHY that lost its power has lost its settings.** It comes back with its defaults,
  and nothing here notices: call `start_autoneg` again after an `absent`.
- **A failed read can swallow a drop.** The PHY forgets a drop once it is read. If that
  read's answer is lost between the PHY and the caller (the MAC's port timed out, say),
  `link_changed` never reports it.
- **A clause 45 PHY needs `identify` first.** `c45_phy` learns there which MMDs the PHY
  has. Before it, `status` asks the PMA/PMD alone, not the PCS or the negotiation, and
  `restart_autoneg` is `unsupported`.
- **A clause 45 speed is only as good as one register.** `c45_phy` reports what PMA/PMD
  control 1 says. Whether a multi-gigabit PHY puts the speed it negotiated there has been
  tried on none.
- **A board may need more.** Real PHYs take seconds to negotiate, and some need vendor
  setup (RGMII delays, strap overrides) before the standard registers mean anything.

## Not supported
- Vendor registers, PHY interrupts, cable diagnostics, EEE, master/slave preference,
  1000BASE-X and SGMII in-band status, half-duplex 1000 forced (802.3 forbids forcing
  1000BASE-T), next pages, clause 45 vendor MMDs.

## Verification
`tests/phy_test.cpp` against the register model `tests/sim_phy.hpp`: both drivers'
identification, reset, negotiation, forced modes, loopback, status and latched drops, the
priority and pause tables row by row, and a bus failure at every access of every
operation. The `cadence` tests drive these drivers over the GEM's MDIO port, and
`kernel_validate_zcu102_qemu` prints QEMU's PHY ID through them. The cases and the
mutations tried are in `tests/README.md`. No physical PHY has been tried.

## Benchmarks
`benchmarks/phy_bench.cpp` (a status poll and a `link_changed` poll over the model). Not
yet measured: the machine was shared while this landed (load average near 40).
