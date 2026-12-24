// The generic PHY drivers against the simulated MDIO bus (sim_mdio.hpp): identification and
// scanning, reset (and a reset that never ends), auto-negotiation's advertisement and its
// resolution (Annex 28B.3 priority, table 28B-3 pause), forced modes, loopback, the
// latched-low link bit, bus failures at every access, the MMD indirect registers, and
// clause 45 PHYs.
#include <vtr/phy/testing/sim_mdio.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using phy::testing::sim_mdio;

namespace {
constexpr std::uint8_t qemu_addr = 23; // the address QEMU's xlnx-zynqmp gives its GEM PHYs

sim_mdio with_c22(std::uint8_t a = qemu_addr) {
  sim_mdio b;
  b.add_c22(a);
  return b;
}
} // namespace

// --- identification ---------------------------------------------------------------------

TEST_CASE("identify decodes the OUI, model and revision of registers 2 and 3") {
  auto b = with_c22();
  phy::c22_phy p(b, qemu_addr);
  const auto id = p.identify();
  REQUIRE(id.has_value());
  CHECK_EQ(id->raw, 0x01410cc2u);
  CHECK_EQ(id->oui, 0x005043u); // Marvell
  CHECK_EQ(id->model, 0x0cu);
  CHECK_EQ(id->revision, 2u);
}

TEST_CASE("an address with no PHY is absent, all ones or all zeros") {
  auto b = with_c22();
  phy::c22_phy p(b, 5);
  CHECK(p.identify().error() == phy::error::absent);
  CHECK(phy::id_absent(0, 0));
  CHECK(phy::id_absent(0xffff, 0xffff));
  CHECK(!phy::id_absent(0xffff, 0));
}

TEST_CASE("find_c22 returns the first PHY from the address given") {
  sim_mdio b;
  b.add_c22(3);
  b.add_c22(23);
  CHECK_EQ(*phy::find_c22(b), 3u);
  CHECK_EQ(*phy::find_c22(b, 4), 23u);
  CHECK(phy::find_c22(b, 24).error() == phy::error::absent);
  sim_mdio none;
  CHECK(phy::find_c22(none).error() == phy::error::absent);
  sim_mdio broken = with_c22();
  broken.fail_from = 0;
  CHECK(phy::find_c22(broken).error() == phy::error::bus);
}

// --- reset --------------------------------------------------------------------------------

TEST_CASE("reset sets BMCR.RESET, waits for it to clear and restores the defaults") {
  auto b = with_c22();
  phy::c22_phy p(b, qemu_addr);
  REQUIRE(p.write(phy::c22::anar, 0x0021).has_value());
  REQUIRE(p.reset().has_value());
  CHECK_EQ(b.c22p[qemu_addr].resets, 2u); // add_c22's power-on, and this
  CHECK_EQ(*p.read(phy::c22::anar), 0x01e1u);
}

TEST_CASE("a reset that never clears times out after a bounded number of reads") {
  auto b = with_c22();
  b.c22p[qemu_addr].reset_sticks = true;
  phy::c22_phy p(b, qemu_addr);
  CHECK(p.reset().error() == phy::error::reset_timeout);
  // Bounded: a read (is a PHY there?), the write and reset_polls reads; the read after them
  // would fail the bus.
  sim_mdio c = with_c22();
  c.c22p[qemu_addr].reset_sticks = true;
  c.fail_from = static_cast<long>(phy::reset_polls) + 2;
  phy::c22_phy q(c, qemu_addr);
  CHECK(q.reset().error() == phy::error::reset_timeout);
}

// --- auto-negotiation ---------------------------------------------------------------------

TEST_CASE("start_autoneg advertises every mode the PHY has and restarts negotiation") {
  auto b = with_c22();
  b.c22p[qemu_addr].regs[phy::c22::anar] = phy::c22::an_selector_8023;
  b.c22p[qemu_addr].regs[phy::c22::ctrl1000] = 0x1000; // a master/slave bit, kept
  phy::c22_phy p(b, qemu_addr);
  REQUIRE(p.start_autoneg().has_value());
  CHECK_EQ(*p.read(phy::c22::anar), 0x01e1u);
  CHECK_EQ(*p.read(phy::c22::ctrl1000), 0x1000u | phy::c22::ctrl1000_fd | phy::c22::ctrl1000_hd);
  CHECK_EQ(b.c22p[qemu_addr].an_restarts, 1u);
  CHECK(*p.read(phy::c22::bmcr) & phy::c22::bmcr_an_enable);
}

TEST_CASE("start_autoneg offers only what the caller asks for and the PHY has") {
  auto b = with_c22();
  auto& m = b.c22p[qemu_addr];
  m.bmsr_caps = phy::c22::bmsr_100x_fd | phy::c22::bmsr_10_fd | phy::c22::bmsr_an_ability; // no gig
  b.add_c22(qemu_addr); // reset with those capabilities
  m.regs[phy::c22::ctrl1000] = 0;
  phy::c22_phy p(b, qemu_addr);
  phy::advertisement a;
  a.mbps10 = false;
  a.pause = true;
  a.asym_pause = true;
  REQUIRE(p.start_autoneg(a).has_value());
  CHECK_EQ(*p.read(phy::c22::anar), phy::c22::an_selector_8023 | phy::c22::an_100tx_fd |
                                        phy::c22::an_pause | phy::c22::an_asym_pause);
  CHECK_EQ(*p.read(phy::c22::ctrl1000), 0u); // no extended status: never written
  phy::advertisement half_only;
  half_only.mbps10 = half_only.mbps1000 = false;
  half_only.half_duplex = false;
  half_only.mbps100 = false;
  CHECK(p.start_autoneg(half_only).error() == phy::error::unsupported); // nothing in common
  // Full duplex only, on a PHY with every mode: no half-duplex mode offered.
  auto c = with_c22();
  phy::c22_phy q(c, qemu_addr);
  phy::advertisement fd;
  fd.half_duplex = false;
  REQUIRE(q.start_autoneg(fd).has_value());
  CHECK_EQ(*q.read(phy::c22::anar),
           phy::c22::an_selector_8023 | phy::c22::an_100tx_fd | phy::c22::an_10_fd);
  CHECK_EQ(*q.read(phy::c22::ctrl1000) & (phy::c22::ctrl1000_fd | phy::c22::ctrl1000_hd),
           phy::c22::ctrl1000_fd);
}

TEST_CASE("a PHY without auto-negotiation ability refuses start_autoneg") {
  auto b = with_c22();
  b.c22p[qemu_addr].bmsr_caps = phy::c22::bmsr_100x_fd;
  b.add_c22(qemu_addr);
  phy::c22_phy p(b, qemu_addr);
  CHECK(p.start_autoneg().error() == phy::error::unsupported);
}

TEST_CASE("status resolves 1000BASE-T full duplex when both sides have it") {
  auto b = with_c22();
  phy::c22_phy p(b, qemu_addr);
  REQUIRE(p.start_autoneg().has_value());
  const auto s = p.status();
  REQUIRE(s.has_value());
  CHECK(s->up);
  CHECK_EQ(s->mbps, 1000u);
  CHECK(s->full_duplex);
  CHECK(s->autoneg);
}

TEST_CASE("status resolves the highest common mode by Annex 28B.3") {
  struct row {
    std::uint16_t lp;
    bool gig_fd, gig_hd;
    std::uint32_t mbps;
    bool fd;
  };
  const row rows[] = {
      {phy::c22::an_100tx_fd | phy::c22::an_10_fd, false, true, 1000, false}, // 1000 HD wins
      {phy::c22::an_100tx_fd | phy::c22::an_100tx_hd, false, false, 100, true},
      {phy::c22::an_100tx_hd | phy::c22::an_10_fd, false, false, 100, false},
      {phy::c22::an_10_fd | phy::c22::an_10_hd, false, false, 10, true},
      {phy::c22::an_10_hd, false, false, 10, false},
  };
  for (const row& r : rows) {
    auto b = with_c22();
    b.c22p[qemu_addr].lp = {r.lp, r.gig_fd, r.gig_hd, false, false};
    phy::c22_phy p(b, qemu_addr);
    REQUIRE(p.start_autoneg().has_value());
    const auto s = p.status();
    REQUIRE(s.has_value());
    CHECK(s->up);
    CHECK_EQ(s->mbps, r.mbps);
    CHECK_EQ(s->full_duplex, r.fd);
  }
  // 100BASE-T4 ranks between 100BASE-TX full and half.
  phy::link_status s;
  CHECK(phy::resolve_autoneg(s, 0x03e1, phy::c22::an_100t4 | phy::c22::an_100tx_hd, 0, 0));
  CHECK_EQ(s.mbps, 100u);
  // 1000BASE-T full needs our advertisement too, not only the partner's.
  phy::link_status g;
  CHECK(phy::resolve_autoneg(g, 0x01e1, 0x01e1, phy::c22::ctrl1000_hd,
                             phy::c22::stat1000_lp_fd | phy::c22::stat1000_lp_hd));
  CHECK_EQ(g.mbps, 1000u);
  CHECK(!g.full_duplex);
}

TEST_CASE("no common mode, or negotiation not complete, is link down") {
  auto b = with_c22();
  b.c22p[qemu_addr].lp = {phy::c22::an_100t4, false, false, false, false};
  phy::c22_phy p(b, qemu_addr);
  phy::advertisement a;
  a.half_duplex = false;
  REQUIRE(p.start_autoneg(a).has_value());
  auto s = p.status();
  REQUIRE(s.has_value());
  CHECK(!s->up);
  CHECK_EQ(s->mbps, 0u);
  // Cable in but negotiation never ran: down although BMSR's link bit is set.
  auto c = with_c22();
  c.c22p[qemu_addr].an_done = false;
  c.c22p[qemu_addr].regs[phy::c22::bmsr] &= static_cast<std::uint16_t>(~phy::c22::bmsr_an_complete);
  c.c22p[qemu_addr].link_latch = true;
  c.c22p[qemu_addr].qemu_gem = false;
  phy::c22_phy q(c, qemu_addr);
  CHECK(!q.status()->up);
  // Negotiation restarted (the partner's abilities still in ANLPAR from the last one) and
  // not complete, the link bit still set: down, whatever the stale registers resolve to.
  auto d = with_c22();
  phy::c22_phy r(d, qemu_addr);
  REQUIRE(r.start_autoneg().has_value());
  REQUIRE(r.status()->up);
  d.c22p[qemu_addr].regs[phy::c22::bmsr] &= static_cast<std::uint16_t>(~phy::c22::bmsr_an_complete);
  const auto t = r.status();
  REQUIRE(t.has_value());
  CHECK(!t->up);
  CHECK(*t == phy::link_status{});
}

TEST_CASE("the link before a restart of negotiation is never reported after it") {
  // The PHY begins the new negotiation at each access of status() in turn, and it does not end.
  for (unsigned waits = 0; waits <= 12; ++waits) {
    auto b = with_c22();
    phy::c22_phy p(b, qemu_addr);
    REQUIRE(p.start_autoneg().has_value());
    REQUIRE(p.status()->up);
    b.c22p[qemu_addr].an_hangs = true;
    b.c22p[qemu_addr].an_waits = waits;
    REQUIRE(p.start_autoneg().has_value());
    CHECK_EQ(b.c22p[qemu_addr].an_pending, waits);
    CHECK(*p.status() == phy::link_status{});

    sim_mdio c;
    c.add_c45(2);
    phy::c45_phy q(c, 2);
    REQUIRE(q.restart_autoneg().has_value());
    REQUIRE(q.status()->up);
    c.c45p[2].an_hangs = true;
    c.c45p[2].an_waits = waits;
    REQUIRE(q.restart_autoneg().has_value());
    CHECK_EQ(c.c45p[2].an_pending, waits);
    CHECK(*q.status() == phy::link_status{});
  }
}

TEST_CASE("pause is resolved by table 28B-3 for full duplex links") {
  struct row {
    bool lp, la, rp, ra, tx, rx;
  };
  const row rows[] = {
      {true, false, true, false, true, true},   {true, true, true, true, true, true},
      {false, true, true, true, true, false},   {true, true, false, true, false, true},
      {false, true, false, true, false, false}, {true, false, false, true, false, false},
      {false, false, true, true, false, false},
  };
  for (const row& r : rows) {
    phy::link_status s;
    phy::resolve_pause(s, r.lp, r.la, r.rp, r.ra);
    CHECK_EQ(s.tx_pause, r.tx);
    CHECK_EQ(s.rx_pause, r.rx);
  }
  // Through the PHY: both sides symmetric.
  auto b = with_c22();
  b.c22p[qemu_addr].lp.pause = true;
  phy::c22_phy p(b, qemu_addr);
  phy::advertisement a;
  a.pause = true;
  REQUIRE(p.start_autoneg(a).has_value());
  const auto s = p.status();
  CHECK(s->tx_pause && s->rx_pause);
}

// --- the latched link bit -----------------------------------------------------------------

TEST_CASE("a link drop between two polls is reported though the link is back") {
  auto b = with_c22();
  phy::c22_phy p(b, qemu_addr);
  REQUIRE(p.start_autoneg().has_value());
  auto c = p.link_changed();
  REQUIRE(c.has_value() && c->has_value());
  CHECK((*c)->up);
  CHECK(!p.link_changed()->has_value()); // unchanged
  b.set_cable(qemu_addr, false);
  b.set_cable(qemu_addr, true);
  b.c22p[qemu_addr].an_done = true; // the partner negotiated again, unseen
  b.c22p[qemu_addr].regs[phy::c22::bmsr] |= phy::c22::bmsr_an_complete;
  // The drop latched in BMSR is reported, then the return at the next poll.
  auto flap = p.link_changed();
  REQUIRE(flap.has_value() && flap->has_value());
  CHECK(!(*flap)->up);
  auto back = p.link_changed();
  REQUIRE(back.has_value() && back->has_value());
  CHECK((*back)->up);
  b.set_cable(qemu_addr, false);
  auto down = p.link_changed();
  REQUIRE(down.has_value() && down->has_value());
  CHECK(!(*down)->up);
}

TEST_CASE("status reads BMSR twice so a stale latched drop does not report down") {
  auto b = with_c22();
  phy::c22_phy p(b, qemu_addr);
  REQUIRE(p.start_autoneg().has_value());
  b.c22p[qemu_addr].link_latch = false; // a drop latched long ago
  CHECK(p.status()->up);
}

// --- forced modes and loopback ------------------------------------------------------------

TEST_CASE("force sets speed and duplex with negotiation off") {
  auto b = with_c22();
  b.c22p[qemu_addr].regs[phy::c22::bmcr] |= phy::c22::bmcr_loopback;
  phy::c22_phy p(b, qemu_addr);
  REQUIRE(p.force(100, true).has_value());
  CHECK_EQ(*p.read(phy::c22::bmcr),
           phy::c22::bmcr_speed_lsb | phy::c22::bmcr_full_duplex | phy::c22::bmcr_loopback);
  const auto s = p.status();
  CHECK(s->up && s->mbps == 100 && s->full_duplex && !s->autoneg);
  REQUIRE(p.force(10, false).has_value());
  CHECK_EQ(p.status()->mbps, 10u);
  CHECK(!p.status()->full_duplex);
  CHECK(p.force(1000, true).error() == phy::error::unsupported);
  CHECK(p.force(25, true).error() == phy::error::unsupported);
  b.c22p[qemu_addr].bmsr_caps = phy::c22::bmsr_100x_fd;
  b.add_c22(qemu_addr);
  CHECK(p.force(10, true).error() == phy::error::unsupported);
}

TEST_CASE("a forced reserved speed selection is not a link") {
  auto b = with_c22();
  b.c22p[qemu_addr].regs[phy::c22::bmcr] = phy::c22::bmcr_speed_lsb | phy::c22::bmcr_speed_msb;
  b.c22p[qemu_addr].link_latch = true;
  phy::c22_phy p(b, qemu_addr);
  CHECK(!p.status()->up);
}

TEST_CASE("loopback sets and clears BMCR.LOOPBACK and keeps the rest") {
  auto b = with_c22();
  phy::c22_phy p(b, qemu_addr);
  const std::uint16_t before = *p.read(phy::c22::bmcr);
  REQUIRE(p.set_loopback(true).has_value());
  CHECK_EQ(*p.read(phy::c22::bmcr), before | phy::c22::bmcr_loopback);
  REQUIRE(p.set_loopback(false).has_value());
  CHECK_EQ(*p.read(phy::c22::bmcr), before);
}

TEST_CASE("QEMU's GEM PHY: negotiation completes at once and BMCR forgets the enable") {
  auto b = with_c22();
  b.c22p[qemu_addr].qemu_gem = true;
  b.add_c22(qemu_addr);
  phy::c22_phy p(b, qemu_addr);
  REQUIRE(p.start_autoneg().has_value());
  CHECK(!(*p.read(phy::c22::bmcr) & phy::c22::bmcr_an_enable));
  const auto s = p.status();
  CHECK(s->up);
  CHECK_EQ(s->mbps, 1000u); // from BMCR's speed bits
  CHECK(s->full_duplex);
  b.set_cable(qemu_addr, false);
  CHECK(!p.status()->up);
}

// --- bus failures -------------------------------------------------------------------------

TEST_CASE("a bus failure at any access is reported as a bus error, never as a state") {
  for (long n = 0; n < 24; ++n) {
    auto b = with_c22();
    phy::c22_phy p(b, qemu_addr);
    b.fail_from = n;
    b.accesses = 0;
    const auto id = p.identify();
    const auto r = p.start_autoneg();
    const auto s = p.status();
    const auto f = p.force(100, true);
    const auto l = p.set_loopback(true);
    const auto c = p.link_changed();
    CHECK(id || id.error() == phy::error::bus);
    CHECK(r || r.error() == phy::error::bus);
    CHECK(s || s.error() == phy::error::bus);
    CHECK(f || f.error() == phy::error::bus);
    CHECK(l || l.error() == phy::error::bus);
    CHECK(c || c.error() == phy::error::bus);
    b.fail_from = n;
    b.accesses = 0;
    const auto rs = p.reset();
    CHECK(rs || rs.error() == phy::error::bus);
  }
}

// --- a PHY that is gone -------------------------------------------------------------------

namespace {
// Runs `call` on a PHY that leaves at each of the call's accesses in turn, made ready by
// `start` before. Every such call answers absent; only one whose last access is a write that
// is lost cannot know.
template <class Start, class Call>
void leaves_during(bool ends_in_a_write, Start start, Call call) {
  sim_mdio whole;
  auto p = start(whole);
  whole.accesses = 0;
  REQUIRE(call(p).has_value());
  const long told = whole.accesses - (ends_in_a_write ? 1 : 0);
  REQUIRE(told > 0);
  for (long n = 0; n < told; ++n) {
    sim_mdio b;
    auto q = start(b);
    b.accesses = 0;
    b.gone_from = n;
    const auto r = call(q);
    REQUIRE(!r.has_value());
    CHECK(r.error() == phy::error::absent);
  }
}
auto negotiated_c22(sim_mdio& b) {
  b.add_c22(qemu_addr);
  phy::c22_phy p(b, qemu_addr);
  REQUIRE(p.start_autoneg().has_value());
  (void)p.status(); // releases the latched link bit
  REQUIRE((*p.link_changed())->up);
  return p;
}
auto without_gigabit(sim_mdio& b) { // status() reads the partner's abilities last
  auto p = negotiated_c22(b);
  b.c22p[qemu_addr].regs[phy::c22::bmsr] &= static_cast<std::uint16_t>(~phy::c22::bmsr_estatus);
  return p;
}
auto linked_c45(sim_mdio& b) {
  b.add_c45(2);
  phy::c45_phy p(b, 2);
  REQUIRE(p.identify().has_value());
  REQUIRE((*p.link_changed())->up);
  return p;
}
} // namespace

TEST_CASE("a clause 22 PHY that leaves, at any access of any call, is absent") {
  leaves_during(false, negotiated_c22, [](auto& p) { return p.identify(); });
  leaves_during(false, negotiated_c22, [](auto& p) { return p.reset(); });
  leaves_during(true, negotiated_c22, [](auto& p) { return p.start_autoneg(); });
  leaves_during(true, negotiated_c22, [](auto& p) { return p.force(100, true); });
  leaves_during(true, negotiated_c22, [](auto& p) { return p.set_loopback(true); });
  leaves_during(false, negotiated_c22, [](auto& p) { return p.status(); });
  leaves_during(false, without_gigabit, [](auto& p) { return p.status(); });
  leaves_during(false, negotiated_c22, [](auto& p) { return p.link_changed(); });
}

TEST_CASE("a clause 45 PHY that leaves, at any access of any call, is absent") {
  leaves_during(false, linked_c45, [](auto& p) { return p.identify(); });
  leaves_during(false, linked_c45, [](auto& p) { return p.reset(); });
  leaves_during(true, linked_c45, [](auto& p) { return p.restart_autoneg(); });
  leaves_during(true, linked_c45, [](auto& p) { return p.set_loopback(true); });
  leaves_during(false, linked_c45, [](auto& p) { return p.status(); });
  leaves_during(false, linked_c45, [](auto& p) { return p.link_changed(); });
}

TEST_CASE("a reset where no PHY answers is absent after two reads, not after the wait") {
  sim_mdio b;
  phy::c22_phy p(b, 9);
  CHECK(p.reset().error() == phy::error::absent);
  CHECK_EQ(b.accesses, 2);
  b.accesses = 0;
  phy::c45_phy q(b, 9);
  CHECK(q.reset().error() == phy::error::absent);
  CHECK_EQ(b.accesses, 2);
}

TEST_CASE("a register of all ones from a PHY that is there keeps its meaning") {
  // The link partner fills ANLPAR: nothing says that it leaves a bit clear.
  sim_mdio b;
  auto p = without_gigabit(b);
  b.c22p[qemu_addr].regs[phy::c22::anlpar] = 0xffff;
  const auto s = p.status();
  REQUIRE(s.has_value());
  CHECK(s->up);
  // A bus that fails as the PHY is asked whether it is there.
  b.accesses = 0;
  b.fail_from = 5; // BMSR twice, BMCR, ANAR, ANLPAR, and then BMCR again
  const auto f = p.status();
  REQUIRE(!f.has_value());
  CHECK(f.error() == phy::error::bus);
}

TEST_CASE("a PHY that comes back is read as before, its last reported link kept meanwhile") {
  sim_mdio b;
  auto p = negotiated_c22(b);
  b.gone_from = 0;
  const auto gone = p.link_changed();
  REQUIRE(!gone.has_value());
  CHECK(gone.error() == phy::error::absent);
  b.gone_from = -1;
  const auto same = p.link_changed();
  REQUIRE(same.has_value());
  CHECK(!same->has_value());
  b.set_cable(qemu_addr, false);
  CHECK(!(*p.link_changed())->up);
}

// --- MMD access through clause 22 ---------------------------------------------------------

TEST_CASE("mmd_over_c22 reaches clause 45 registers through registers 13 and 14") {
  auto b = with_c22();
  phy::mmd_over_c22 m(b);
  REQUIRE(m.write45(qemu_addr, 7, 0x3c, 0x0006).has_value()); // EEE advertisement
  CHECK_EQ(*m.read45(qemu_addr, 7, 0x3c), 0x0006u);
  CHECK_EQ(*m.read45(qemu_addr, 3, 0x14), 0u);
  CHECK((b.c22p[qemu_addr].mmd[{7, 0x3c}] == 0x0006));
  CHECK(m.read45(qemu_addr, 32, 0).error() == phy::mdio_error::bad_frame);
  CHECK(m.write45(40, 1, 0, 0).error() == phy::mdio_error::bad_frame);
  b.fail_from = b.accesses = 0;
  CHECK(m.read45(qemu_addr, 7, 0x3c).error() == phy::mdio_error::timeout);
}

// --- clause 45 ----------------------------------------------------------------------------

TEST_CASE("c45 identify reads the devices in package and the PMA/PMD identifier") {
  sim_mdio b;
  b.add_c45(2);
  phy::c45_phy p(b, 2);
  const auto id = p.identify();
  REQUIRE(id.has_value());
  CHECK_EQ(id->devices, (1u << 1) | (1u << 3) | (1u << 7));
  CHECK_EQ(id->id.raw, 0x002b09abu);
  CHECK(p.has(phy::mmd::an));
  CHECK(!p.has(phy::mmd::phy_xs));
  phy::c45_phy q(b, 3);
  CHECK(q.identify().error() == phy::error::absent);
}

TEST_CASE("c45 status: PMA/PMD and PCS link and negotiation complete make the link") {
  sim_mdio b;
  b.add_c45(2);
  phy::c45_phy p(b, 2);
  REQUIRE(p.identify().has_value());
  auto s = p.status();
  REQUIRE(s.has_value());
  CHECK(s->up);
  CHECK_EQ(s->mbps, 10'000u);
  CHECK(s->full_duplex && s->autoneg);
  b.c45p[2].pcs_link = false;
  b.c45p[2].pcs_latch = false;
  CHECK(!p.status()->up);
  b.c45p[2].pcs_link = true;
  CHECK(p.status()->up);
  b.c45p[2].an_done = false;
  CHECK(!p.status()->up);
  REQUIRE(p.restart_autoneg().has_value());
  CHECK_EQ(b.c45p[2].an_restarts, 1u);
  CHECK(p.status()->up);
  // Without the PCS and AN MMDs: the PMA/PMD alone.
  sim_mdio c;
  c.c45p[4].devices = 1u << phy::mmd::pma_pmd;
  c.add_c45(4);
  phy::c45_phy q(c, 4);
  REQUIRE(q.identify().has_value());
  CHECK(q.status()->up);
  CHECK(!q.status()->autoneg);
  CHECK(q.restart_autoneg().error() == phy::error::unsupported);
}

TEST_CASE("c45 link drops latch and are reported by link_changed") {
  sim_mdio b;
  b.add_c45(2);
  phy::c45_phy p(b, 2);
  REQUIRE(p.identify().has_value());
  CHECK((*p.link_changed())->up);
  b.set_cable(2, false);
  const auto d = p.link_changed();
  REQUIRE(d.has_value() && d->has_value());
  CHECK(!(*d)->up);
  b.set_cable(2, true);
  REQUIRE(p.restart_autoneg().has_value());
  CHECK((*p.link_changed())->up);
}

TEST_CASE("c45 speeds from PMA/PMD control 1") {
  CHECK_EQ(phy::c45_speed(0x0000), 10u);
  CHECK_EQ(phy::c45_speed(0x2000), 100u);
  CHECK_EQ(phy::c45_speed(0x0040), 1000u);
  CHECK_EQ(phy::c45_speed(0x2040), 10'000u);
  CHECK_EQ(phy::c45_speed(0x2040 | (0x6 << 2)), 2'500u);
  CHECK_EQ(phy::c45_speed(0x2040 | (0x7 << 2)), 5'000u);
  CHECK_EQ(phy::c45_speed(0x2040 | (0x4 << 2)), 25'000u);
  CHECK_EQ(phy::c45_speed(0x2040 | (0x2 << 2)), 40'000u);
  CHECK_EQ(phy::c45_speed(0x2040 | (0x5 << 2)), 50'000u);
  CHECK_EQ(phy::c45_speed(0x2040 | (0x3 << 2)), 100'000u);
  CHECK_EQ(phy::c45_speed(0x2040 | (0x1 << 2)), 0u); // 10PASS-TS: not a speed here
  sim_mdio b;
  b.add_c45(2);
  b.c45p[2].ctrl1 = 0x2040 | (0x1 << 2);
  phy::c45_phy p(b, 2);
  REQUIRE(p.identify().has_value());
  b.c45p[2].ctrl1 = 0x2040 | (0x1 << 2);
  CHECK(!p.status()->up);
}

TEST_CASE("c45 reset, a stuck reset, loopback and bus failures") {
  sim_mdio b;
  b.add_c45(2);
  phy::c45_phy p(b, 2);
  REQUIRE(p.identify().has_value());
  REQUIRE(p.reset().has_value());
  CHECK_EQ(b.c45p[2].resets, 2u);
  REQUIRE(p.set_loopback(true).has_value());
  CHECK(b.c45p[2].ctrl1 & phy::c45::ctrl1_pma_loopback);
  REQUIRE(p.set_loopback(false).has_value());
  CHECK(!(b.c45p[2].ctrl1 & phy::c45::ctrl1_pma_loopback));
  b.c45p[2].reset_sticks = true;
  CHECK(p.reset().error() == phy::error::reset_timeout);
  for (long n = 0; n < 12; ++n) {
    sim_mdio c;
    c.add_c45(2);
    phy::c45_phy q(c, 2);
    c.fail_from = n;
    const auto id = q.identify();
    const auto s = q.status();
    const auto a = q.restart_autoneg();
    CHECK(id || id.error() == phy::error::bus);
    CHECK(s || s.error() == phy::error::bus);
    CHECK(a || a.error() != phy::error::absent);
  }
}

TEST_CASE("a clause 45 PHY behind mmd_over_c22 is driven by c45_phy") {
  // A clause 22 PHY whose MMD registers hold a PMA/PMD: identify reads them indirectly.
  auto b = with_c22();
  auto& m = b.c22p[qemu_addr].mmd;
  m[{1, 5}] = 0x0003; // devices: clause 22 registers and PMA/PMD
  m[{1, 6}] = 0;
  m[{1, 2}] = 0x1234;
  m[{1, 3}] = 0x5678;
  phy::mmd_over_c22 bus(b);
  phy::c45_phy p(bus, qemu_addr);
  const auto id = p.identify();
  REQUIRE(id.has_value());
  CHECK_EQ(id->id.raw, 0x12345678u);
  CHECK_EQ(id->devices, 3u);
}

// --- review 2026-12-12 (plan/reviews/2026-12-12-p13b-gem-phy.md) ---------------------------

// P13BG-13: the drop is seen only through the latched read; status() reads twice.
TEST_CASE("c45: a drop and return between two polls is reported, then the return") {
  sim_mdio b;
  b.add_c45(2);
  phy::c45_phy p(b, 2);
  REQUIRE(p.identify().has_value());
  CHECK((*p.link_changed())->up);
  CHECK(!p.link_changed()->has_value());
  b.set_cable(2, false);
  b.set_cable(2, true);
  b.c45p[2].an_done = true; // negotiated again, unseen: status() alone would say up
  const auto flap = p.link_changed();
  REQUIRE(flap.has_value() && flap->has_value());
  CHECK(!(*flap)->up);
  const auto back = p.link_changed();
  REQUIRE(back.has_value() && back->has_value());
  CHECK((*back)->up);
}

// P13BG-14: a PHY strapped powered down or isolated never links unless both are cleared.
TEST_CASE("start_autoneg clears power-down and isolate, so a strapped PHY links") {
  auto b = with_c22();
  auto& m = b.c22p[qemu_addr];
  m.regs[phy::c22::bmcr] |= phy::c22::bmcr_power_down | phy::c22::bmcr_isolate;
  phy::c22_phy p(b, qemu_addr);
  CHECK(!p.status()->up);
  REQUIRE(p.start_autoneg().has_value());
  const unsigned kept =
      *p.read(phy::c22::bmcr) & (phy::c22::bmcr_power_down | phy::c22::bmcr_isolate);
  CHECK_EQ(kept, 0u);
  CHECK(p.status()->up);
}

// P13BG-15: table 28B-3 applies to full duplex links only.
TEST_CASE("pause is not resolved on a half-duplex link, whatever both sides advertise") {
  auto b = with_c22();
  auto& m = b.c22p[qemu_addr];
  m.lp.abilities = phy::c22::an_100tx_hd | phy::c22::an_10_hd;
  m.lp.gig_fd = m.lp.gig_hd = false;
  m.lp.pause = m.lp.asym_pause = true;
  phy::c22_phy p(b, qemu_addr);
  phy::advertisement a;
  a.pause = a.asym_pause = true;
  REQUIRE(p.start_autoneg(a).has_value());
  const auto s = p.status();
  REQUIRE(s.has_value() && s->up);
  CHECK_EQ(s->mbps, 100u);
  CHECK(!s->full_duplex);
  CHECK(!s->tx_pause);
  CHECK(!s->rx_pause);
}

// P13BG-12: a stuck MDIO port is polled less and less often, up to the cap.
TEST_CASE("poll_backoff doubles after each failure up to the cap and resets on an answer") {
  phy::poll_backoff b;
  CHECK_EQ(b.interval, 1u);
  const std::uint32_t want[] = {2, 4, 8, 16, 32, 64, 64, 64};
  for (std::uint32_t w : want) {
    b.failed();
    CHECK_EQ(b.interval, w);
  }
  b.answered();
  CHECK_EQ(b.interval, 1u);
  phy::poll_backoff c{.base = 2, .cap = 10, .interval = 2};
  c.failed();
  CHECK_EQ(c.interval, 4u);
  c.failed();
  CHECK_EQ(c.interval, 8u);
  c.failed();
  CHECK_EQ(c.interval, 10u);
  c.answered();
  CHECK_EQ(c.interval, 2u);
}
