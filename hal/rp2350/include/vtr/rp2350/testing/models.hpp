// Register models of the RP2350's timer (datasheet 12.8) and GPIOs (chapter 9: IO_BANK0,
// PADS_BANK0 and the SIO GPIO registers), for tests and examples on a host. Not for images.
//
// timer_model: the 64-bit count advances `per_read` counts on every read of a count
// register, so a driver's read straddles time as on the chip; alarms arm on a write to
// ALARMn, fire (INTR) when the low word equals the alarm, and disarm (ARMED, Table 1347).
//
// gpio_model: each pin's level is computed from its pad (isolation latch, output
// disable, pulls), its function, the SIO output and enable, and what the outside world
// drives onto it; every change of a level is recorded, so a test counts the transitions
// a configuration made. Edge interrupts latch in INTR on input changes (9.5).
#pragma once

#include <array>
#include <cstdint>
#include <vector>
#include <vtr/rp2350/gpio.hpp>
#include <vtr/rp2350/testing/model_bus.hpp>
#include <vtr/rp2350/timer.hpp>

namespace vtr::rp2350::testing {

// The 64-bit timer and its alarms: `s.bus()` is the driver's bus.
class timer_model {
public:
  using sp = space<20>;
  sp s; // the block's registers
  std::uint64_t count = 0;
  std::uint64_t per_read = 1;
  std::array<std::uint32_t, 4> alarm{};

  timer_model() {
    namespace t = timer_regs;
    s.add<t::timehw>(0, nullptr, &w_timehw, this);
    s.add<t::timelw>(0);
    s.add<t::timehr>(0, &r_count, nullptr, this);
    s.add<t::timelr>(0, &r_count, nullptr, this);
    for (unsigned i = 0; i < 4; ++i)
      s.add(t::alarm0 + 4 * i, 4, regs::access::rw, 0, nullptr, &w_alarm, this);
    s.add<t::armed>(0);
    s.add<t::timerawh>(0, &r_count, nullptr, this);
    s.add<t::timerawl>(0, &r_count, nullptr, this);
    s.add<t::dbgpause>(6);
    s.add<t::pause>(0);
    s.add<t::locked>(0);
    s.add<t::source>(0);
    s.add<t::intr>(0);
    s.add<t::inte>(0);
    s.add<t::intf>(0);
    s.add<t::ints>(0, &r_ints, nullptr, this);
  }
  timer_model(const timer_model&) = delete;

  // Time passes: `counts` counts, alarms matching on the way.
  void advance(std::uint64_t counts) noexcept {
    if (counts == 0)
      return;
    // An armed alarm matches if its value is among the low words count + 1 .. count + counts.
    const auto first = static_cast<std::uint32_t>(count + 1);
    const auto armed = static_cast<std::uint32_t>(s.peek(0x020));
    for (unsigned a = 0; a < 4; ++a)
      if ((armed >> a) & 1u &&
          (counts > 0xffffffffull || std::uint32_t(alarm[a] - first) < counts)) {
        s.raise(0x03c, 1u << a);
        s.poke(0x020, s.peek(0x020) & ~(1u << a));
      }
    count += counts;
  }
  // As after a reset of the block.
  void reset() noexcept {
    namespace t = timer_regs;
    s.poke(t::dbgpause::offset, 6);
    for (const std::uint32_t cleared :
         {t::armed::offset, t::inte::offset, t::intr::offset, t::intf::offset, t::source::offset})
      s.poke(cleared, 0);
    count = 0;
  }

private:
  static timer_model& self(void* c) noexcept { return *static_cast<timer_model*>(c); }
  static std::uint64_t r_count(void* c, sp::slot& sl) noexcept {
    auto& m = self(c);
    m.advance(m.per_read);
    const bool hi = sl.offset == 0x008 || sl.offset == 0x024;
    return hi ? m.count >> 32 : m.count & 0xffffffffu;
  }
  static void w_timehw(void* c, sp::slot&, std::uint64_t v) noexcept {
    auto& m = self(c);
    m.count = (v << 32) | m.s.peek(0x004);
  }
  static void w_alarm(void* c, sp::slot& sl, std::uint64_t v) noexcept {
    auto& m = self(c);
    const unsigned a = (sl.offset - timer_regs::alarm0) / 4;
    m.alarm[a] = static_cast<std::uint32_t>(v);
    m.s.raise(0x020, 1u << a);
  }
  static std::uint64_t r_ints(void* c, sp::slot&) noexcept {
    auto& m = self(c);
    return (m.s.peek(0x03c) | m.s.peek(0x044)) & m.s.peek(0x040);
  }
};

// The pins, with their pads and what the world outside drives: make_gpio() (gpio_bus.hpp)
// gives the driver over it.
class gpio_model {
public:
  using io_space = space<128>;
  using pads_space = space<52>;
  using sio_space = space<20>;
  io_space io;
  pads_space pads;
  sio_space sio;

  // What drives a pin from outside: nothing (the pad's pull decides), low or high.
  enum class ext : std::uint8_t { none, low, high };
  std::array<ext, gpio_count> outside{};
  // What a peripheral function drives when selected (FUNCSEL other than SIO and NULL).
  std::array<int, gpio_count> peripheral_out{}; // -1 not driven, 0, 1
  std::array<bool, gpio_count> level{};
  // A pin's level became `level`.
  struct change {
    unsigned pin;
    bool level;
  };
  std::vector<change> changes;
  // Driving conflicts: the pin driven by the chip while the outside drives the other
  // level.
  unsigned contention = 0;

  gpio_model() {
    sio.aliases = false;
    for (unsigned p = 0; p < gpio_count; ++p) {
      io.add(gpio_regs::status(p), 4, regs::access::ro, 0, &r_status, nullptr, this);
      io.add(gpio_regs::ctrl(p), 4, regs::access::rw, 0x1f, nullptr, &w_any, this);
      pads.add(gpio_regs::pad(p), 4, regs::access::rw, 0x116, nullptr, &w_pad, this);
      peripheral_out[p] = -1;
    }
    pads.add(gpio_regs::voltage_select, 4, regs::access::rw, 0);
    for (unsigned i = 0; i < 6; ++i) {
      io.add(gpio_regs::intr0 + 4 * i, 4, regs::access::rw, 0, &r_intr, &w_intr, this);
      io.add(gpio_regs::proc0_inte0 + 4 * i, 4, regs::access::rw, 0);
      io.add(gpio_regs::proc0_intf0 + 4 * i, 4, regs::access::rw, 0);
      io.add(gpio_regs::proc0_ints0 + 4 * i, 4, regs::access::ro, 0, &r_ints, nullptr, this);
    }
    using namespace gpio_regs;
    sio.add(sio_in, 4, regs::access::ro, 0, &r_in, nullptr, this);
    sio.add(sio_hi_in, 4, regs::access::ro, 0, &r_in, nullptr, this);
    for (std::uint32_t off : {sio_out, sio_hi_out, sio_oe, sio_hi_oe})
      sio.add(off, 4, regs::access::rw, 0, nullptr, &w_any, this);
    for (std::uint32_t off : {sio_out_set, sio_hi_out_set, sio_out_clr, sio_hi_out_clr, sio_out_xor,
                              sio_hi_out_xor, sio_oe_set, sio_hi_oe_set, sio_oe_clr, sio_hi_oe_clr})
      sio.add(off, 4, regs::access::wo, 0, nullptr, &w_sio_alias, this);
    for (unsigned p = 0; p < gpio_count; ++p) {
      latched_[p] = pad_latch{false, false, false, true};
      level[p] = compute(p);
    }
  }
  gpio_model(const gpio_model&) = delete;
  // Conflicts, and the accesses that the registers refuse.
  [[nodiscard]] unsigned faults() const noexcept {
    return contention + io.faults() + pads.faults() + sio.faults();
  }

  void drive(unsigned pin, ext to) noexcept {
    outside[pin] = to;
    update();
  }
  // What a reset of the blocks leaves (RESETS): IO_BANK0's functions, edges and interrupts, and
  // PADS_BANK0's registers. That sets each pad's ISO, so a pad keeps what it was given before: an
  // output drives on, and one that was isolated already stays as it was (9.3, 9.7). When both are
  // reset at once, the pad is taken to close first. SIO keeps its registers.
  void reset(bool io_bank, bool pads_bank) noexcept {
    for (unsigned p = 0; p < gpio_count; ++p) {
      if (pads_bank) {
        if (!(pad_was_[p] & gpio_regs::pad_iso))
          latched_[p] = live(p);
        pads.poke(gpio_regs::pad(p), 0x116);
        pad_was_[p] = 0x116;
      }
      if (io_bank)
        io.poke(gpio_regs::ctrl(p), 0x1f);
    }
    for (std::uint32_t bank = 0; io_bank && bank < edges_.size(); ++bank) {
      edges_[bank] = 0;
      io.poke(gpio_regs::proc0_inte0 + 4 * bank, 0);
      io.poke(gpio_regs::proc0_intf0 + 4 * bank, 0);
    }
    update();
  }
  // SIO goes with the processors' part of the chip, which the watchdog resets: no output, all low.
  void reset_sio() noexcept {
    using namespace gpio_regs;
    for (const std::uint32_t bank : {sio_out, sio_hi_out, sio_oe, sio_hi_oe})
      sio.poke(bank, 0);
    update();
  }
  [[nodiscard]] std::uint32_t ctrl(unsigned pin) const noexcept {
    return static_cast<std::uint32_t>(io.peek(gpio_regs::ctrl(pin)));
  }
  [[nodiscard]] std::uint32_t pad(unsigned pin) const noexcept {
    return static_cast<std::uint32_t>(pads.peek(gpio_regs::pad(pin)));
  }
  // The pin's bit of a pair of SIO registers (`lo` for GPIO 0 to 31).
  [[nodiscard]] bool sio_bit(std::uint32_t lo, std::uint32_t hi, unsigned pin) const noexcept {
    return (sio.peek(pin < 32 ? lo : hi) >> (pin % 32)) & 1u;
  }
  [[nodiscard]] unsigned transitions(unsigned pin) const noexcept {
    unsigned n = 0;
    for (const change& c : changes)
      n += c.pin == pin;
    return n;
  }
  // The chip's own drive of a pin, as the pad presents it.
  [[nodiscard]] bool driven(unsigned pin) const noexcept { return drive_state(pin).oe; }

private:
  struct pad_latch {
    bool oe, out, pue, pde;
  };
  std::array<pad_latch, gpio_count> latched_ = [] { // after power-on: pulled down
    std::array<pad_latch, gpio_count> all{};
    all.fill({false, false, false, true});
    return all;
  }();
  std::array<std::uint32_t, 6> edges_{};

  [[nodiscard]] pad_latch live(unsigned p) const noexcept {
    const std::uint32_t pw = pad(p), f = ctrl(p) & gpio_regs::ctrl_funcsel_mask;
    pad_latch l{false, false, (pw & gpio_regs::pad_pue) != 0, (pw & gpio_regs::pad_pde) != 0};
    if (f == static_cast<std::uint32_t>(function::sio)) {
      l.oe = sio_bit(gpio_regs::sio_oe, gpio_regs::sio_hi_oe, p);
      l.out = sio_bit(gpio_regs::sio_out, gpio_regs::sio_hi_out, p);
    } else if (f != static_cast<std::uint32_t>(function::null) && peripheral_out[p] >= 0) {
      l.oe = true;
      l.out = peripheral_out[p] == 1;
    }
    if (pw & gpio_regs::pad_od)
      l.oe = false;
    return l;
  }
  [[nodiscard]] pad_latch drive_state(unsigned p) const noexcept {
    return (pad(p) & gpio_regs::pad_iso) ? latched_[p] : live(p);
  }
  [[nodiscard]] bool compute(unsigned p) const noexcept {
    const pad_latch d = drive_state(p);
    if (d.oe)
      return d.out;
    if (outside[p] != ext::none)
      return outside[p] == ext::high;
    if (d.pue && !d.pde)
      return true;
    if (d.pde && !d.pue)
      return false;
    return level[p]; // no pull, or the bus keeper: the pin keeps its level
  }
  void update() noexcept {
    for (unsigned p = 0; p < gpio_count; ++p) {
      const pad_latch d = drive_state(p);
      if (d.oe && outside[p] != ext::none && d.out != (outside[p] == ext::high))
        ++contention;
      const bool now = compute(p);
      if (now != level[p]) {
        // An input edge latches in INTR (9.5) when the pad's input is enabled.
        if (pad(p) & gpio_regs::pad_ie)
          edges_[p / 8] |= (now ? 8u : 4u) << (4 * (p % 8));
        level[p] = now;
        changes.push_back({p, now});
      }
    }
  }

  static gpio_model& self(void* c) noexcept { return *static_cast<gpio_model*>(c); }
  static void w_any(void* c, regs::sim_space<128>::slot&, std::uint64_t) noexcept {
    self(c).update();
  }
  static void w_any(void* c, regs::sim_space<20>::slot&, std::uint64_t) noexcept {
    self(c).update();
  }
  static void w_pad(void* c, regs::sim_space<52>::slot& s, std::uint64_t) noexcept {
    auto& m = self(c);
    const unsigned p = (s.offset - 4) / 4;
    // Setting ISO latches what the pad is presented now (9.7); its live state was the
    // value before this write.
    if (s.value & gpio_regs::pad_iso) {
      if (!(m.pad_was_[p] & gpio_regs::pad_iso))
        m.latched_[p] = m.live_with_pad(p, m.pad_was_[p]);
    }
    m.pad_was_[p] = static_cast<std::uint32_t>(s.value);
    m.update();
  }
  [[nodiscard]] pad_latch live_with_pad(unsigned p, std::uint32_t pw) noexcept {
    const auto keep = pads.peek(gpio_regs::pad(p));
    pads.poke(gpio_regs::pad(p), pw);
    const pad_latch l = live(p);
    pads.poke(gpio_regs::pad(p), keep);
    return l;
  }
  std::array<std::uint32_t, gpio_count> pad_was_ = [] {
    std::array<std::uint32_t, gpio_count> a{};
    a.fill(0x116);
    return a;
  }();
  static void w_sio_alias(void* c, regs::sim_space<20>::slot& s, std::uint64_t v) noexcept {
    auto& m = self(c);
    using namespace gpio_regs;
    const std::uint32_t off = s.offset;
    const bool hi = (off & 4) != 0;
    const std::uint32_t target =
        off >= sio_oe_set ? (hi ? sio_hi_oe : sio_oe) : (hi ? sio_hi_out : sio_out);
    const std::uint32_t kind = off >= sio_oe_set ? off - sio_oe_set : off - sio_out_set;
    std::uint64_t t = m.sio.peek(target);
    if (kind < 8)
      t |= v;
    else if (kind < 16)
      t &= ~v;
    else
      t ^= v;
    m.sio.poke(target, t);
    m.update();
  }
  static std::uint64_t r_in(void* c, regs::sim_space<20>::slot& s) noexcept {
    auto& m = self(c);
    const unsigned first = s.offset == gpio_regs::sio_in ? 0 : 32;
    std::uint64_t v = 0;
    for (unsigned p = first; p < gpio_count && p < first + 32; ++p)
      if ((m.pad(p) & gpio_regs::pad_ie) && m.level[p])
        v |= std::uint64_t{1} << (p - first);
    return v;
  }
  static std::uint64_t r_status(void* c, regs::sim_space<128>::slot& s) noexcept {
    auto& m = self(c);
    const unsigned p = s.offset / 8;
    const pad_latch d = m.drive_state(p);
    return (m.level[p] ? gpio_regs::status_infrompad : 0) | (d.oe ? 1u << 13 : 0) |
           (d.out ? 1u << 9 : 0);
  }
  [[nodiscard]] std::uint32_t raw(unsigned reg) const noexcept {
    std::uint32_t v = edges_[reg];
    for (unsigned i = 0; i < 8; ++i) {
      const unsigned p = reg * 8 + i;
      if (p < gpio_count && (pad(p) & gpio_regs::pad_ie))
        v |= (level[p] ? 2u : 1u) << (4 * i);
    }
    return v;
  }
  static std::uint64_t r_intr(void* c, regs::sim_space<128>::slot& s) noexcept {
    return self(c).raw((s.offset - gpio_regs::intr0) / 4);
  }
  static void w_intr(void* c, regs::sim_space<128>::slot& s, std::uint64_t v) noexcept {
    auto& m = self(c);
    const unsigned r = (s.offset - gpio_regs::intr0) / 4;
    m.edges_[r] &= ~(static_cast<std::uint32_t>(v) & 0xccccccccu); // edges are W1C, levels RO
    s.value = 0;
  }
  static std::uint64_t r_ints(void* c, regs::sim_space<128>::slot& s) noexcept {
    auto& m = self(c);
    const unsigned r = (s.offset - gpio_regs::proc0_ints0) / 4;
    return (m.raw(r) | m.io.peek(gpio_regs::proc0_intf0 + 4 * r)) &
           m.io.peek(gpio_regs::proc0_inte0 + 4 * r);
  }
};

} // namespace vtr::rp2350::testing
