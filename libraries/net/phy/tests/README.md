# phy's tests

`phy_test.cpp`, against `<vtr/phy/testing/sim_mdio.hpp>`:

- identification and absence, the scan, reset and the bounded stuck reset;
- advertisement (all modes, a subset, none), the Annex 28B.3 priority at each step of its
  order (1000 full and half, 100BASE-TX full, T4, TX half, 10 full and half), the pause
  table's every row, no common mode, negotiation not complete, no pause on a half-duplex
  link;
- a flap between two polls, a stale latched drop, forced modes and the reserved speed,
  loopback, QEMU's GEM PHY, a PHY strapped powered down and isolated linking after
  `start_autoneg`;
- a restart of negotiation that the PHY begins at each access of `status` in turn, after
  which the link before it is not reported, for both kinds of PHY;
- a bus failure at every access of every operation, and `poll_backoff`;
- a PHY that is gone before or during every operation, at each access, and one that comes
  back (mutations: `mutations.json`);
- clause 45 over clause 22, and the clause 45 driver's identity, status, latched drops (a
  drop that stays, and a drop and return between two polls), speeds, reset, loopback and
  failures.

`phy_follower_test.cpp`: `link_follower` over both kinds of PHY: the start and what it
offers, a cable pulled, a cable out between two polls, a bus that hangs, a PHY gone, late or
unable to negotiate, `wait_for_link` and its limit, and the texts of `describe`
(mutations: `mutations.json`).

Mutations killed (`tools/mutate.py`, test `phy_test`): BMSR read once in `status`, the
latched drop not reported by `link_changed`, 1000BASE-T full resolved from the partner
alone, auto-negotiation complete not required, the reserved forced speed taken as a link,
a stuck reset reported as done, 10BASE-T half offered when half duplex was not asked, the
OUI decoded one bit off, clause 45 over 22 without the data function. Two equivalent
mutants survive: 100BASE-T4 and 100BASE-TX half swapped in the priority (both resolve to
100 Mb/s half duplex), and table 28B-3's second row without `!local PAUSE` (the first row
takes every case where both sides have PAUSE).
