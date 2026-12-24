// Register models of CPRMAN (the clock manager) and the temperature sensor. Not for images.
//
// cprman_model: the general-purpose generators as the BCM2835 ARM Peripherals manual (6.3)
// describes them, the others and the PLLs at the offsets the device tree binding's clock
// table, Linux's clk-bcm2835 and QEMU's model use, starting at QEMU raspi3b's reset values
// (so a rate computed here is the one computed on QEMU). The manual's rules are checked:
// a write without the password is ignored and counted; DIV written, or SRC or MASH
// changed, while BUSY is set, or ENAB set in the same write that changes SRC or MASH, is a
// violation. BUSY follows ENAB: it clears `stop_reads` CTL reads after ENAB is cleared
// (never, with `stuck_busy`) and sets `start_reads` CTL reads after ENAB is set (never, with
// `never_runs`; at once by default). With `pin_carries` set, `exposed` counts writes to a
// generator while the pin it answers for carries the clock.
//
// thermal_model: CTL and STAT as the binding and QEMU have them. Out of reset (RSTB set,
// not powered down) STAT is VALID after `conversion_reads` STAT reads, with DATA the count
// for `temperature_mc` under the default coefficients; in reset it is never VALID.
#pragma once

#include <array>
#include <cstdint>
#include <vtr/bcm2835/cprman.hpp>
#include <vtr/bcm2835/thermal.hpp>
#include <vtr/regs/sim.hpp>

namespace vtr::bcm2835::testing {

// The clock manager: `s.bus()` is the bus of cprman<bus>, gen() a generator's state.
struct cprman_model {
  using space = regs::sim_space<64>;
  space s;
  // A generator's registers, and how far it is with starting or stopping.
  struct generator {
    std::uint32_t ctl_off = 0, ctl = 0, div = 0;
    unsigned stopping = 0; // CTL reads left before BUSY clears
    bool busy = false;
    unsigned starting = 0; // CTL reads left before BUSY sets
  };
  std::array<generator, 10> gens{};
  unsigned bad_passwords = 0, violations = 0, stop_reads = 3, start_reads = 0;
  bool stuck_busy = false, never_runs = false;
  bool (*pin_carries)(void*) = nullptr; // whether a pin has its clock function now
  void* pin_context = nullptr;
  unsigned exposed = 0;

  cprman_model() {
    namespace c = clocks;
    const std::uint32_t ctl[10][3] = {
        {c::gp0.ctl, 0x200, 0},       {c::gp1.ctl, 0, 0},           {c::gp2.ctl, 0, 0},
        {c::pcm.ctl, 0, 0},           {c::pwm.ctl, 0, 0},           {c::uart.ctl, 0x296, 0xa6ab},
        {c::emmc.ctl, 0x295, 0x6000}, {c::tsens.ctl, 0x91, 0xa000}, {c::timer.ctl, 0x291, 0x13333},
        {c::vpu.ctl, 0x245, 0x3000}};
    for (unsigned i = 0; i < 10; ++i) {
      gens[i] = {ctl[i][0], ctl[i][1] & ~cprman_regs::busy, ctl[i][2], 0,
                 (ctl[i][1] & cprman_regs::enab) != 0};
      s.add(ctl[i][0], 4, regs::access::rw, 0, &read_ctl, &write_ctl, this);
      s.add(ctl[i][0] + 4, 4, regs::access::rw, 0, &read_div, &write_div, this);
    }
    // QEMU raspi3b's PLLs at reset (with a 19.2 MHz crystal: A 2.25 GHz, C 2.4 GHz, D 2 GHz,
    // H off-prescaler 864 MHz, B powered down) and channels.
    plain(plls::a.cm, 0x8a);
    plain(plls::a.ctrl, 0x2103a);
    plain(plls::a.ana1, 0x144000);
    plain(plls::a.frac, 0x98000);
    plain(plls::b.cm, 0);
    plain(plls::b.ctrl, 0);
    plain(plls::b.ana1, 0);
    plain(plls::b.frac, 0);
    plain(plls::c.cm, 0x228);
    plain(plls::c.ctrl, 0x2103e);
    plain(plls::c.ana1, 0x144000);
    plain(plls::c.frac, 0x80000);
    plain(plls::d.cm, 0x20a);
    plain(plls::d.ctrl, 0x21034);
    plain(plls::d.ana1, 0x144000);
    plain(plls::d.frac, 0x15556);
    plain(plls::h.cm, 0);
    plain(plls::h.ctrl, 0x2102d);
    plain(plls::h.ana1, 0xc);
    plain(plls::h.frac, 0);
    namespace p = pll_channels;
    plain(p::plla_core.reg, 3);
    plain(p::plla_per.reg, 0);
    plain(p::pllb_arm.reg, 0);
    plain(p::pllc_core0.reg, 2);
    plain(p::pllc_core1.reg, 0x100);
    plain(p::pllc_core2.reg, 0x100);
    plain(p::pllc_per.reg, 2);
    plain(p::plld_core.reg, 4);
    plain(p::plld_per.reg, 4);
    plain(p::pllh_aux.reg, 4);
  }

  generator& gen(std::uint32_t ctl_off) {
    for (auto& g : gens)
      if (g.ctl_off == ctl_off || g.ctl_off + 4 == ctl_off)
        return g;
    return gens[0];
  }

private:
  // A register the driver only reads (a PLL's): writes are a violation (the firmware's).
  void plain(std::uint32_t off, std::uint32_t v) {
    s.add(
        off, 4, regs::access::rw, v, nullptr,
        [](void* c, space::slot&, std::uint64_t) noexcept {
          ++static_cast<cprman_model*>(c)->violations;
        },
        this);
  }
  void note_exposed() {
    if (pin_carries != nullptr && pin_carries(pin_context))
      ++exposed;
  }
  static cprman_model& self(void* c) { return *static_cast<cprman_model*>(c); }
  static std::uint64_t read_ctl(void* c, space::slot& sl) noexcept {
    auto& g = self(c).gen(sl.offset);
    if (g.busy && !(g.ctl & cprman_regs::enab) && !self(c).stuck_busy) {
      if (g.stopping == 0)
        g.busy = false;
      else
        --g.stopping;
    }
    if (!g.busy && (g.ctl & cprman_regs::enab) && !self(c).never_runs) {
      if (g.starting == 0)
        g.busy = true;
      else
        --g.starting;
    }
    return g.ctl | (g.busy ? cprman_regs::busy : 0);
  }
  static std::uint64_t read_div(void* c, space::slot& sl) noexcept {
    return self(c).gen(sl.offset).div;
  }
  static void write_ctl(void* c, space::slot& sl, std::uint64_t w) noexcept {
    auto& m = self(c);
    if ((w & 0xff000000u) != cprman_regs::password) {
      ++m.bad_passwords;
      return;
    }
    m.note_exposed();
    auto& g = m.gen(sl.offset);
    const auto v = static_cast<std::uint32_t>(w & 0x00ffffffu) & ~cprman_regs::busy;
    const std::uint32_t shape = cprman_regs::src_mask | cprman_regs::mash_mask;
    const bool reshaped = (v & shape) != (g.ctl & shape);
    if (reshaped && g.busy)
      ++m.violations;
    if (reshaped && (v & cprman_regs::enab))
      ++m.violations;
    const bool was_on = g.ctl & cprman_regs::enab;
    g.ctl = v;
    if (v & cprman_regs::enab) {
      g.busy = g.busy || (m.start_reads == 0 && !m.never_runs);
      g.starting = m.start_reads;
    } else if (was_on) {
      g.stopping = m.stop_reads;
    }
  }
  static void write_div(void* c, space::slot& sl, std::uint64_t w) noexcept {
    auto& m = self(c);
    if ((w & 0xff000000u) != cprman_regs::password) {
      ++m.bad_passwords;
      return;
    }
    m.note_exposed();
    auto& g = m.gen(sl.offset);
    if (g.busy)
      ++m.violations;
    g.div = static_cast<std::uint32_t>(w & 0x00ffffffu);
  }
};

// The temperature sensor of a BCM2837 at `temperature_mc`, thousandths of a degree.
struct thermal_model {
  using space = regs::sim_space<8>;
  space s;
  std::uint32_t ctl = 0, temperature_mc = 52'000;
  unsigned conversion_reads = 2, reads_since_start = 0, starts = 0;
  bool never_valid = false;
  thermal_model() {
    s.add(
        thermal_regs::ctl, 4, regs::access::rw, 0,
        [](void* c, space::slot&) noexcept -> std::uint64_t {
          return static_cast<thermal_model*>(c)->ctl;
        },
        [](void* c, space::slot&, std::uint64_t w) noexcept {
          auto& m = *static_cast<thermal_model*>(c);
          const auto v = static_cast<std::uint32_t>(w);
          if ((v & thermal_regs::rstb) && !(m.ctl & thermal_regs::rstb)) {
            ++m.starts;
            m.reads_since_start = 0;
          }
          m.ctl = v;
        },
        this);
    s.add(
        thermal_regs::stat, 4, regs::access::ro, 0,
        [](void* c, space::slot&) noexcept -> std::uint64_t {
          auto& m = *static_cast<thermal_model*>(c);
          const bool running = (m.ctl & thermal_regs::rstb) && !(m.ctl & thermal_regs::pwrdn);
          if (!running || m.never_valid || m.reads_since_start++ < m.conversion_reads)
            return 0;
          return m.data() | thermal_regs::valid;
        },
        nullptr, this);
  }
  // The count for temperature_mc on a BCM2837 (rounded to nearest).
  [[nodiscard]] std::uint32_t data() const {
    const thermal_coefficients k = thermal_bcm2837;
    const std::int64_t d = (std::int64_t{temperature_mc} - k.offset + k.slope / 2) / k.slope;
    return static_cast<std::uint32_t>(d) & thermal_regs::data_mask;
  }
};

} // namespace vtr::bcm2835::testing
