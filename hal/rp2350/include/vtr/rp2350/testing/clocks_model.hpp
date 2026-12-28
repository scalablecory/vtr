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
//   xin_live      the clock on XIN changed while a running clock used the XOSC or a PLL;
//   sys_stopped   clk_sys has no clock, so the chip stands still for good. When the rescue of
//                 8.1.5 is enabled and clk_ref runs, clk_sys goes there instead (`rescued`).
// The glitchless muxes take `switch_reads` reads of SELECTED to switch (it reads 0 in
// between, as the note under 8.1.3.2 says it may); a PLL locks `lock_reads` reads of CS
// after its VCO is powered, if its VCO is in range for the XIN clock; the XOSC counter
// runs down in `count_reads` reads if XIN has a clock and never otherwise.
#pragma once

#include <array>
#include <cstdint>
#include <vtr/core/panic.hpp>
#include <vtr/rp2350/clocks.hpp>
#include <vtr/rp2350/testing/model_bus.hpp>

namespace vtr::rp2350::testing {

// The clock tree: hand the model to rp2350::clocks as its chip, then ask what each clock runs
// at.
class clocks_model {
public:
  // The index into `glitch`, as the header comment explains each.
  enum glitch_kind : unsigned { aux_live, dirty_source, pll_live, xin_live, sys_stopped, kinds };
  using sp = space<20>;
  static constexpr std::uint64_t rosc_hz = 11'000'000;

  // The blocks' registers.
  sp clocks, xosc, pll_sys, pll_usb, resets, rosc;
  std::array<unsigned, kinds> glitch{};
  unsigned switch_reads = 2, lock_reads = 3, count_reads = 4, stable_reads = 2;
  std::uint32_t xin_hz = 12'000'000; // 0: nothing on XIN
  bool pll_never_locks = false;
  unsigned xin_changes = 0;
  bool rescued = false;           // clk_sys runs from clk_ref until CLEAR
  bool rosc_never_stable = false; // the ring oscillator does not start once it was stopped

  [[nodiscard]] unsigned glitches() const noexcept {
    unsigned n = 0;
    for (unsigned g : glitch)
      n += g;
    return n;
  }
  // The glitches, and the accesses that the registers refuse.
  [[nodiscard]] unsigned faults() const noexcept {
    return glitches() + clocks.faults() + xosc.faults() + pll_sys.faults() + pll_usb.faults() +
           resets.faults() + rosc.faults();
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
    clocks.add(c::resus_ctrl, 4, regs::access::rw, 0, nullptr, &w_rescue, this);
    rosc.add<rosc_regs::ctrl>(0xfabfa4, nullptr, &w_rosc_ctrl, this);
    rosc.add<rosc_regs::status>(0, &r_rosc_status, nullptr, this);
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

  // The registers of the block at `address` of rp2350::base. Panics for a block that the model
  // does not have.
  [[nodiscard]] sp::bus_type at(std::uintptr_t address) noexcept {
    switch (address) {
    case base::clocks:
      return clocks.bus();
    case base::xosc:
      return xosc.bus();
    case base::pll_sys:
      return pll_sys.bus();
    case base::pll_usb:
      return pll_usb.bus();
    case base::resets:
      return resets.bus();
    case base::rosc:
      return rosc.bus();
    }
    vtr::panic("clocks_model: a block that is not of the clock tree");
  }

  // The board switches the clock on XIN (the mux's select line).
  void set_xin(std::uint32_t hz) noexcept {
    ++xin_changes;
    if (xosc_in_use())
      ++glitch[xin_live];
    xin_hz = hz;
    sys_.reads_locked = usb_.reads_locked = 0; // both PLLs lose lock on a new reference
    look_at_sys();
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
  // Any code but DISABLE enables it (Table 638).
  [[nodiscard]] bool rosc_on() const noexcept { return ((reg(rosc, 0) >> 12) & 0xfff) != 0xd1e; }
  [[nodiscard]] bool rosc_stable() const noexcept {
    return rosc_on() && rosc_seen_ >= stable_reads;
  }
  [[nodiscard]] bool gen_running(std::uint32_t off) const noexcept {
    return (reg(clocks, off) & clocks_regs::ctrl_enabled) != 0;
  }
  [[nodiscard]] unsigned gen_aux(std::uint32_t off) const noexcept {
    return (reg(clocks, off) >> 5) & 7;
  }
  [[nodiscard]] std::uint64_t ref_hz() const noexcept {
    const std::uint64_t div = (reg(clocks, 0x034) >> 16) & 0xff;
    const std::uint64_t src = ref_src() == 2 ? xosc_hz() : rosc_now_hz();
    return src / (div ? div : 256);
  }
  [[nodiscard]] std::uint64_t xosc_hz() const noexcept { return xosc_on() ? xin_hz : 0; }
  [[nodiscard]] std::uint64_t rosc_now_hz() const noexcept { return rosc_stable() ? rosc_hz : 0; }
  [[nodiscard]] std::uint64_t sys_hz() const noexcept {
    if (sys_src() == 0 || rescued)
      return ref_hz();
    switch (sys_aux()) {
    case 0:
      return sys_.out_hz();
    case 1:
      return usb_.out_hz();
    case 2:
      return rosc_now_hz();
    case 3:
      return xosc_hz();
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
    const std::uint32_t div = (reg(clocks, clocks_regs::peri_div::offset) >> 16) & 3;
    const bool killed = (reg(clocks, 0x048) & clocks_regs::ctrl_kill) != 0;
    return gen_running(0x048) && gen_aux(0x048) == 0 && !killed ? sys_hz() / (div ? div : 4) : 0;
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
  unsigned rosc_seen_ = ~0u; // it runs from power-on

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
      return rosc_stable();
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

  // After each change of what clk_sys may come from.
  void look_at_sys() noexcept {
    if (sys_hz() != 0)
      return;
    if (!rescued && (reg(clocks, clocks_regs::resus_ctrl) & clocks_regs::resus_enable) != 0 &&
        ref_hz() != 0)
      rescued = true;
    else
      ++glitch[sys_stopped];
  }
  static void w_rescue(void* c, sp::slot& s, std::uint64_t) noexcept {
    auto& m = self(c);
    if ((s.value & clocks_regs::resus_clear) != 0)
      m.rescued = false;
    m.look_at_sys();
  }
  static void w_rosc_ctrl(void* c, sp::slot&, std::uint64_t) noexcept {
    auto& m = self(c);
    if (!m.rosc_on())
      m.rosc_seen_ = 0;
    m.look_at_sys();
  }
  static std::uint64_t r_rosc_status(void* c, sp::slot&) noexcept {
    auto& m = self(c);
    if (m.rosc_on() && !m.rosc_never_stable && m.rosc_seen_ < m.stable_reads)
      ++m.rosc_seen_;
    return m.rosc_stable() ? 1u << 31 : 0;
  }
  static void w_ref_ctrl(void* c, sp::slot& s, std::uint64_t) noexcept {
    auto& m = self(c);
    const auto now = static_cast<std::uint32_t>(s.value);
    const std::uint32_t old = m.ref_old_;
    m.ref_old_ = now;
    if (((now ^ old) >> 5 & 3) && (old & 3) == 1)
      ++m.glitch[aux_live];
    if ((now & 3) != (old & 3)) {
      if (((now & 3) == 2 && !m.xosc_stable()) || ((now & 3) == 0 && !m.rosc_stable()))
        ++m.glitch[dirty_source];
      m.ref_pending_ = m.switch_reads;
    }
    m.look_at_sys();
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
    m.look_at_sys();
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
  static void w_gen_ctrl(void* c, sp::slot& s, std::uint64_t written) noexcept;
  std::uint64_t& gen_old(std::uint32_t off) noexcept {
    return gen_old_[off == 0x048 ? 0 : off == 0x060 ? 1 : 2];
  }

  static void w_xosc_ctrl(void* c, sp::slot& s, std::uint64_t) noexcept;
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
  static void w_pll(void* c, sp::slot& s, std::uint64_t) noexcept;
  static void w_reset(void* c, sp::slot& s, std::uint64_t) noexcept;
  static std::uint64_t r_reset_done(void* c, sp::slot&) noexcept {
    return ~self(c).reg(self(c).resets, 0) & 0x1fffffff;
  }

  std::uint32_t ref_old_ = 0, sys_old_ = 2u << 5, xosc_ctrl_old_ = 0;
  std::array<std::uint64_t, 3> gen_old_{};
};

} // namespace vtr::rp2350::testing

#include <vtr/rp2350/testing/detail/clocks_model_impl.hpp>
