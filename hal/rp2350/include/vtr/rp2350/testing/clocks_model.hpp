// A register model of the RP2350's clock tree, written from datasheet chapter 8: the
// XOSC fed by a clock on XIN (8.2), both PLLs (8.6), the clk_ref, clk_sys, clk_peri,
// clk_usb and clk_adc generators (8.1) and the RESETS bits of the PLLs (7.5). Not for
// images.
//
// What it checks is the glitch rules of 8.1.3.2 and the PLL sequence of 8.6.4. Each
// event that would glitch or corrupt a running clock is counted in `glitches` with its
// kind:
//   aux_live      an aux mux changed while its generator or glitchless mux used it;
//   dirty_source  a running clock moved onto a source not yet usable (a PLL not locked or
//                 with its post dividers off, the XOSC not stable);
//   pll_live      a PLL reprogrammed, powered down or reset while a running clock used it;
//   xin_live      the clock on XIN changed while a running clock used the XOSC or a PLL.
// The glitchless muxes take `switch_reads` reads of SELECTED to switch (it reads 0 in
// between, as the note under 8.1.3.2 says it may); a PLL locks `lock_reads` reads of CS
// after its VCO is powered, if its VCO is in range for the XIN clock; the XOSC counter
// runs down in `count_reads` reads if XIN has a clock and never otherwise.
#pragma once

#include <array>
#include <cstdint>
#include <vtr/rp2350/clocks.hpp>
#include <vtr/rp2350/testing/model_bus.hpp>

namespace vtr::rp2350::testing {

// The clock tree: hand the five blocks' buses (`clocks.bus()` and so on) to clocks<bus>, then
// ask what each clock runs at.
class clocks_model {
public:
  // The index into `glitch`, as the header comment explains each.
  enum glitch_kind : unsigned { aux_live, dirty_source, pll_live, xin_live, kinds };
  using sp = space<20>;
  static constexpr std::uint64_t rosc_hz = 11'000'000;

  // The blocks' registers.
  sp clocks, xosc, pll_sys, pll_usb, resets;
  std::array<unsigned, kinds> glitch{};
  unsigned switch_reads = 2, lock_reads = 3, count_reads = 4, stable_reads = 2;
  std::uint32_t xin_hz = 12'000'000; // 0: nothing on XIN
  bool pll_never_locks = false;
  unsigned xin_changes = 0;
  // clk_sys stood still once and was moved to clk_ref (CLK_SYS_RESUS_CTRL), until CLEAR. A test
  // sets it: the model does not find it out.
  bool resused = false;

  [[nodiscard]] unsigned glitches() const noexcept {
    unsigned n = 0;
    for (unsigned g : glitch)
      n += g;
    return n;
  }

  clocks_model() {
    namespace c = clocks_regs;
    // The boot ROM's state: clk_sys from clk_ref, clk_ref from the ROSC (8.3.1), clk_peri
    // off, nothing on the PLLs.
    clocks.add<c::ref_ctrl>(0, nullptr, &w_ref_ctrl, this);
    clocks.add<c::ref_div>(1u << 16);
    clocks.add<c::ref_selected>(1, &r_ref_selected, nullptr, this);
    clocks.add<c::sys_ctrl>(2u << 5, nullptr, &w_sys_ctrl, this);
    clocks.add<c::sys_div>(1u << 16);
    clocks.add<c::sys_selected>(1, &r_sys_selected, nullptr, this);
    clocks.add<c::peri_ctrl>(0, &r_gen_ctrl, &w_gen_ctrl, this);
    clocks.add<c::peri_div>(1u << 16);
    clocks.add<c::usb_ctrl>(0, &r_gen_ctrl, &w_gen_ctrl, this);
    clocks.add<c::usb_div>(1u << 16);
    clocks.add<c::adc_ctrl>(0, &r_gen_ctrl, &w_gen_ctrl, this);
    clocks.add<c::adc_div>(1u << 16);
    // Kept only: sim_pico stops what a gate stops.
    for (const std::uint32_t gates : {c::wake_en0, c::wake_en1, c::sleep_en0, c::sleep_en1})
      clocks.add(gates, 4, regs::access::rw, 0xffff'ffff);
    clocks.add(c::resus_ctrl, 4, regs::access::rw, 0, nullptr, &w_resus, this);
    namespace x = xosc_regs;
    xosc.add<x::ctrl>(0, nullptr, &w_xosc_ctrl, this);
    xosc.add<x::status>(0, &r_xosc_status, nullptr, this);
    xosc.add<x::dormant>(0x77616b65);
    xosc.add<x::startup>(0);
    xosc.add<x::count>(0, &r_xosc_count, &w_xosc_count, this);
    for (pll* p : {&sys_, &usb_}) {
      sp& s = p == &sys_ ? pll_sys : pll_usb;
      p->m = this;
      s.add<pll_regs::cs>(1, &r_pll_cs, &w_pll, p);
      s.add<pll_regs::pwr>(0x2d, nullptr, &w_pll, p);
      s.add<pll_regs::fbdiv_int>(0, nullptr, &w_pll, p);
      s.add<pll_regs::prim>(0x77000, nullptr, &w_pll, p);
    }
    resets.add<resets_regs::reset>(0x1fffffff, nullptr, &w_reset, this);
    resets.add<resets_regs::wdsel>(0);
    resets.add<resets_regs::reset_done>(0, &r_reset_done, nullptr, this);
  }
  clocks_model(const clocks_model&) = delete;

  // The board switches the clock on XIN (the mux's select line).
  void set_xin(std::uint32_t hz) noexcept {
    ++xin_changes;
    if (xosc_in_use())
      ++glitch[xin_live];
    xin_hz = hz;
    sys_.reads_locked = usb_.reads_locked = 0; // both PLLs lose lock on a new reference
  }

  // --- the tree as it runs ---------------------------------------------------------------
  [[nodiscard]] std::uint32_t reg(const sp& block, std::uint32_t off) const noexcept {
    return static_cast<std::uint32_t>(block.peek(off));
  }
  [[nodiscard]] unsigned ref_src() const noexcept { return reg(clocks, 0x030) & 3; }
  [[nodiscard]] unsigned sys_src() const noexcept { return reg(clocks, 0x03c) & 1; }
  [[nodiscard]] unsigned sys_aux() const noexcept { return (reg(clocks, 0x03c) >> 5) & 7; }
  [[nodiscard]] bool xosc_on() const noexcept { return ((reg(xosc, 0) >> 12) & 0xfff) == 0xfab; }
  [[nodiscard]] bool xosc_stable() const noexcept {
    return xosc_on() && xin_hz != 0 && stable_seen_ >= stable_reads;
  }
  [[nodiscard]] bool gen_running(std::uint32_t off) const noexcept {
    return (reg(clocks, off) & clocks_regs::ctrl_enabled) != 0;
  }
  [[nodiscard]] unsigned gen_aux(std::uint32_t off) const noexcept {
    return (reg(clocks, off) >> 5) & 7;
  }
  [[nodiscard]] std::uint64_t ref_hz() const noexcept {
    const std::uint64_t div = (reg(clocks, 0x034) >> 16) & 0xff;
    const std::uint64_t src = ref_src() == 2 ? xin_hz : rosc_hz;
    return src / (div ? div : 256);
  }
  [[nodiscard]] std::uint64_t sys_hz() const noexcept {
    if (sys_src() == 0 || resused)
      return ref_hz();
    switch (sys_aux()) {
    case 0:
      return sys_.out_hz();
    case 1:
      return usb_.out_hz();
    case 2:
      return rosc_hz;
    case 3:
      return xin_hz;
    default:
      return 0;
    }
  }
  [[nodiscard]] std::uint64_t usb_hz() const noexcept {
    return gen_running(0x060) && gen_aux(0x060) == 0 ? usb_.out_hz() : 0;
  }
  [[nodiscard]] std::uint64_t adc_hz() const noexcept {
    return gen_running(0x06c) && gen_aux(0x06c) == 0 ? usb_.out_hz() : 0;
  }
  [[nodiscard]] std::uint64_t peri_hz() const noexcept {
    return gen_running(0x048) && gen_aux(0x048) == 0 ? sys_hz() : 0;
  }
  [[nodiscard]] bool pll_sys_locked() const noexcept { return sys_.locked(); }
  [[nodiscard]] bool pll_usb_locked() const noexcept { return usb_.locked(); }

private:
  struct pll {
    clocks_model* m = nullptr;
    unsigned reads_locked = 0;
    // The held values before each write, to see what a write changed.
    std::uint64_t cs_old = 1, pwr_old = 0x2d, fb_old = 0, prim_old = 0x77000;
    [[nodiscard]] const sp& regs() const noexcept {
      return this == &m->sys_ ? m->pll_sys : m->pll_usb;
    }
    [[nodiscard]] std::uint32_t r(std::uint32_t off) const noexcept {
      return static_cast<std::uint32_t>(regs().peek(off));
    }
    [[nodiscard]] bool held_in_reset() const noexcept {
      const unsigned bit = this == &m->sys_ ? 14 : 15;
      return (m->reg(m->resets, 0) >> bit) & 1u;
    }
    [[nodiscard]] std::uint64_t vco_hz() const noexcept {
      const std::uint32_t refdiv = r(0) & 0x3f, fbdiv = r(8) & 0xfff;
      return refdiv ? std::uint64_t{m->xin_hz} / refdiv * fbdiv : 0;
    }
    [[nodiscard]] bool vco_powered() const noexcept {
      return !held_in_reset() && (r(4) & (pll_regs::pwr_pd | pll_regs::pwr_vcopd)) == 0;
    }
    [[nodiscard]] bool can_lock() const noexcept {
      const std::uint64_t vco = vco_hz();
      return !m->pll_never_locks && vco_powered() && m->xin_hz != 0 && m->xosc_on() &&
             vco >= vco_min_hz && vco <= vco_max_hz && (r(8) & 0xfff) >= 16;
    }
    [[nodiscard]] bool locked() const noexcept {
      return can_lock() && reads_locked >= m->lock_reads;
    }
    [[nodiscard]] bool output_ok() const noexcept {
      return locked() && (r(4) & pll_regs::pwr_postdivpd) == 0;
    }
    [[nodiscard]] std::uint64_t out_hz() const noexcept {
      if (!output_ok())
        return 0;
      const std::uint32_t p1 = (r(12) >> 16) & 7, p2 = (r(12) >> 12) & 7;
      return p1 && p2 ? vco_hz() / (p1 * p2) : 0;
    }
  };
  pll sys_, usb_;
  unsigned ref_pending_ = 0, sys_pending_ = 0, stable_seen_ = 0, count_left_ = 0;

  // Who runs from what. A clock "uses" a source when the source reaches a running clock.
  [[nodiscard]] bool sys_uses_aux() const noexcept { return sys_src() == 1; }
  [[nodiscard]] bool pll_in_use(const pll* p) const noexcept {
    const unsigned want_sys = p == &sys_ ? 0 : 1; // clk_sys AUXSRC: 0 pll_sys, 1 pll_usb
    if (sys_uses_aux() && sys_aux() == want_sys)
      return true;
    // clk_peri AUXSRC 1 pll_sys, 2 pll_usb; clk_usb and clk_adc AUXSRC 0 pll_usb, 1 pll_sys.
    if (gen_running(0x048) && gen_aux(0x048) == (p == &sys_ ? 1u : 2u))
      return true;
    for (std::uint32_t off : {0x060u, 0x06cu})
      if (gen_running(off) && gen_aux(off) == (p == &sys_ ? 1u : 0u))
        return true;
    return false;
  }
  [[nodiscard]] bool xosc_in_use() const noexcept {
    if (ref_src() == 2 || (sys_uses_aux() && sys_aux() == 3))
      return true;
    for (std::uint32_t off : {0x048u, 0x060u, 0x06cu})
      if (gen_running(off) && gen_aux(off) == (off == 0x048 ? 4u : 3u))
        return true;
    return pll_in_use(&sys_) || pll_in_use(&usb_);
  }
  // Whether a source a running clock is about to use is clean.
  [[nodiscard]] bool sys_aux_ok(unsigned aux) const noexcept {
    switch (aux) {
    case 0:
      return sys_.output_ok();
    case 1:
      return usb_.output_ok();
    case 2:
      return true;
    case 3:
      return xosc_stable();
    default:
      return false;
    }
  }
  [[nodiscard]] bool gen_aux_ok(std::uint32_t off, unsigned aux) const noexcept {
    if (off == 0x048) // clk_peri: 0 clk_sys, 1 pll_sys, 2 pll_usb, 3 ROSC, 4 XOSC
      return aux == 0 || aux == 3 || (aux == 1 && sys_.output_ok()) ||
             (aux == 2 && usb_.output_ok()) || (aux == 4 && xosc_stable());
    // clk_usb, clk_adc: 0 pll_usb, 1 pll_sys, 2 ROSC, 3 XOSC
    return aux == 2 || (aux == 0 && usb_.output_ok()) || (aux == 1 && sys_.output_ok()) ||
           (aux == 3 && xosc_stable());
  }

  static clocks_model& self(void* c) noexcept { return *static_cast<clocks_model*>(c); }

  static void w_resus(void* c, sp::slot& s, std::uint64_t) noexcept {
    if ((s.value & clocks_regs::resus_clear) != 0)
      self(c).resused = false;
  }
  static void w_ref_ctrl(void* c, sp::slot& s, std::uint64_t) noexcept {
    auto& m = self(c);
    const auto now = static_cast<std::uint32_t>(s.value);
    const std::uint32_t old = m.ref_old_;
    m.ref_old_ = now;
    if (((now ^ old) >> 5 & 3) && (old & 3) == 1)
      ++m.glitch[aux_live];
    if ((now & 3) != (old & 3)) {
      if ((now & 3) == 2 && !m.xosc_stable())
        ++m.glitch[dirty_source];
      m.ref_pending_ = m.switch_reads;
    }
  }
  static std::uint64_t r_ref_selected(void* c, sp::slot&) noexcept {
    auto& m = self(c);
    if (m.ref_pending_) {
      --m.ref_pending_;
      return 0;
    }
    return 1u << m.ref_src();
  }
  static void w_sys_ctrl(void* c, sp::slot& s, std::uint64_t) noexcept {
    auto& m = self(c);
    const auto now = static_cast<std::uint32_t>(s.value);
    const std::uint32_t old = m.sys_old_;
    m.sys_old_ = now;
    if (((now ^ old) >> 5 & 7) && (old & 1) == 1)
      ++m.glitch[aux_live];
    if ((now & 1) != (old & 1)) {
      if ((now & 1) == 1 && !m.sys_aux_ok((now >> 5) & 7))
        ++m.glitch[dirty_source];
      m.sys_pending_ = m.switch_reads;
    }
  }
  static std::uint64_t r_sys_selected(void* c, sp::slot&) noexcept {
    auto& m = self(c);
    if (m.sys_pending_) {
      --m.sys_pending_;
      return 0;
    }
    return 1u << m.sys_src();
  }
  // ENABLED follows ENABLE one read later (the two source cycles of 8.1.3.2).
  static std::uint64_t r_gen_ctrl(void*, sp::slot& s) noexcept {
    const std::uint64_t v = s.value;
    s.value = (v & ~std::uint64_t{clocks_regs::ctrl_enabled}) |
              ((v & clocks_regs::ctrl_enable) ? clocks_regs::ctrl_enabled : 0);
    return v;
  }
  static void w_gen_ctrl(void* c, sp::slot& s, std::uint64_t written) noexcept {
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
  std::uint64_t& gen_old(std::uint32_t off) noexcept {
    return gen_old_[off == 0x048 ? 0 : off == 0x060 ? 1 : 2];
  }

  static void w_xosc_ctrl(void* c, sp::slot& s, std::uint64_t) noexcept {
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
  }
  static std::uint64_t r_xosc_status(void* c, sp::slot&) noexcept {
    auto& m = self(c);
    if (m.xosc_on() && m.xin_hz != 0 && m.stable_seen_ < m.stable_reads)
      ++m.stable_seen_;
    return (m.xosc_stable() ? 1u << 31 : 0) | (m.xosc_on() ? 1u << 12 : 0);
  }
  static void w_xosc_count(void* c, sp::slot&, std::uint64_t v) noexcept {
    self(c).count_left_ = v ? self(c).count_reads : 0;
  }
  static std::uint64_t r_xosc_count(void* c, sp::slot&) noexcept {
    auto& m = self(c);
    if (m.count_left_ == 0)
      return 0;
    if (m.xosc_on() && m.xin_hz != 0)
      --m.count_left_;
    return m.count_left_ ? 1 : 0;
  }

  static std::uint64_t r_pll_cs(void* c, sp::slot& s) noexcept {
    auto& p = *static_cast<pll*>(c);
    if (p.can_lock()) {
      if (p.reads_locked < p.m->lock_reads)
        ++p.reads_locked;
    } else {
      p.reads_locked = 0;
    }
    return (s.value & ~(std::uint64_t{1} << 31)) | (p.locked() ? std::uint64_t{1} << 31 : 0);
  }
  static void w_pll(void* c, sp::slot& s, std::uint64_t) noexcept {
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
  }

  static void w_reset(void* c, sp::slot& s, std::uint64_t) noexcept {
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
  }
  static std::uint64_t r_reset_done(void* c, sp::slot&) noexcept {
    return ~self(c).reg(self(c).resets, 0) & 0x1fffffff;
  }

  std::uint32_t ref_old_ = 0, sys_old_ = 2u << 5, xosc_ctrl_old_ = 0;
  std::array<std::uint64_t, 3> gen_old_{};
};

} // namespace vtr::rp2350::testing
