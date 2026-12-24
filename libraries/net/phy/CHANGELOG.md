# Changelog: phy

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased

- The simulated MDIO bus is public: `<vtr/phy/testing/sim_mdio.hpp>`, for tests of programs
  that use this library. It was sim_phy.hpp, among this library's own tests.
- `link_follower<Phy>` (`link_follower.hpp`, decision 0240): follows the link of a
  `c22_phy` or `c45_phy` for as long as a program runs, with `wait_for_link`.
- `describe(error)`.
- Fixed: `c45_phy::status` and `restart_autoneg` before `identify` knew of the PHY's first
  part only, and could call a link up that the other parts had not finished. They identify
  the PHY themselves the first time.
- Fixed: after `start_autoneg` or `restart_autoneg`, `status` and `link_changed` could still
  report the link from before, until the PHY had begun the new negotiation. They look at the
  restart bit, which the PHY clears then, and the link is down until it has. The simulated bus
  can hold a restart back (`an_waits`, `an_hangs`).
- `phy` depends on `time`, which is header-only.
- A usage guide, `USAGE.md`, with five tested examples (`phy_link`, `phy_bus`,
  `phy_follow`, `phy_task`, `phy_ten_gig`) in place of `phy_example`.
- Fixed: a PHY that is gone (all ones on the bus) read as a link of the highest mode, and
  `start_autoneg`, `force`, `set_loopback` and `reset` succeeded or waited there. Every
  operation but the raw `read` and `write` now answers `absent`.
- Known hazards (README):
  - A PHY that lost its power has lost its settings.
  - A failed read can swallow a drop.
  - A clause 45 speed is only as good as one register.
  - A board may need more.
- README: `link_status` is 12 bytes, not 8; `c22_phy` leaves an address out of range to the
  bus.
- `phy.hpp` keeps the declarations and their contracts; the bodies of the resolution
  functions, `find_c22` and the PHYs' member functions moved, unchanged, into
  `detail/phy_impl.hpp`, which it includes. No change in behaviour or API.
- README: the `Names:` line.

## 0.1.0

- Review fixes (`plan/reviews/2026-12-12-p13b-gem-phy.md`): `poll_backoff` for a
  composition's link polls (P13BG-12); tests for the clause 45 latched drop and return,
  power-down and isolate cleared by `start_autoneg`, and no pause on half duplex
  (P13BG-13 to 15).
- First version (phase 13b, decision 0066): the MDIO bus concepts, clause 45 over clause
  22, `c22_phy` and `c45_phy` (identify, reset, auto-negotiation, forced modes, loopback,
  status, `link_changed`), the Annex 28B resolution and pause tables.
