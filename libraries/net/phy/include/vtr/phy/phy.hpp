// Generic Ethernet PHYs over MDIO (IEEE 802.3 clauses 22, 28, 40 and 45): identification,
// reset, auto-negotiation, forced modes, loopback and the link state a MAC needs (up,
// speed, duplex, pause), read from the standard registers alone. A PHY driver is generic
// over its bus (mdio.hpp): it does not know whose MDIO bus it is on.
//
// c22_phy drives a clause 22 PHY (10, 100 and 1000BASE-T copper): basic control and
// status (22.2.4.1, 22.2.4.2), the PHY identifier (22.2.4.3.1), the auto-negotiation
// advertisement and link partner ability (28.2.4.1.3, 28.2.4.1.4), 1000BASE-T control and
// status (40.5.1.1) and extended status (22.2.4.4). The negotiated mode is resolved by the
// priority of Annex 28B.3, pause by table 28B-3.
//
// c45_phy drives a clause 45 PHY: the PMA/PMD and PCS status (45.2.1.2, 45.2.3.2), the
// devices in package (45.2.1.4), the PMA/PMD identifier (45.2.1.3), the auto-negotiation
// MMD's control and status (45.2.7.1, 45.2.7.2) and the speed selection of PMA/PMD
// control 1 (45.2.1.1.3).
//
// Link status bits latch low (22.2.4.2.13, 45.2.1.2.3): status() reads them twice, so it
// reports the link now; link_changed() reads once more while the link was up, so a drop
// since the last call is reported even when the link is back. A PHY has no interrupt here: the
// MAC's driver or the composition polls. Every wait on the PHY is bounded by a count of reads.
#pragma once

#include <cstdint>
#include <expected>
#include <optional>
#include <vtr/phy/mdio.hpp>

namespace vtr::phy {

enum class error : std::uint8_t {
  bus,           // the MDIO bus failed an access (mdio_error)
  absent,        // no PHY answers at the address (its identifier reads all ones or zero)
  reset_timeout, // the reset bit did not clear within reset_polls reads
  unsupported,   // a mode the PHY does not have (forced 1000 Mb/s, or a speed it lacks)
};

// A reset completes within 0.5 s (22.2.4.1.1); each read is a full MDIO frame (at least
// 64 bit times at 2.5 MHz, about 26 us), so this bound is well past it on any bus.
inline constexpr std::uint32_t reset_polls = 100'000;

// Clause 22 registers and bits (22.2.4).
namespace c22 {
inline constexpr std::uint8_t bmcr = 0, bmsr = 1, id1 = 2, id2 = 3, anar = 4, anlpar = 5, aner = 6,
                              ctrl1000 = 9, stat1000 = 10, estatus = 15;
inline constexpr std::uint16_t bmcr_reset = 1u << 15, bmcr_loopback = 1u << 14,
                               bmcr_speed_lsb = 1u << 13, bmcr_an_enable = 1u << 12,
                               bmcr_power_down = 1u << 11, bmcr_isolate = 1u << 10,
                               bmcr_an_restart = 1u << 9, bmcr_full_duplex = 1u << 8,
                               bmcr_speed_msb = 1u << 6;
inline constexpr std::uint16_t bmsr_100t4 = 1u << 15, bmsr_100x_fd = 1u << 14,
                               bmsr_100x_hd = 1u << 13, bmsr_10_fd = 1u << 12,
                               bmsr_10_hd = 1u << 11, bmsr_estatus = 1u << 8,
                               bmsr_an_complete = 1u << 5, bmsr_an_ability = 1u << 3,
                               bmsr_link = 1u << 2;
// Advertisement and link partner ability (the IEEE 802.3 selector field is 1).
inline constexpr std::uint16_t an_selector_8023 = 0x0001, an_10_hd = 1u << 5, an_10_fd = 1u << 6,
                               an_100tx_hd = 1u << 7, an_100tx_fd = 1u << 8, an_100t4 = 1u << 9,
                               an_pause = 1u << 10, an_asym_pause = 1u << 11, an_abilities = 0x0fe0;
inline constexpr std::uint16_t ctrl1000_hd = 1u << 8, ctrl1000_fd = 1u << 9;
inline constexpr std::uint16_t stat1000_lp_hd = 1u << 10, stat1000_lp_fd = 1u << 11;
inline constexpr std::uint16_t estatus_1000t_hd = 1u << 12, estatus_1000t_fd = 1u << 13;
} // namespace c22

// Clause 45 registers and bits (45.2).
namespace c45 {
inline constexpr std::uint16_t ctrl1 = 0, stat1 = 1, id1 = 2, id2 = 3, devs1 = 5, devs2 = 6;
inline constexpr std::uint16_t ctrl1_reset = 1u << 15, ctrl1_speed_lsb = 1u << 13,
                               ctrl1_speed_msb = 1u << 6, ctrl1_speed_mask = 0xfu << 2,
                               ctrl1_pma_loopback = 1u << 0;
inline constexpr std::uint16_t stat1_link = 1u << 2;
inline constexpr std::uint16_t an_ctrl_enable = 1u << 12, an_ctrl_restart = 1u << 9,
                               an_stat_complete = 1u << 5;
} // namespace c45

struct phy_id {
  std::uint32_t raw = 0;     // register 2 in the high half, register 3 in the low
  std::uint32_t oui = 0;     // bits 3 to 24 of the organizationally unique identifier
  std::uint8_t model = 0;    // the manufacturer's model number (6 bits)
  std::uint8_t revision = 0; // the manufacturer's revision number (4 bits)
  friend bool operator==(const phy_id&, const phy_id&) = default;
};
constexpr phy_id decode_id(std::uint16_t r2, std::uint16_t r3) noexcept {
  return {(std::uint32_t{r2} << 16) | r3, (std::uint32_t{r2} << 6) | (r3 >> 10),
          static_cast<std::uint8_t>((r3 >> 4) & 0x3f), static_cast<std::uint8_t>(r3 & 0xf)};
}
// An identifier no PHY has: the bus pulled up (no PHY) or held low.
constexpr bool id_absent(std::uint16_t r2, std::uint16_t r3) noexcept {
  return (r2 == 0xffff && r3 == 0xffff) || (r2 == 0 && r3 == 0);
}

struct link_status {
  bool up = false;        // the link is up and its mode resolved
  std::uint32_t mbps = 0; // 10, 100, 1000, 2500, 5000, 10000, ...; 0 while down
  bool full_duplex = false;
  bool autoneg = false;  // the mode came from auto-negotiation (not forced)
  bool tx_pause = false; // send PAUSE frames (table 28B-3)
  bool rx_pause = false; // honour received PAUSE frames
  friend bool operator==(const link_status&, const link_status&) = default;
};

// What start_autoneg offers, intersected with what the PHY says it can do.
struct advertisement {
  bool mbps10 = true, mbps100 = true, mbps1000 = true;
  bool half_duplex = true; // the half-duplex modes too
  bool pause = false, asym_pause = false;
};

// Pause resolution, table 28B-3: local and partner PAUSE and ASM_DIR bits.
constexpr void resolve_pause(link_status& s, bool lp, bool la, bool rp, bool ra) noexcept {
  if (lp && rp) {
    s.tx_pause = s.rx_pause = true;
  } else if (!lp && la && rp && ra) {
    s.tx_pause = true;
  } else if (lp && la && !rp && ra) {
    s.rx_pause = true;
  }
}

// The highest common mode of an auto-negotiation (Annex 28B.3): 1000BASE-T full, half,
// 100BASE-TX full, 100BASE-T4, 100BASE-TX half, 10BASE-T full, half. 100BASE-T2 is not
// resolved (no PHY made it). False if the two sides share no mode.
constexpr bool resolve_autoneg(link_status& s, std::uint16_t anar, std::uint16_t anlpar,
                               std::uint16_t ctrl1000, std::uint16_t stat1000) noexcept {
  const std::uint16_t common = anar & anlpar;
  struct mode {
    bool ok;
    std::uint32_t mbps;
    bool fd;
  };
  const mode order[] = {
      {(ctrl1000 & c22::ctrl1000_fd) && (stat1000 & c22::stat1000_lp_fd), 1000, true},
      {(ctrl1000 & c22::ctrl1000_hd) && (stat1000 & c22::stat1000_lp_hd), 1000, false},
      {(common & c22::an_100tx_fd) != 0, 100, true},
      {(common & c22::an_100t4) != 0, 100, false},
      {(common & c22::an_100tx_hd) != 0, 100, false},
      {(common & c22::an_10_fd) != 0, 10, true},
      {(common & c22::an_10_hd) != 0, 10, false},
  };
  for (const mode& m : order)
    if (m.ok) {
      s.mbps = m.mbps;
      s.full_duplex = m.fd;
      if (m.fd)
        resolve_pause(s, anar & c22::an_pause, anar & c22::an_asym_pause, anlpar & c22::an_pause,
                      anlpar & c22::an_asym_pause);
      return true;
    }
  return false;
}

// The speed of clause 45 PMA/PMD control 1 (45.2.1.1.3), 0 for a selection not listed.
constexpr std::uint32_t c45_speed(std::uint16_t ctrl1) noexcept {
  const bool lsb = ctrl1 & c45::ctrl1_speed_lsb, msb = ctrl1 & c45::ctrl1_speed_msb;
  if (!lsb && !msb)
    return 10;
  if (lsb && !msb)
    return 100;
  if (!lsb && msb)
    return 1000;
  switch ((ctrl1 & c45::ctrl1_speed_mask) >> 2) {
  case 0x0:
    return 10'000;
  case 0x2:
    return 40'000;
  case 0x3:
    return 100'000;
  case 0x4:
    return 25'000;
  case 0x5:
    return 50'000;
  case 0x6:
    return 2'500;
  case 0x7:
    return 5'000;
  default:
    return 0;
  }
}

namespace detail {
template <class T>
std::expected<T, error> bus_failed() noexcept {
  return std::unexpected(error::bus);
}
} // namespace detail

// A clause 22 PHY at `address` on bus B.
template <mdio_bus B>
class c22_phy {
public:
  c22_phy(B& bus, std::uint8_t address) noexcept : bus_(&bus), addr_(address) {}

  [[nodiscard]] std::uint8_t address() const noexcept { return addr_; }

  // Registers 2 and 3; absent if they read all ones or all zeros.
  std::expected<phy_id, error> identify() noexcept {
    const auto r2 = read(c22::id1);
    const auto r3 = read(c22::id2);
    if (!r2 || !r3)
      return detail::bus_failed<phy_id>();
    if (id_absent(*r2, *r3))
      return std::unexpected(error::absent);
    return decode_id(*r2, *r3);
  }

  // BMCR.RESET, then a bounded wait for it to clear; the registers are at their defaults
  // after (auto-negotiation enabled on most PHYs).
  std::expected<void, error> reset() noexcept {
    if (!write(c22::bmcr, c22::bmcr_reset))
      return detail::bus_failed<void>();
    for (std::uint32_t i = 0; i < reset_polls; ++i) {
      const auto v = read(c22::bmcr);
      if (!v)
        return detail::bus_failed<void>();
      if (!(*v & c22::bmcr_reset)) {
        last_ = {};
        return {};
      }
    }
    return std::unexpected(error::reset_timeout);
  }

  // Advertises the modes of `a` the PHY has (BMSR, and extended status for 1000BASE-T),
  // and enables and restarts auto-negotiation; unsupported if the PHY cannot negotiate or
  // shares no mode with `a`.
  std::expected<void, error> start_autoneg(const advertisement& a = {}) noexcept {
    const auto bmsr = read(c22::bmsr);
    if (!bmsr)
      return detail::bus_failed<void>();
    if (!(*bmsr & c22::bmsr_an_ability))
      return std::unexpected(error::unsupported);
    std::uint16_t anar = c22::an_selector_8023;
    if (a.mbps10 && (*bmsr & c22::bmsr_10_fd))
      anar |= c22::an_10_fd;
    if (a.mbps10 && a.half_duplex && (*bmsr & c22::bmsr_10_hd))
      anar |= c22::an_10_hd;
    if (a.mbps100 && (*bmsr & c22::bmsr_100x_fd))
      anar |= c22::an_100tx_fd;
    if (a.mbps100 && a.half_duplex && (*bmsr & c22::bmsr_100x_hd))
      anar |= c22::an_100tx_hd;
    if (a.mbps100 && a.half_duplex && (*bmsr & c22::bmsr_100t4))
      anar |= c22::an_100t4;
    if (a.pause)
      anar |= c22::an_pause;
    if (a.asym_pause)
      anar |= c22::an_asym_pause;
    std::uint16_t gig = 0;
    bool has_gig = false;
    if (*bmsr & c22::bmsr_estatus) {
      const auto es = read(c22::estatus);
      if (!es)
        return detail::bus_failed<void>();
      if (*es & (c22::estatus_1000t_fd | c22::estatus_1000t_hd)) {
        has_gig = true;
        if (a.mbps1000 && (*es & c22::estatus_1000t_fd))
          gig |= c22::ctrl1000_fd;
        if (a.mbps1000 && a.half_duplex && (*es & c22::estatus_1000t_hd))
          gig |= c22::ctrl1000_hd;
      }
    }
    if (!(anar & c22::an_abilities & ~(c22::an_pause | c22::an_asym_pause)) && gig == 0)
      return std::unexpected(error::unsupported);
    if (!write(c22::anar, anar))
      return detail::bus_failed<void>();
    if (has_gig) {
      // The other bits of 1000BASE-T control (master/slave, test modes) are kept.
      const auto c = read(c22::ctrl1000);
      if (!c || !write(c22::ctrl1000, static_cast<std::uint16_t>(
                                          (*c & ~(c22::ctrl1000_fd | c22::ctrl1000_hd)) | gig)))
        return detail::bus_failed<void>();
    }
    const auto bmcr = read(c22::bmcr);
    if (!bmcr)
      return detail::bus_failed<void>();
    const auto v = static_cast<std::uint16_t>(
        (*bmcr & ~(c22::bmcr_power_down | c22::bmcr_isolate | c22::bmcr_reset)) |
        c22::bmcr_an_enable | c22::bmcr_an_restart);
    if (!write(c22::bmcr, v))
      return detail::bus_failed<void>();
    return {};
  }

  // Auto-negotiation off, the mode forced: 10 or 100 Mb/s, either duplex. 1000BASE-T
  // needs auto-negotiation (40.5.1): forcing it is unsupported, as is a mode the PHY's
  // BMSR does not list.
  std::expected<void, error> force(std::uint32_t mbps, bool full_duplex) noexcept {
    const auto bmsr = read(c22::bmsr);
    if (!bmsr)
      return detail::bus_failed<void>();
    std::uint16_t need = 0;
    if (mbps == 10)
      need = full_duplex ? c22::bmsr_10_fd : c22::bmsr_10_hd;
    else if (mbps == 100)
      need = full_duplex ? c22::bmsr_100x_fd : c22::bmsr_100x_hd;
    if (need == 0 || !(*bmsr & need))
      return std::unexpected(error::unsupported);
    const auto bmcr = read(c22::bmcr);
    if (!bmcr)
      return detail::bus_failed<void>();
    std::uint16_t v = *bmcr & (c22::bmcr_loopback);
    if (mbps == 100)
      v |= c22::bmcr_speed_lsb;
    if (full_duplex)
      v |= c22::bmcr_full_duplex;
    if (!write(c22::bmcr, v))
      return detail::bus_failed<void>();
    return {};
  }

  // BMCR.LOOPBACK: what the MAC sends comes back to it, nothing reaches the wire.
  std::expected<void, error> set_loopback(bool on) noexcept {
    const auto bmcr = read(c22::bmcr);
    if (!bmcr)
      return detail::bus_failed<void>();
    const auto v = static_cast<std::uint16_t>(on ? (*bmcr | c22::bmcr_loopback)
                                                 : (*bmcr & ~c22::bmcr_loopback));
    if (!write(c22::bmcr,
               static_cast<std::uint16_t>(v & ~(c22::bmcr_reset | c22::bmcr_an_restart))))
      return detail::bus_failed<void>();
    return {};
  }

  // The link now: BMSR read twice (its link bit latches low), then the mode, resolved from
  // the advertisements when auto-negotiation is on (up only once it completed and the two
  // sides share a mode), or from BMCR when it is forced.
  std::expected<link_status, error> status() noexcept {
    if (!read(c22::bmsr))
      return detail::bus_failed<link_status>();
    const auto bmsr = read(c22::bmsr);
    const auto bmcr = read(c22::bmcr);
    if (!bmsr || !bmcr)
      return detail::bus_failed<link_status>();
    link_status s;
    if (!(*bmsr & c22::bmsr_link))
      return s;
    if (*bmcr & c22::bmcr_an_enable) {
      if (!(*bmsr & c22::bmsr_an_complete))
        return s;
      const auto anar = read(c22::anar);
      const auto anlpar = read(c22::anlpar);
      if (!anar || !anlpar)
        return detail::bus_failed<link_status>();
      std::uint16_t ctrl1000 = 0, stat1000 = 0;
      if (*bmsr & c22::bmsr_estatus) {
        const auto c = read(c22::ctrl1000);
        const auto st = read(c22::stat1000);
        if (!c || !st)
          return detail::bus_failed<link_status>();
        ctrl1000 = *c;
        stat1000 = *st;
      }
      s.autoneg = true;
      s.up = resolve_autoneg(s, *anar, *anlpar, ctrl1000, stat1000);
      if (!s.up)
        s = {};
      return s;
    }
    // Forced: speed bits 6 and 13 (22.2.4.1.3), duplex bit 8.
    const bool msb = *bmcr & c22::bmcr_speed_msb, lsb = *bmcr & c22::bmcr_speed_lsb;
    if (msb && lsb)
      return s; // reserved: no mode
    s.up = true;
    s.mbps = msb ? 1000 : lsb ? 100 : 10;
    s.full_duplex = *bmcr & c22::bmcr_full_duplex;
    return s;
  }

  // The new state if it differs from the last one this returned. While the link was up,
  // BMSR is read once first: a drop latched since the last call is reported as down
  // (and the link's return at the next call), so a flap between two polls is not missed.
  std::expected<std::optional<link_status>, error> link_changed() noexcept {
    if (last_.up) {
      const auto b = read(c22::bmsr);
      if (!b)
        return std::unexpected(b.error());
      if (!(*b & c22::bmsr_link)) {
        last_ = {};
        return std::optional<link_status>{link_status{}};
      }
    }
    const auto s = status();
    if (!s)
      return std::unexpected(s.error());
    if (*s == last_)
      return std::optional<link_status>{};
    last_ = *s;
    return std::optional<link_status>{*s};
  }

  std::expected<std::uint16_t, error> read(std::uint8_t reg) noexcept {
    const auto v = bus_->read(addr_, reg);
    if (!v)
      return std::unexpected(error::bus);
    return *v;
  }
  std::expected<void, error> write(std::uint8_t reg, std::uint16_t v) noexcept {
    if (!bus_->write(addr_, reg, v))
      return std::unexpected(error::bus);
    return {};
  }

private:
  B* bus_;
  std::uint8_t addr_;
  link_status last_{};
};

// The first address from `from` to 31 where a clause 22 PHY answers with an identifier.
template <mdio_bus B>
std::expected<std::uint8_t, error> find_c22(B& bus, std::uint8_t from = 0) noexcept {
  for (unsigned a = from; a <= max_address; ++a) {
    c22_phy<B> p(bus, static_cast<std::uint8_t>(a));
    const auto id = p.identify();
    if (id)
      return static_cast<std::uint8_t>(a);
    if (id.error() == error::bus)
      return std::unexpected(error::bus);
  }
  return std::unexpected(error::absent);
}

struct c45_identity {
  phy_id id;                 // the PMA/PMD's identifier (1.2, 1.3)
  std::uint32_t devices = 0; // devices in package: bit n is MMD n (1.5 low, 1.6 high)
};

// A clause 45 PHY at port address `port` on bus B (a native clause 45 bus, or
// mmd_over_c22).
template <mdio45_bus B>
class c45_phy {
public:
  c45_phy(B& bus, std::uint8_t port) noexcept : bus_(&bus), port_(port) {}

  [[nodiscard]] std::uint8_t port() const noexcept { return port_; }

  std::expected<c45_identity, error> identify() noexcept {
    const auto d1 = read(mmd::pma_pmd, c45::devs1);
    const auto d2 = read(mmd::pma_pmd, c45::devs2);
    const auto i1 = read(mmd::pma_pmd, c45::id1);
    const auto i2 = read(mmd::pma_pmd, c45::id2);
    if (!d1 || !d2 || !i1 || !i2)
      return detail::bus_failed<c45_identity>();
    if (id_absent(*i1, *i2) || id_absent(*d1, *d2) || !(*d1 & (1u << mmd::pma_pmd)))
      return std::unexpected(error::absent);
    devices_ = std::uint32_t{*d1} | (std::uint32_t{*d2} << 16);
    return c45_identity{decode_id(*i1, *i2), devices_};
  }

  // PMA/PMD control 1 reset, a bounded wait for it to clear.
  std::expected<void, error> reset() noexcept {
    if (!write(mmd::pma_pmd, c45::ctrl1, c45::ctrl1_reset))
      return detail::bus_failed<void>();
    for (std::uint32_t i = 0; i < reset_polls; ++i) {
      const auto v = read(mmd::pma_pmd, c45::ctrl1);
      if (!v)
        return detail::bus_failed<void>();
      if (!(*v & c45::ctrl1_reset)) {
        last_ = {};
        return {};
      }
    }
    return std::unexpected(error::reset_timeout);
  }

  // Auto-negotiation enabled and restarted in the AN MMD; unsupported without one (as
  // identify() found).
  std::expected<void, error> restart_autoneg() noexcept {
    if (!has(mmd::an))
      return std::unexpected(error::unsupported);
    const auto c = read(mmd::an, c45::ctrl1);
    if (!c)
      return detail::bus_failed<void>();
    if (!write(mmd::an, c45::ctrl1,
               static_cast<std::uint16_t>(*c | c45::an_ctrl_enable | c45::an_ctrl_restart)))
      return detail::bus_failed<void>();
    return {};
  }

  // PMA/PMD control 1 local loopback.
  std::expected<void, error> set_loopback(bool on) noexcept {
    const auto c = read(mmd::pma_pmd, c45::ctrl1);
    if (!c)
      return detail::bus_failed<void>();
    const auto v = static_cast<std::uint16_t>(on ? (*c | c45::ctrl1_pma_loopback)
                                                 : (*c & ~c45::ctrl1_pma_loopback));
    if (!write(mmd::pma_pmd, c45::ctrl1, static_cast<std::uint16_t>(v & ~c45::ctrl1_reset)))
      return detail::bus_failed<void>();
    return {};
  }

  // Up when the PMA/PMD and (if present) the PCS report receive link (each read twice:
  // the bits latch low) and, with auto-negotiation enabled, it completed. The speed is
  // PMA/PMD control 1's selection; clause 45 links are taken as full duplex.
  std::expected<link_status, error> status() noexcept {
    link_status s;
    const auto pma = latched(mmd::pma_pmd);
    if (!pma)
      return std::unexpected(pma.error());
    bool up = *pma;
    if (has(mmd::pcs)) {
      const auto pcs = latched(mmd::pcs);
      if (!pcs)
        return std::unexpected(pcs.error());
      up = up && *pcs;
    }
    if (has(mmd::an)) {
      const auto c = read(mmd::an, c45::ctrl1);
      const auto st = read(mmd::an, c45::stat1);
      if (!c || !st)
        return detail::bus_failed<link_status>();
      if (*c & c45::an_ctrl_enable) {
        s.autoneg = true;
        up = up && (*st & c45::an_stat_complete);
      }
    }
    if (!up)
      return link_status{};
    const auto ctrl = read(mmd::pma_pmd, c45::ctrl1);
    if (!ctrl)
      return detail::bus_failed<link_status>();
    s.mbps = c45_speed(*ctrl);
    if (s.mbps == 0)
      return link_status{};
    s.up = true;
    s.full_duplex = true;
    return s;
  }

  // As c22_phy's: while up, the PMA/PMD's latched bit is read once first, so a drop
  // between two calls is reported.
  std::expected<std::optional<link_status>, error> link_changed() noexcept {
    if (last_.up) {
      const auto b = read(mmd::pma_pmd, c45::stat1);
      if (!b)
        return std::unexpected(b.error());
      if (!(*b & c45::stat1_link)) {
        last_ = {};
        return std::optional<link_status>{link_status{}};
      }
    }
    const auto s = status();
    if (!s)
      return std::unexpected(s.error());
    if (*s == last_)
      return std::optional<link_status>{};
    last_ = *s;
    return std::optional<link_status>{*s};
  }

  [[nodiscard]] bool has(std::uint8_t devad) const noexcept { return devices_ & (1u << devad); }

  std::expected<std::uint16_t, error> read(std::uint8_t devad, std::uint16_t reg) noexcept {
    const auto v = bus_->read45(port_, devad, reg);
    if (!v)
      return std::unexpected(error::bus);
    return *v;
  }
  std::expected<void, error> write(std::uint8_t devad, std::uint16_t reg,
                                   std::uint16_t v) noexcept {
    if (!bus_->write45(port_, devad, reg, v))
      return std::unexpected(error::bus);
    return {};
  }

private:
  std::expected<bool, error> latched(std::uint8_t devad) noexcept {
    if (!read(devad, c45::stat1))
      return std::unexpected(error::bus);
    const auto v = read(devad, c45::stat1);
    if (!v)
      return std::unexpected(error::bus);
    return (*v & c45::stat1_link) != 0;
  }

  B* bus_;
  std::uint8_t port_;
  std::uint32_t devices_ = 0;
  link_status last_{};
};

// The interval between a composition's link polls (seconds): `base` while the PHY
// answers; after a poll that failed on the bus, twice the last interval, at most `cap`;
// back to `base` at the first answer. A stuck MDIO port costs a MAC its bounded wait per
// failed frame (gem_mdio: up to 100,000 status reads, 10 to 20 ms on silicon), so polling
// one every second would spend that every second, forever; backing off bounds it to one
// such wait per `cap` seconds.
struct poll_backoff {
  std::uint32_t base = 1, cap = 64;
  std::uint32_t interval = 1;

  constexpr void answered() noexcept { interval = base; }
  constexpr void failed() noexcept { interval = interval >= cap / 2 ? cap : interval * 2; }
};

} // namespace vtr::phy
