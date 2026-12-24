# phy

Status: experimental (0.1.0). Decisions 0066, 0240.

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
- `link_follower<Phy>`: the whole life of a link, for either kind of PHY: started, asked
  once a second, reported when it changes, asked less often while the bus fails
  (`poll_backoff`), and started again after the PHY was gone; `wait_for_link` for a program
  with nothing else to do.

API: `vtr/phy/link_follower.hpp` (`link_follower<Phy>`, `follow_options`), `vtr/phy/mdio.hpp` (`mdio_bus`, `mdio45_bus`, `mmd_over_c22<B>`, `mdio_error`),
`vtr/phy/phy.hpp` (`c22_phy<B>`, `c45_phy<B>`, `find_c22`, `link_status`, `phy_id`,
`resolve_autoneg`, `resolve_pause`, `poll_backoff`, the `c22::` and `c45::` register
constants).

Untrusted input: the PHY's registers (a device may answer anything), fuzzed by `phy_registers_fuzz`.
Footprint gate: `phy_footprint`.

## Files
- `include/vtr/phy/mdio.hpp`: the MDIO bus concepts, the MMD numbers, clause 45 over
  clause 22.
- `include/vtr/phy/phy.hpp`: the register constants, identification, the resolution
  tables, `c22_phy`, `c45_phy`, `find_c22`, declared with their contracts, and `error`
  with its `describe`.
- `include/vtr/phy/link_follower.hpp`: `link_follower`, over either PHY and the caller's
  clock.
- `include/vtr/phy/detail/phy_impl.hpp`: the bodies of `resolve_autoneg`, `c45_speed`,
  `find_c22` and the two PHYs' member functions.
- `include/vtr/phy/testing/sim_mdio.hpp`: for tests, not for images: a register model of
  clause 22 and 45 PHYs on one bus (latched link, negotiation against a partner, reset, MMD
  indirect access, QEMU's GEM PHY behaviour, bus failures).

## Ownership, cancellation, allocation
A PHY driver holds a bus reference, an address and the last link state reported
(`sizeof(c22_phy<B>)` is 24 on a 64-bit machine, 12 of them the `link_status`). Nothing
allocates; nothing suspends: every call is a bounded sequence of bus accesses, so there
is nothing to cancel. A `link_follower` holds a copy of its PHY driver (72 bytes in all
around a `c22_phy`). Its `wait_for_link` sleeps in the caller's clock and ends at its limit.

### Errors
Every operation is `noexcept` and returns a `std::expected`: `bus` when an access failed
(the bus's own `mdio_error` is not passed on), `absent` when no PHY answers (from every
operation but the raw `read` and `write`), `reset_timeout`, `unsupported`.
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
- **A PHY that lost its power has lost its settings.** It comes back with its defaults:
  call `start_autoneg` again after an `absent`, as `link_follower` does. An outage between
  two calls is not noticed.
- **A failed read can swallow a drop.** The PHY forgets a drop once it is read. If that
  read's answer is lost between the PHY and the caller (the MAC's port timed out, say),
  `link_changed` never reports it.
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
`tests/phy_test.cpp` (36 cases) against the register model `testing/sim_mdio.hpp`: both
drivers' identification, reset, negotiation, forced modes, loopback, status and latched
drops, the priority and pause tables row by row, and a bus failure, or the PHY's
disappearance, at every access of every operation. `tests/phy_follower_test.cpp` (16 cases)
takes a `link_follower` through each thing that a link, a bus and a PHY can do. The
mutations of both are in `tests/mutations.json`. The `cadence` tests drive these drivers
over the GEM's MDIO port, and `kernel_validate_zcu102_qemu` prints QEMU's PHY ID through
them. The cases and the mutations tried are in `tests/README.md`. No physical PHY has been
tried.

## Benchmarks
`benchmarks/phy_bench.cpp` (a status poll and a `link_changed` poll over the model). Not
yet measured: the machine was shared while this landed (load average near 40).
