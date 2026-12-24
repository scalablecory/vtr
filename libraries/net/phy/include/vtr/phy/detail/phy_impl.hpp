// The bodies of phy.hpp's auto-negotiation resolution, find_c22, and c22_phy's and
// c45_phy's member functions (vtr/phy/phy.hpp, which declares them with their
// contracts). Part of phy.hpp, which includes it at its end; included first, it includes
// phy.hpp, which then finishes this file's definitions.
#pragma once

#include <vtr/phy/phy.hpp> // IWYU pragma: keep

namespace vtr::phy {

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

template <mdio_bus B>
std::expected<phy_id, error> c22_phy<B>::identify() noexcept {
  const auto r2 = answered(c22::id1);
  if (!r2)
    return std::unexpected(r2.error());
  const auto r3 = answered(c22::id2);
  if (!r3)
    return std::unexpected(r3.error());
  if (id_absent(*r2, *r3))
    return std::unexpected(error::absent);
  return decode_id(*r2, *r3);
}

template <mdio_bus B>
std::expected<void, error> c22_phy<B>::reset() noexcept {
  if (const auto before = answered(c22::bmcr); !before)
    return std::unexpected(before.error());
  if (!write(c22::bmcr, c22::bmcr_reset))
    return detail::bus_failed<void>();
  std::uint16_t last = 0;
  for (std::uint32_t i = 0; i < reset_polls; ++i) {
    const auto v = read(c22::bmcr); // all ones for a while is a PHY busy with its reset
    if (!v)
      return detail::bus_failed<void>();
    last = *v;
    if (!(last & c22::bmcr_reset)) {
      last_ = {};
      return {};
    }
  }
  return std::unexpected(last == detail::nobody ? error::absent : error::reset_timeout);
}

template <mdio_bus B>
std::expected<void, error> c22_phy<B>::start_autoneg(const advertisement& a) noexcept {
  const auto bmsr = answered(c22::bmsr);
  if (!bmsr)
    return std::unexpected(bmsr.error());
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
    const auto es = answered(c22::estatus);
    if (!es)
      return std::unexpected(es.error());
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
    const auto c = answered(c22::ctrl1000);
    if (!c)
      return std::unexpected(c.error());
    if (!write(c22::ctrl1000,
               static_cast<std::uint16_t>((*c & ~(c22::ctrl1000_fd | c22::ctrl1000_hd)) | gig)))
      return detail::bus_failed<void>();
  }
  const auto bmcr = answered(c22::bmcr);
  if (!bmcr)
    return std::unexpected(bmcr.error());
  const auto v = static_cast<std::uint16_t>(
      (*bmcr & ~(c22::bmcr_power_down | c22::bmcr_isolate | c22::bmcr_reset)) |
      c22::bmcr_an_enable | c22::bmcr_an_restart);
  if (!write(c22::bmcr, v))
    return detail::bus_failed<void>();
  return {};
}

template <mdio_bus B>
std::expected<void, error> c22_phy<B>::force(std::uint32_t mbps, bool full_duplex) noexcept {
  const auto bmsr = answered(c22::bmsr);
  if (!bmsr)
    return std::unexpected(bmsr.error());
  std::uint16_t need = 0;
  if (mbps == 10)
    need = full_duplex ? c22::bmsr_10_fd : c22::bmsr_10_hd;
  else if (mbps == 100)
    need = full_duplex ? c22::bmsr_100x_fd : c22::bmsr_100x_hd;
  if (need == 0 || !(*bmsr & need))
    return std::unexpected(error::unsupported);
  const auto bmcr = answered(c22::bmcr);
  if (!bmcr)
    return std::unexpected(bmcr.error());
  std::uint16_t v = *bmcr & (c22::bmcr_loopback);
  if (mbps == 100)
    v |= c22::bmcr_speed_lsb;
  if (full_duplex)
    v |= c22::bmcr_full_duplex;
  if (!write(c22::bmcr, v))
    return detail::bus_failed<void>();
  return {};
}

template <mdio_bus B>
std::expected<void, error> c22_phy<B>::set_loopback(bool on) noexcept {
  const auto bmcr = answered(c22::bmcr);
  if (!bmcr)
    return std::unexpected(bmcr.error());
  const auto v =
      static_cast<std::uint16_t>(on ? (*bmcr | c22::bmcr_loopback) : (*bmcr & ~c22::bmcr_loopback));
  if (!write(c22::bmcr, static_cast<std::uint16_t>(v & ~(c22::bmcr_reset | c22::bmcr_an_restart))))
    return detail::bus_failed<void>();
  return {};
}

template <mdio_bus B>
std::expected<link_status, error> c22_phy<B>::status() noexcept {
  // BMCR first: once its restart bit is found clear, what BMSR says is not of the time before.
  const auto bmcr = answered(c22::bmcr);
  if (!bmcr)
    return std::unexpected(bmcr.error());
  if (!read(c22::bmsr))
    return detail::bus_failed<link_status>();
  const auto bmsr = answered(c22::bmsr);
  if (!bmsr)
    return std::unexpected(bmsr.error());
  link_status s;
  if (!(*bmsr & c22::bmsr_link))
    return s;
  if (*bmcr & c22::bmcr_an_enable) {
    if ((*bmcr & c22::bmcr_an_restart) || !(*bmsr & c22::bmsr_an_complete))
      return s;
    const auto anar = answered(c22::anar);
    if (!anar)
      return std::unexpected(anar.error());
    const auto anlpar = answered(c22::anlpar);
    if (!anlpar)
      return std::unexpected(anlpar.error());
    std::uint16_t ctrl1000 = 0, stat1000 = 0;
    if (*bmsr & c22::bmsr_estatus) {
      const auto c = answered(c22::ctrl1000);
      if (!c)
        return std::unexpected(c.error());
      const auto st = answered(c22::stat1000);
      if (!st)
        return std::unexpected(st.error());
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

template <mdio_bus B>
std::expected<std::optional<link_status>, error> c22_phy<B>::link_changed() noexcept {
  if (last_.up) {
    const auto b = read(c22::bmsr); // all ones has the link bit: status() sees who is gone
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

template <mdio_bus B>
std::expected<std::uint16_t, error> c22_phy<B>::read(std::uint8_t reg) noexcept {
  const auto v = bus_->read(addr_, reg);
  if (!v)
    return std::unexpected(error::bus);
  return *v;
}

template <mdio_bus B>
std::expected<std::uint16_t, error> c22_phy<B>::answered(std::uint8_t reg) noexcept {
  const auto v = read(reg);
  if (!v || *v != detail::nobody)
    return v;
  const auto control = read(c22::bmcr);
  if (!control)
    return control;
  if (*control == detail::nobody)
    return std::unexpected(error::absent);
  return v;
}

template <mdio_bus B>
std::expected<void, error> c22_phy<B>::write(std::uint8_t reg, std::uint16_t v) noexcept {
  if (!bus_->write(addr_, reg, v))
    return std::unexpected(error::bus);
  return {};
}

template <mdio_bus B>
std::expected<std::uint8_t, error> find_c22(B& bus, std::uint8_t from) noexcept {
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

template <mdio45_bus B>
std::expected<c45_identity, error> c45_phy<B>::identify() noexcept {
  const auto d1 = answered(mmd::pma_pmd, c45::devs1);
  if (!d1)
    return std::unexpected(d1.error());
  const auto d2 = answered(mmd::pma_pmd, c45::devs2);
  if (!d2)
    return std::unexpected(d2.error());
  const auto i1 = answered(mmd::pma_pmd, c45::id1);
  if (!i1)
    return std::unexpected(i1.error());
  const auto i2 = answered(mmd::pma_pmd, c45::id2);
  if (!i2)
    return std::unexpected(i2.error());
  if (id_absent(*i1, *i2) || id_absent(*d1, *d2) || !(*d1 & (1u << mmd::pma_pmd)))
    return std::unexpected(error::absent);
  devices_ = std::uint32_t{*d1} | (std::uint32_t{*d2} << 16);
  return c45_identity{decode_id(*i1, *i2), devices_};
}

template <mdio45_bus B>
std::expected<void, error> c45_phy<B>::reset() noexcept {
  if (const auto before = answered(mmd::pma_pmd, c45::ctrl1); !before)
    return std::unexpected(before.error());
  if (!write(mmd::pma_pmd, c45::ctrl1, c45::ctrl1_reset))
    return detail::bus_failed<void>();
  std::uint16_t last = 0;
  for (std::uint32_t i = 0; i < reset_polls; ++i) {
    const auto v = read(mmd::pma_pmd, c45::ctrl1); // all ones: as in c22_phy::reset
    if (!v)
      return detail::bus_failed<void>();
    last = *v;
    if (!(last & c45::ctrl1_reset)) {
      last_ = {};
      return {};
    }
  }
  return std::unexpected(last == detail::nobody ? error::absent : error::reset_timeout);
}

template <mdio45_bus B>
std::expected<void, error> c45_phy<B>::identify_once() noexcept {
  if (devices_ == 0)
    if (const auto id = identify(); !id)
      return std::unexpected(id.error());
  return {};
}

template <mdio45_bus B>
std::expected<void, error> c45_phy<B>::restart_autoneg() noexcept {
  if (const auto known = identify_once(); !known)
    return known;
  if (!has(mmd::an))
    return std::unexpected(error::unsupported);
  const auto c = answered(mmd::an, c45::ctrl1);
  if (!c)
    return std::unexpected(c.error());
  if (!write(mmd::an, c45::ctrl1,
             static_cast<std::uint16_t>(*c | c45::an_ctrl_enable | c45::an_ctrl_restart)))
    return detail::bus_failed<void>();
  return {};
}

template <mdio45_bus B>
std::expected<void, error> c45_phy<B>::set_loopback(bool on) noexcept {
  const auto c = answered(mmd::pma_pmd, c45::ctrl1);
  if (!c)
    return std::unexpected(c.error());
  const auto v = static_cast<std::uint16_t>(on ? (*c | c45::ctrl1_pma_loopback)
                                               : (*c & ~c45::ctrl1_pma_loopback));
  if (!write(mmd::pma_pmd, c45::ctrl1, static_cast<std::uint16_t>(v & ~c45::ctrl1_reset)))
    return detail::bus_failed<void>();
  return {};
}

template <mdio45_bus B>
std::expected<link_status, error> c45_phy<B>::status() noexcept {
  if (const auto known = identify_once(); !known)
    return std::unexpected(known.error());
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
    const auto c = answered(mmd::an, c45::ctrl1);
    if (!c)
      return std::unexpected(c.error());
    const auto st = answered(mmd::an, c45::stat1);
    if (!st)
      return std::unexpected(st.error());
    if (*c & c45::an_ctrl_enable) {
      s.autoneg = true;
      up = up && !(*c & c45::an_ctrl_restart) && (*st & c45::an_stat_complete);
    }
  }
  if (!up)
    return link_status{};
  const auto ctrl = answered(mmd::pma_pmd, c45::ctrl1);
  if (!ctrl)
    return std::unexpected(ctrl.error());
  s.mbps = c45_speed(*ctrl);
  if (s.mbps == 0)
    return link_status{};
  s.up = true;
  s.full_duplex = true;
  return s;
}

template <mdio45_bus B>
std::expected<std::optional<link_status>, error> c45_phy<B>::link_changed() noexcept {
  if (last_.up) {
    const auto b = read(mmd::pma_pmd, c45::stat1); // all ones: as in c22_phy::link_changed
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

template <mdio45_bus B>
std::expected<std::uint16_t, error> c45_phy<B>::read(std::uint8_t devad,
                                                     std::uint16_t reg) noexcept {
  const auto v = bus_->read45(port_, devad, reg);
  if (!v)
    return std::unexpected(error::bus);
  return *v;
}

template <mdio45_bus B>
std::expected<std::uint16_t, error> c45_phy<B>::answered(std::uint8_t devad,
                                                         std::uint16_t reg) noexcept {
  const auto v = read(devad, reg);
  if (!v || *v != detail::nobody)
    return v;
  const auto control = read(devad, c45::ctrl1);
  if (!control)
    return control;
  if (*control == detail::nobody)
    return std::unexpected(error::absent);
  return v;
}

template <mdio45_bus B>
std::expected<void, error> c45_phy<B>::write(std::uint8_t devad, std::uint16_t reg,
                                             std::uint16_t v) noexcept {
  if (!bus_->write45(port_, devad, reg, v))
    return std::unexpected(error::bus);
  return {};
}

template <mdio45_bus B>
std::expected<bool, error> c45_phy<B>::latched(std::uint8_t devad) noexcept {
  if (!read(devad, c45::stat1))
    return std::unexpected(error::bus);
  const auto v = answered(devad, c45::stat1);
  if (!v)
    return std::unexpected(v.error());
  return (*v & c45::stat1_link) != 0;
}

} // namespace vtr::phy
