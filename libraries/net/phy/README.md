# phy

Status: experimental (0.1.0). Decision 0066.

Names: target `vtr::phy`, include `<vtr/phy/...>`, namespace `vtr::phy`.

Generic Ethernet PHY drivers over MDIO: what a MAC driver or a composition needs to bring
a link up and follow it (identify, reset, negotiate, read speed, duplex and pause), from
the standard IEEE 802.3 registers alone. Portable and header-only: a PHY driver is generic
over an MDIO bus concept, which the MAC's driver provides (`hal/cadence` `gem_mdio`). It
is not a vendor PHY library: no vendor registers, cable tests, PHY interrupts or EEE.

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

```cpp
auto bus = gem.mdio();                   // any type with read(phy, reg) and write(phy, reg, v)
auto addr = phy::find_c22(bus);          // first PHY on the bus
phy::c22_phy p(bus, *addr);
p.start_autoneg();
if (auto s = p.link_changed(); s && *s)  // poll: a changed link, or nullopt
  gem.set_link(**s);
```

Example: `examples/phy_example.cpp` (a PHY on a simulated bus, negotiated, a cable pulled).

Untrusted input: the PHY's registers (a device may answer anything); fuzzed by
`phy_registers_fuzz`.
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
(`sizeof(c22_phy<B>)` is a pointer, a byte and a `link_status` of 8 bytes). Nothing
allocates; nothing suspends: every call is a bounded sequence of bus accesses, so there
is nothing to cancel.

## Limits and frames
- `reset_polls` (100000): reads of the reset bit before a reset is reported as
  `reset_timeout`.
- Addresses 0 to 31, clause 22 registers 0 to 31; out of range is `bad_frame` without a
  bus access.
- No coroutine frames.

## Known hazards
- A PHY that never answers is a bus failure only if the bus says so; a bus that returns
  all ones for an absent PHY reads as `absent` from `identify`, but `status` of a vanished
  PHY reads 0xffff as "every bit set". `link_changed` then reports what the bits say (a
  link of the highest common mode); the fuzz target checks only that the state is
  consistent. A composition that must notice a vanished PHY calls `identify` again.
- Real PHYs take seconds to negotiate and some need vendor setup (RGMII delays, strap
  overrides) before the standard registers mean anything: phase 15.

## Not supported
- Vendor registers, PHY interrupts, cable diagnostics, EEE, master/slave preference,
  1000BASE-X and SGMII in-band status, half-duplex 1000 forced (802.3 forbids forcing
  1000BASE-T), next pages, clause 45 vendor MMDs.

## Verification
`tests/phy_test.cpp` against `tests/sim_phy.hpp`: identification and absence, the scan,
reset and the bounded stuck reset, advertisement (all modes, a subset, none), the Annex
28B.3 priority at each step of its order (1000 full and half, 100BASE-TX full, T4, TX
half, 10 full and half), the pause table's every row, no common mode,
negotiation not complete, a flap between two polls, a stale latched drop, forced modes
and the reserved speed, loopback, QEMU's GEM PHY, a bus failure at every access of every
operation, clause 45 over clause 22, and the clause 45 driver's identity, status, latched
drops (a drop that stays, and a drop and return between two polls), speeds, reset,
loopback and failures; a PHY strapped powered down and isolated linking after
`start_autoneg`, no pause on a half-duplex link, and `poll_backoff`. The cadence tests drive these drivers over
the GEM's MDIO port, and `kernel_validate_zcu102_qemu` prints QEMU's PHY ID through them.
Mutations killed (`tools/mutate.py`, test `phy_test`): BMSR read once in `status`, the
latched drop not reported by `link_changed`, 1000BASE-T full resolved from the partner
alone, auto-negotiation complete not required, the reserved forced speed taken as a link,
a stuck reset reported as done, 10BASE-T half offered when half duplex was not asked, the
OUI decoded one bit off, clause 45 over 22 without the data function. Two equivalent
mutants survive: 100BASE-T4 and 100BASE-TX half swapped in the priority (both resolve to
100 Mb/s half duplex), and table 28B-3's second row without `!local PAUSE` (the first row
takes every case where both sides have PAUSE).

## Benchmarks
`benchmarks/phy_bench.cpp` (a status poll and a `link_changed` poll over the model). Not
yet measured: the machine was shared while this landed (load average near 40).
