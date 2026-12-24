// Not for images. A simulated MDIO bus with PHYs on it, for tests, written from IEEE 802.3
// clauses 22, 28, 40 and 45 (not from any driver):
//  - a clause 22 PHY: BMCR reset restores the defaults (self-clearing, or stuck), restart
//    of auto-negotiation completes it against the link partner's abilities (ANLPAR and
//    1000BASE-T status filled in, BMSR's complete bit set) when a cable is in, at once or
//    some accesses later, until when the restart bit and the old result stand, the link
//    bit of BMSR latches low (a drop reads once as down even if the link is back), a PHY
//    powered down or isolated in BMCR has no link, the MMD access registers 13 and 14
//    reach its clause 45 registers;
//  - a clause 45 PHY: devices in package, the PMA/PMD and PCS status bits latching low,
//    the AN MMD's restart completing negotiation, PMA/PMD control 1's reset;
//  - an absent address reads all ones; a bus that fails (every access, or from the n-th
//    on) answers mdio_error::timeout;
//  - `qemu_gem` mimics the PHY of QEMU's Cadence GEM model: a write of BMCR with
//    auto-negotiation enabled completes it at once and stores BMCR with the enable and
//    restart bits cleared.
#pragma once

#include <cstdint>
#include <expected>
#include <map>
#include <utility>
#include <vtr/phy/mdio.hpp>
#include <vtr/phy/phy.hpp>

namespace vtr::phy::testing {

// What the other end of a clause 22 PHY's cable can do.
struct partner {
  std::uint16_t abilities = c22::an_10_hd | c22::an_10_fd | c22::an_100tx_hd | c22::an_100tx_fd;
  bool gig_fd = true, gig_hd = false;
  bool pause = false, asym_pause = false;
};

// The bus. A PHY is there once it is added; all about it is public, to be set or looked at.
class sim_mdio {
public:
  // A clause 22 PHY: what it is, then its state.
  struct c22_model {
    bool present = false;
    std::uint16_t id1 = 0x0141, id2 = 0x0cc2; // a Marvell 88E1111's, as QEMU's GEM answers
    std::uint16_t bmsr_caps = c22::bmsr_100x_fd | c22::bmsr_100x_hd | c22::bmsr_10_fd |
                              c22::bmsr_10_hd | c22::bmsr_estatus | c22::bmsr_an_ability | 1u;
    std::uint16_t estatus = c22::estatus_1000t_fd | c22::estatus_1000t_hd;
    std::uint16_t bmcr_default = c22::bmcr_an_enable | c22::bmcr_full_duplex | c22::bmcr_speed_msb;
    bool cable = true;
    partner lp{};
    bool reset_sticks = false;
    bool qemu_gem = false;
    unsigned an_waits = 0; // accesses that find a restart not begun yet: its bit is still set
    bool an_hangs = false; // a restart begins, and never completes
    // State.
    std::uint16_t regs[32]{};
    unsigned an_pending = 0; // accesses until a restart of auto-negotiation begins
    bool link_latch = false; // BMSR's link bit as the next read sees it
    bool an_done = false;
    std::uint16_t mmd_devad = 0, mmd_addr = 0;
    std::map<std::pair<std::uint8_t, std::uint16_t>, std::uint16_t> mmd{};
    unsigned resets = 0, an_restarts = 0;
  };
  // A clause 45 PHY.
  struct c45_model {
    bool present = false;
    std::uint32_t devices = (1u << mmd::pma_pmd) | (1u << mmd::pcs) | (1u << mmd::an);
    std::uint16_t id1 = 0x002b, id2 = 0x09ab; // arbitrary
    std::uint16_t ctrl1 = 0x2040;             // 10 Gb/s
    bool cable = true;
    bool pcs_link = true;
    bool reset_sticks = false;
    unsigned an_waits = 0; // as a clause 22 PHY's, and the two below
    bool an_hangs = false;
    unsigned an_pending = 0;
    bool an_enabled = true, an_done = false;
    bool pma_latch = false, pcs_latch = false;
    std::map<std::pair<std::uint8_t, std::uint16_t>, std::uint16_t> regs{};
    unsigned resets = 0, an_restarts = 0;
  };

  c22_model c22p[32]{};
  c45_model c45p[32]{};
  long fail_from = -1; // accesses (from 0) from which every one fails
  long gone_from = -1; // and from which every PHY is gone: reads all ones, writes lost
  long accesses = 0;   // made so far; a test may set it back

  void add_c22(std::uint8_t address) {
    c22p[address].present = true;
    reset22(c22p[address]);
  }
  void add_c45(std::uint8_t address) {
    c45p[address].present = true;
    reset45(c45p[address]);
  }
  // The cable of the PHY at `address` (both kinds): pulled out, the link bits drop and latch; put
  // in, a PHY whose auto-negotiation is on negotiates by itself.
  void set_cable(std::uint8_t address, bool in) {
    c22_model& p = c22p[address];
    p.cable = in;
    if (!in) {
      p.link_latch = false;
      p.an_done = false;
      p.regs[c22::bmsr] &= static_cast<std::uint16_t>(~c22::bmsr_an_complete);
    } else if (p.qemu_gem || (p.present && (p.regs[c22::bmcr] & c22::bmcr_an_enable))) {
      complete_an(p);
    }
    c45_model& q = c45p[address];
    q.cable = in;
    if (!in) {
      q.pma_latch = false;
      q.pcs_latch = false;
      q.an_done = false;
    } else {
      q.an_done = q.an_enabled;
    }
  }

  // --- the bus -------------------------------------------------------------------------
  std::expected<std::uint16_t, mdio_error> read(std::uint8_t address, std::uint8_t reg) {
    if (failing())
      return std::unexpected(mdio_error::timeout);
    if (address > max_address || reg > max_c22_register)
      return std::unexpected(mdio_error::bad_frame);
    c22_model& p = c22p[address];
    if (gone_ || !p.present)
      return std::uint16_t{0xffff};
    if (p.an_pending != 0 && --p.an_pending == 0)
      begin_an(p);
    switch (reg) {
    case c22::bmsr: {
      std::uint16_t v = p.regs[c22::bmsr] & static_cast<std::uint16_t>(~c22::bmsr_link);
      if (p.link_latch)
        v |= c22::bmsr_link;
      p.link_latch = link22(p); // the read releases the latch
      return v;
    }
    case 14:
      if (p.mmd_devad & 0x4000)
        return mmd_value(p);
      return p.mmd_addr;
    default:
      return p.regs[reg];
    }
  }
  std::expected<void, mdio_error> write(std::uint8_t address, std::uint8_t reg,
                                        std::uint16_t value) {
    if (failing())
      return std::unexpected(mdio_error::timeout);
    if (address > max_address || reg > max_c22_register)
      return std::unexpected(mdio_error::bad_frame);
    c22_model& p = c22p[address];
    if (gone_ || !p.present)
      return {};
    switch (reg) {
    case c22::bmcr:
      write_bmcr(p, value);
      return {};
    case c22::bmsr:
    case c22::id1:
    case c22::id2:
    case c22::anlpar:
    case c22::stat1000:
    case c22::estatus:
      return {}; // read only
    case 13:
      p.mmd_devad = value;
      return {};
    case 14:
      if (p.mmd_devad & 0x4000)
        p.mmd[{static_cast<std::uint8_t>(p.mmd_devad & 0x1f), p.mmd_addr}] = value;
      else
        p.mmd_addr = value;
      return {};
    default:
      p.regs[reg] = value;
      return {};
    }
  }
  std::expected<std::uint16_t, mdio_error> read45(std::uint8_t address, std::uint8_t devad,
                                                  std::uint16_t reg) {
    if (failing())
      return std::unexpected(mdio_error::timeout);
    if (address > max_address || devad > max_address)
      return std::unexpected(mdio_error::bad_frame);
    c45_model& chip = c45p[address];
    if (gone_ || !chip.present || !(chip.devices & (1u << devad)))
      return std::uint16_t{0xffff};
    if (chip.an_pending != 0 && --chip.an_pending == 0)
      chip.an_done = chip.cable && !chip.an_hangs;
    if (reg == c45::devs1)
      return static_cast<std::uint16_t>(chip.devices);
    if (reg == c45::devs2)
      return static_cast<std::uint16_t>(chip.devices >> 16);
    if (devad == mmd::pma_pmd && reg == c45::stat1) {
      const std::uint16_t v = chip.pma_latch ? c45::stat1_link : 0;
      chip.pma_latch = chip.cable;
      return v;
    }
    if (devad == mmd::pcs && reg == c45::stat1) {
      const std::uint16_t v = chip.pcs_latch ? c45::stat1_link : 0;
      chip.pcs_latch = chip.cable && chip.pcs_link;
      return v;
    }
    if (devad == mmd::an && reg == c45::ctrl1)
      return static_cast<std::uint16_t>((chip.an_enabled ? c45::an_ctrl_enable : 0) |
                                        (chip.an_pending != 0 ? c45::an_ctrl_restart : 0));
    if (devad == mmd::an && reg == c45::stat1)
      return chip.an_done ? c45::an_stat_complete : 0;
    if (devad == mmd::pma_pmd && reg == c45::ctrl1)
      return chip.ctrl1;
    if (devad == mmd::pma_pmd && reg == c45::id1)
      return chip.id1;
    if (devad == mmd::pma_pmd && reg == c45::id2)
      return chip.id2;
    const auto it = chip.regs.find({devad, reg});
    return it == chip.regs.end() ? std::uint16_t{0} : it->second;
  }
  std::expected<void, mdio_error> write45(std::uint8_t address, std::uint8_t devad,
                                          std::uint16_t reg, std::uint16_t value) {
    if (failing())
      return std::unexpected(mdio_error::timeout);
    if (address > max_address || devad > max_address)
      return std::unexpected(mdio_error::bad_frame);
    c45_model& p = c45p[address];
    if (gone_ || !p.present || !(p.devices & (1u << devad)))
      return {};
    if (devad == mmd::pma_pmd && reg == c45::ctrl1) {
      if (value & c45::ctrl1_reset) {
        reset45(p);
        if (p.reset_sticks)
          p.ctrl1 |= c45::ctrl1_reset;
        return {};
      }
      p.ctrl1 = value;
      return {};
    }
    if (devad == mmd::an && reg == c45::ctrl1) {
      p.an_enabled = value & c45::an_ctrl_enable;
      if (value & c45::an_ctrl_restart) {
        ++p.an_restarts;
        p.an_pending = p.an_waits;
        if (p.an_pending == 0)
          p.an_done = p.cable && !p.an_hangs;
      }
      return {};
    }
    p.regs[{devad, reg}] = value;
    return {};
  }

private:
  bool gone_ = false; // at this access
  bool failing() {
    const long n = accesses++;
    gone_ = gone_from >= 0 && n >= gone_from;
    return fail_from >= 0 && n >= fail_from;
  }
  static bool link22(const c22_model& p) {
    // Powered down or isolated (a strapped PHY): no link (22.2.4.1.5, 22.2.4.1.6).
    if (!p.cable || (p.regs[c22::bmcr] & (c22::bmcr_power_down | c22::bmcr_isolate)))
      return false;
    if ((p.regs[c22::bmcr] & c22::bmcr_an_enable) || p.qemu_gem)
      return p.an_done;
    return true; // forced: up with the cable
  }
  static std::uint16_t mmd_value(c22_model& p) {
    const auto it = p.mmd.find({static_cast<std::uint8_t>(p.mmd_devad & 0x1f), p.mmd_addr});
    return it == p.mmd.end() ? std::uint16_t{0} : it->second;
  }
  void reset22(c22_model& p) {
    ++p.resets;
    for (auto& r : p.regs)
      r = 0;
    p.regs[c22::bmcr] = p.bmcr_default;
    p.regs[c22::bmsr] = p.bmsr_caps;
    p.regs[c22::id1] = p.id1;
    p.regs[c22::id2] = p.id2;
    p.regs[c22::anar] =
        c22::an_selector_8023 | c22::an_10_hd | c22::an_10_fd | c22::an_100tx_hd | c22::an_100tx_fd;
    p.regs[c22::ctrl1000] = c22::ctrl1000_fd | c22::ctrl1000_hd;
    p.regs[c22::estatus] = p.estatus;
    p.an_done = p.qemu_gem && p.cable; // QEMU's PHY comes out of reset negotiated
    if (p.an_done)
      complete_an(p);
    p.link_latch = false;
    p.an_pending = 0;
  }
  void complete_an(c22_model& p) {
    p.an_done = true;
    p.regs[c22::bmsr] |= c22::bmsr_an_complete;
    std::uint16_t lp = static_cast<std::uint16_t>(p.lp.abilities | c22::an_selector_8023);
    if (p.lp.pause)
      lp |= c22::an_pause;
    if (p.lp.asym_pause)
      lp |= c22::an_asym_pause;
    p.regs[c22::anlpar] = lp;
    p.regs[c22::stat1000] = static_cast<std::uint16_t>((p.lp.gig_fd ? c22::stat1000_lp_fd : 0) |
                                                       (p.lp.gig_hd ? c22::stat1000_lp_hd : 0));
  }
  void write_bmcr(c22_model& p, std::uint16_t v) {
    if (v & c22::bmcr_reset) {
      reset22(p);
      if (p.reset_sticks)
        p.regs[c22::bmcr] |= c22::bmcr_reset;
      return;
    }
    if (p.qemu_gem && (v & c22::bmcr_an_enable)) {
      // QEMU's GEM PHY: negotiation completes at once, the enable and restart bits are
      // not stored.
      ++p.an_restarts;
      if (p.cable)
        complete_an(p);
      p.regs[c22::bmcr] =
          static_cast<std::uint16_t>(v & ~(c22::bmcr_an_enable | c22::bmcr_an_restart));
      return;
    }
    p.regs[c22::bmcr] = static_cast<std::uint16_t>(v & ~c22::bmcr_an_restart);
    p.an_pending = 0;
    if ((v & c22::bmcr_an_enable) && (v & c22::bmcr_an_restart)) {
      ++p.an_restarts;
      p.an_pending = p.an_waits;
      if (p.an_pending == 0)
        begin_an(p);
      else
        p.regs[c22::bmcr] = v; // 22.2.4.1.7: set until the negotiation has begun
    }
  }
  void begin_an(c22_model& p) {
    p.regs[c22::bmcr] &= static_cast<std::uint16_t>(~c22::bmcr_an_restart);
    p.an_done = false;
    p.regs[c22::bmsr] &= static_cast<std::uint16_t>(~c22::bmsr_an_complete);
    if (p.cable && !p.an_hangs)
      complete_an(p);
  }
  void reset45(c45_model& p) {
    ++p.resets;
    p.ctrl1 = 0x2040;
    p.an_enabled = true;
    p.an_done = p.cable;
    p.pma_latch = p.pcs_latch = false;
    p.an_pending = 0;
  }
};

static_assert(mdio_bus<sim_mdio>);
static_assert(mdio45_bus<sim_mdio>);
static_assert(mdio45_bus<mmd_over_c22<sim_mdio>>);

} // namespace vtr::phy::testing
