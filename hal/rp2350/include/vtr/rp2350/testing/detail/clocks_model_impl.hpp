// The longer register writes of clocks_model.hpp's model, which includes this file at its end. Not
// for images.
#pragma once

#include <cstdint>
#include <vtr/rp2350/clocks.hpp>
#include <vtr/rp2350/testing/clocks_model.hpp>

namespace vtr::rp2350::testing {

inline void clocks_model::w_gen_ctrl(void* c, sp::slot& s, std::uint64_t written) noexcept {
  auto& m = self(c);
  const std::uint64_t old = m.gen_old(s.offset);
  const bool running = old & clocks_regs::ctrl_enabled;
  if (running && ((written ^ old) & clocks_regs::ctrl_auxsrc_mask))
    ++m.glitch[aux_live];
  if ((written & clocks_regs::ctrl_enable) && !(old & clocks_regs::ctrl_enabled) &&
      !m.gen_aux_ok(s.offset, static_cast<unsigned>((written >> 5) & 7)))
    ++m.glitch[dirty_source];
  // The written value replaces the control bits; ENABLED is the generator's own.
  s.value =
      (written & ~std::uint64_t{clocks_regs::ctrl_enabled}) | (old & clocks_regs::ctrl_enabled);
  m.gen_old(s.offset) = s.value;
}

inline void clocks_model::w_xosc_ctrl(void* c, sp::slot& s, std::uint64_t) noexcept {
  auto& m = self(c);
  // An invalid code keeps the previous value (Table 631).
  const auto v = static_cast<std::uint32_t>(s.value);
  const std::uint32_t en = (v >> 12) & 0xfff, range = v & 0xfff;
  std::uint32_t keep = m.xosc_ctrl_old_;
  if (en == 0xfab || en == 0xd1e)
    keep = (keep & 0xfff) | (en << 12);
  if (range >= 0xaa0 && range <= 0xaa3)
    keep = (keep & ~0xfffu) | range;
  if (en == 0xd1e && m.xosc_in_use())
    ++m.glitch[xin_live];
  s.value = keep;
  m.xosc_ctrl_old_ = keep;
  if (!m.xosc_on())
    m.stable_seen_ = 0;
  m.look_at_sys();
}

inline void clocks_model::w_pll(void* c, sp::slot& s, std::uint64_t) noexcept {
  auto& p = *static_cast<pll*>(c);
  clocks_model& m = *p.m;
  const std::uint64_t old = s.offset == 0   ? p.cs_old
                            : s.offset == 4 ? p.pwr_old
                            : s.offset == 8 ? p.fb_old
                                            : p.prim_old;
  if (s.value != old && m.pll_in_use(&p))
    ++m.glitch[pll_live];
  (s.offset == 0   ? p.cs_old
   : s.offset == 4 ? p.pwr_old
   : s.offset == 8 ? p.fb_old
                   : p.prim_old) = s.value;
  // A new reference divider, feedback divider or VCO power: the VCO relocks. The post
  // dividers and their power are after the VCO and do not disturb it.
  const std::uint64_t vco_bits = s.offset == 0   ? 0x3f
                                 : s.offset == 4 ? (pll_regs::pwr_pd | pll_regs::pwr_vcopd)
                                 : s.offset == 8 ? 0xfff
                                                 : 0;
  if ((s.value ^ old) & vco_bits)
    p.reads_locked = 0;
  m.look_at_sys();
}

inline void clocks_model::w_reset(void* c, sp::slot& s, std::uint64_t) noexcept {
  auto& m = self(c);
  for (pll* p : {&m.sys_, &m.usb_}) {
    const unsigned bit = p == &m.sys_ ? 14 : 15;
    if ((s.value >> bit) & 1u) {
      if (m.pll_in_use(p))
        ++m.glitch[pll_live];
      // In reset: the registers return to their reset values.
      sp& r = p == &m.sys_ ? m.pll_sys : m.pll_usb;
      r.poke(0, 1);
      r.poke(4, 0x2d);
      r.poke(8, 0);
      r.poke(12, 0x77000);
      p->cs_old = 1;
      p->pwr_old = 0x2d;
      p->fb_old = 0;
      p->prim_old = 0x77000;
      p->reads_locked = 0;
    }
  }
  m.look_at_sys();
}

} // namespace vtr::rp2350::testing
