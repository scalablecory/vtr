// The device side of RP1's blocks for rp1_model (rp1_model.hpp): the interface every block
// model implements (`block_device`), an adapter for a regs::sim_space, and the endpoint's
// own blocks: SYSINFO, PCIE_CFG's MSI-X vector logic (RP1 Peripherals 6.1 Table 89, 6.2),
// CLOCKS_MAIN's generators and the three PLLs (clocks.hpp's layout). Not for images.
//
// Modelled: MSIX_CFG's ENABLE, TEST, IACK_EN and self-clearing IACK; INTSTATL/H as the
// sources' raw levels; an MSI on each rising edge of (source or TEST) while enabled and not
// masked by IACK (6.2), so a level that stays high without IACK_EN sends no second MSI,
// and one still high at IACK sends another. A PLL locks `lock_us` after it is powered with
// a feedback divider set, never with `never_lock`; a feedback divider written while the PLL
// is powered, and post dividers written while it is unlocked with them powered, are
// counted (RP2040 2.18.2's order). Not modelled: PCIE_CFG's link, PHY, power-management and
// DBI registers (stored, without effect), the frequency counter, the generators' glitchless
// switching time.
#pragma once

#include <array>
#include <cstdint>
#include <vtr/regs/sim.hpp>
#include <vtr/rp1/blocks.hpp>
#include <vtr/rp1/clocks.hpp>
#include <vtr/rp1/rp1.hpp>

namespace vtr::rp1::testing {

// One block's registers as the dispatcher reaches them: offsets are from the block's base
// in its normal view, accesses 32 bits. `peek` is a read without side effects (2.4's
// +0x1000 read, and the value an atomic write alias modifies).
class block_device {
public:
  virtual std::uint32_t read(std::uint32_t off) noexcept = 0;
  virtual void write(std::uint32_t off, std::uint32_t value) noexcept = 0;
  virtual std::uint32_t peek(std::uint32_t off) noexcept { return read(off); }

protected:
  block_device() = default;
  block_device(const block_device&) = default;
  block_device& operator=(const block_device&) = default;
  ~block_device() = default;
};

// A regs::sim_space as a block: its declared registers, access semantics, hooks and faults.
template <std::size_t Slots>
class sim_block final : public block_device {
public:
  regs::sim_space<Slots> space;
  std::uint32_t read(std::uint32_t off) noexcept override {
    return space.template read<std::uint32_t>(off);
  }
  void write(std::uint32_t off, std::uint32_t value) noexcept override {
    space.template write<std::uint32_t>(off, value);
  }
  std::uint32_t peek(std::uint32_t off) noexcept override {
    return static_cast<std::uint32_t>(space.peek(off));
  }
};

// SYSINFO: CHIP_ID and PLATFORM (ASIC).
class sysinfo_model final : public block_device {
public:
  std::uint32_t chip_id = chip_id_c0;
  std::uint32_t read(std::uint32_t off) noexcept override {
    return off == 0 ? chip_id : off == 4 ? 2u : 0u;
  }
  void write(std::uint32_t, std::uint32_t) noexcept override { ++writes; }
  unsigned writes = 0; // SYSINFO is read-only: a write is a driver bug
};

// PCIE_CFG: the MSI-X vector configuration. `fire(ctx, vector)` is called for each MSI the
// vector logic sends; rp1_model turns it into a message write through the MSI-X table.
class pcie_cfg_model final : public block_device {
public:
  using fire_fn = void (*)(void* ctx, unsigned vector) noexcept;
  fire_fn fire = nullptr;
  void* ctx = nullptr;

  // The device side: a source's level (an edge source is pulsed: raised, then lowered).
  void set_source(unsigned source, bool high) noexcept {
    if (source >= pcie_cfg::msix_cfg_count)
      return;
    level_[source] = high;
    evaluate(source);
  }
  [[nodiscard]] bool source(unsigned which) const noexcept {
    return which < level_.size() && level_[which];
  }
  [[nodiscard]] bool iack_masked(unsigned source) const noexcept {
    return source < mask_.size() && mask_[source];
  }
  [[nodiscard]] std::uint32_t cfg(unsigned vector) const noexcept { return cfg_[vector]; }

  std::uint32_t read(std::uint32_t off) noexcept override {
    if (off >= pcie_cfg::msix_cfg0 && off < pcie_cfg::intstat_low)
      return cfg_[(off - pcie_cfg::msix_cfg0) / 4];
    if (off == pcie_cfg::intstat_low || off == pcie_cfg::intstat_high) {
      std::uint32_t v = 0;
      const unsigned base = off == pcie_cfg::intstat_low ? 0 : 32;
      for (unsigned b = 0; b < 32; ++b)
        v |= (level_[base + b] ? 1u : 0u) << b;
      return v;
    }
    return off < other_.size() * 4 ? other_[off / 4] : 0;
  }
  void write(std::uint32_t off, std::uint32_t value) noexcept override {
    if (off >= pcie_cfg::msix_cfg0 && off < pcie_cfg::intstat_low) {
      const unsigned n = (off - pcie_cfg::msix_cfg0) / 4;
      cfg_[n] = value & ~pcie_cfg::iack & 0x7700fu; // FUNC, TC, IACK_EN, TEST, ENABLE
      if (value & pcie_cfg::iack)
        mask_[n] = false;
      ++cfg_writes;
      evaluate(n);
      return;
    }
    if (off == pcie_cfg::intstat_low || off == pcie_cfg::intstat_high) {
      ++read_only_writes;
      return;
    }
    if (off < other_.size() * 4)
      other_[off / 4] = value;
  }
  unsigned cfg_writes = 0, read_only_writes = 0;

private:
  void evaluate(unsigned v) noexcept {
    const bool input = (level_[v] || (cfg_[v] & pcie_cfg::test)) && (cfg_[v] & pcie_cfg::enable);
    const bool effective = input && !mask_[v];
    if (effective && !asserted_[v]) {
      if (cfg_[v] & pcie_cfg::iack_en)
        mask_[v] = true; // masked when it fires, until IACK
      if (fire)
        fire(ctx, v);
    }
    asserted_[v] = effective && !mask_[v];
  }
  std::array<std::uint32_t, pcie_cfg::msix_cfg_count> cfg_{};
  std::array<bool, pcie_cfg::msix_cfg_count> level_{}, mask_{}, asserted_{};
  std::array<std::uint32_t, 0x1b8 / 4> other_{}; // the registers stored without effect
};

// CLOCKS_MAIN: every register stored; a generator's SEL reads as the one-hot of its SRC.
// GPCLK_OE_CTRL (offset 0, bit n for GPCLKn: gpclk.hpp's reading) is watched: an output
// enabled while its generator is stopped, or a generator stopped or its divider or source
// changed while its output is enabled, is counted in `oe_glitches`.
class clocks_model final : public block_device {
public:
  unsigned oe_glitches = 0;

  std::uint32_t read(std::uint32_t off) noexcept override {
    for (unsigned g = 0; g < generator_count; ++g) {
      const std::uint32_t ctrl = info(static_cast<generator>(g)).ctrl;
      if (off == ctrl + gen_reg::sel)
        return 1u << (regs_[ctrl / 4] & gen_reg::ctrl_src_mask);
    }
    return off / 4 < regs_.size() ? regs_[off / 4] : 0;
  }
  void write(std::uint32_t off, std::uint32_t value) noexcept override {
    if (off / 4 >= regs_.size())
      return;
    for (unsigned n = 0; n < gp_outputs; ++n) {
      const std::uint32_t ctrl = info(static_cast<generator>(gp_first + n)).ctrl;
      const bool oe = (regs_[0] >> n & 1u) != 0;
      const bool running = (regs_[ctrl / 4] & gen_reg::ctrl_enable) != 0;
      if (off == 0 && (value >> n & 1u) != 0 && !oe && !running)
        ++oe_glitches; // enabled before its generator runs
      if (oe && off >= ctrl && off <= ctrl + gen_reg::div_frac && off != 0)
        ++oe_glitches; // the generator changed under an enabled output
    }
    regs_[off / 4] = value;
  }

private:
  static constexpr unsigned gp_first = static_cast<unsigned>(generator::gp0), gp_outputs = 6;
  std::array<std::uint32_t, 0x240 / 4> regs_{};
};

// One PLL. Time is the model's clock (microseconds), read through `now`.
class pll_model final : public block_device {
public:
  const std::uint64_t* now = nullptr;
  std::uint64_t lock_us = 200;
  bool never_lock = false;
  unsigned fbdiv_writes_powered = 0; // feedback divider written while the PLL ran
  unsigned postdiv_glitches = 0;     // post dividers changed while unlocked and powered

  [[nodiscard]] bool locked() const noexcept {
    return !never_lock && powered() && fbdiv_int_ != 0 && *now >= lock_at_;
  }
  std::uint32_t read(std::uint32_t off) noexcept override {
    switch (off) {
    case pll_reg::cs:
      return refdiv_ | (locked() ? pll_reg::cs_lock : 0u);
    case pll_reg::pwr:
      return pwr_;
    case pll_reg::fbdiv_int:
      return fbdiv_int_;
    case pll_reg::fbdiv_frac:
      return fbdiv_frac_;
    case pll_reg::prim:
      return prim_;
    case pll_reg::sec:
      return sec_;
    default:
      return 0;
    }
  }
  void write(std::uint32_t off, std::uint32_t value) noexcept override {
    switch (off) {
    case pll_reg::cs:
      refdiv_ = value & pll_reg::cs_refdiv_mask;
      break;
    case pll_reg::pwr:
      if (!powered() && !(value & (pll_reg::pwr_pd | pll_reg::pwr_vcopd)))
        lock_at_ = *now + lock_us; // powered up: lock takes lock_us
      pwr_ = value & pll_reg::pwr_all;
      break;
    case pll_reg::fbdiv_int:
    case pll_reg::fbdiv_frac:
      if (powered())
        ++fbdiv_writes_powered;
      (off == pll_reg::fbdiv_int ? fbdiv_int_ : fbdiv_frac_) = value;
      break;
    case pll_reg::prim:
      if (!locked() && !(pwr_ & pll_reg::pwr_postdivpd))
        ++postdiv_glitches;
      prim_ = value;
      break;
    case pll_reg::sec:
      sec_ = value;
      break;
    default:
      break;
    }
  }

private:
  [[nodiscard]] bool powered() const noexcept {
    return !(pwr_ & (pll_reg::pwr_pd | pll_reg::pwr_vcopd));
  }
  std::uint32_t refdiv_ = 1, pwr_ = pll_reg::pwr_all, fbdiv_int_ = 0, fbdiv_frac_ = 0, prim_ = 0,
                sec_ = 0;
  std::uint64_t lock_at_ = 0;
};

} // namespace vtr::rp1::testing
