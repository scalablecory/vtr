// A register model of the BCM2835 PWM block, written from the BCM2835 ARM Peripherals
// manual, chapter 9, in virtual time. It has the two channels' mark and space mode (MSEN 1,
// MODE 0, USEF 0); not the FIFO, its DMA, the serialiser or the spread-pulse mode. What it
// reads into the manual, which is silent on each:
// - A running channel loads RNG and DAT when its period ends; a channel starts, with what
//   they hold, when PWEN is set. With `immediate`, a write is in effect at once instead (a
//   period already longer than a new RNG ends there).
// - A stopped channel puts out SBIT, inverted by POLA; not inverted with `off_is_low`.
// - A write less than sync_clocks PWM clocks after the one before sets BERR, and the
//   register takes another value than the one written.
// Violations: a write while the PWM clock is stopped, a write under BERR's limit, a mode the
// model does not have, a period whose DAT is past its RNG.
// Faults: fail_writes (the next writes of RNG, DAT or CTL set BERR and are corrupted).
// Not for images.
#pragma once

#include <array>
#include <cstdint>
#include <utility>
#include <vector>
#include <vtr/bcm2835/pwm.hpp>
#include <vtr/bcm2835/testing/bsc_model.hpp> // vclock
#include <vtr/bcm2835/testing/clock_models.hpp>
#include <vtr/regs/sim.hpp>

namespace vtr::bcm2835::testing {

// The PWM block's two channels: `window.bus()` is the driver's bus, and each channel's `log`
// is the waveform it put out.
struct pwm_model {
  using space = regs::sim_space<8>;
  static constexpr std::uint32_t sync_clocks = 8;
  // Consecutive periods that were alike, as a channel put them out.
  struct periods {
    std::uint32_t range = 0, duty = 0;
    std::uint64_t count = 0;
  };
  // A channel: what its registers hold, the period it runs, and those it ran.
  struct channel {
    std::uint32_t range_reg = 32, duty_reg = 0; // RNG and DAT
    std::uint32_t range = 0, duty = 0;          // the running period's
    time::instant origin{};                     // the start the ticks count from
    std::uint64_t origin_ticks = 0;             // ticks from it to the running period's start
    std::vector<periods> log;
  };

  explicit pwm_model(cprman_model& clocks, std::uint32_t rate = 19'200'000)
      : clk(&clocks), hz(rate) {
    namespace r = pwm_regs;
    for (const std::uint32_t off : {r::ctl, r::sta, r::rng(0), r::dat(0), r::rng(1), r::dat(1)})
      window.add(off, 4, regs::access::rw, 0, &on_read, &on_write, this);
  }

  // Whether channel `number` (0 or 1) runs, and the level it puts out now.
  [[nodiscard]] bool on(std::uint32_t number) const noexcept {
    return (ctl >> (8 * number) & pwm_regs::ctl_pwen) != 0;
  }
  [[nodiscard]] bool level(std::uint32_t number) const noexcept {
    const bool pola = (ctl >> (8 * number) & pwm_regs::ctl_pola) != 0;
    if (!on(number))
      return pola && !off_is_low;
    const channel& c = ch[number];
    return (since_start(c) < c.duty) != pola;
  }
  // The end of a running period that will load something new.
  [[nodiscard]] time::instant next_due() const noexcept {
    time::instant due = time::instant::max();
    for (std::uint32_t n = 0; n < 2; ++n)
      if (on(n) && (ch[n].range != ch[n].range_reg || ch[n].duty != ch[n].duty_reg))
        if (const time::instant end = at(ch[n], ch[n].origin_ticks + ch[n].range); end < due)
          due = end;
    return due;
  }
  void advance_to(time::instant until) noexcept {
    if (until > clock.t)
      clock.t = until;
    for (std::uint32_t n = 0; n < 2; ++n)
      while (on(n) && at(ch[n], ch[n].origin_ticks + ch[n].range) <= clock.t)
        end_periods(n);
  }

  space window; // the registers
  vclock clock;
  cprman_model* clk;
  std::uint32_t hz;
  std::array<channel, 2> ch{};
  std::uint32_t ctl = 0, sta = 0;
  time::instant last_write{};
  bool wrote = false;
  bool immediate = false, off_is_low = false;
  unsigned violations = 0, fail_writes = 0;
  std::uint64_t writes = 0;

private:
  static pwm_model& self(void* p) { return *static_cast<pwm_model*>(p); }
  // Tick `ticks` after a channel's origin, rounded up.
  [[nodiscard]] time::instant at(const channel& c, std::uint64_t ticks) const noexcept {
    const std::uint64_t whole = ticks / hz, part = ticks % hz;
    return c.origin + time::nanoseconds(static_cast<std::int64_t>(
                          whole * 1'000'000'000u + (part * 1'000'000'000u + hz - 1) / hz));
  }
  // Ticks into the running period now.
  [[nodiscard]] std::uint64_t since_start(const channel& c) const noexcept {
    const auto ns = static_cast<std::uint64_t>((clock.t - c.origin).ns);
    const std::uint64_t ticks =
        ns / 1'000'000'000u * hz + ns % 1'000'000'000u * hz / 1'000'000'000u;
    return ticks - c.origin_ticks;
  }
  // The running period ends: it, and as many of the same as fit before now, are logged.
  void end_periods(std::uint32_t n) noexcept {
    channel& c = ch[n];
    std::uint64_t whole = 1;
    if (c.range == c.range_reg && c.duty == c.duty_reg) {
      whole = since_start(c) / c.range;
      whole = whole == 0 ? 1 : whole;
    }
    c.origin_ticks += whole * c.range;
    log(c, whole);
    load(c);
  }
  static void log(channel& c, std::uint64_t count) {
    if (!c.log.empty() && c.log.back().range == c.range && c.log.back().duty == c.duty)
      c.log.back().count += count;
    else
      c.log.push_back({c.range, c.duty, count});
  }
  void load(channel& c) noexcept {
    c.range = c.range_reg == 0 ? 1 : c.range_reg;
    c.duty = c.duty_reg;
    if (c.duty > c.range)
      ++violations;
  }

  static std::uint64_t on_read(void* p, space::slot& sl) noexcept {
    auto& m = self(p);
    return sl.offset == pwm_regs::ctl ? m.ctl : sl.offset == pwm_regs::sta ? m.sta : 0u;
  }
  static void on_write(void* p, space::slot& sl, std::uint64_t v64) noexcept {
    auto& m = self(p);
    auto v = static_cast<std::uint32_t>(v64);
    ++m.writes;
    if (!m.clk->gen(clocks::pwm.ctl).busy)
      ++m.violations;
    const auto gap =
        time::nanoseconds(static_cast<std::int64_t>(sync_clocks * 1'000'000'000ull / m.hz));
    bool bad = m.wrote && m.clock.t < m.last_write + gap;
    m.violations += bad ? 1 : 0;
    m.last_write = m.clock.t;
    m.wrote = true;
    if (sl.offset == pwm_regs::sta) {
      m.sta &= ~(v & pwm_regs::sta_berr);
      return;
    }
    if (m.fail_writes != 0) {
      --m.fail_writes;
      bad = true;
    }
    if (bad) {
      m.sta |= pwm_regs::sta_berr;
      v = sl.offset == pwm_regs::ctl ? 0u : v ^ 5u; // CTL: both channels stop
    }
    if (sl.offset == pwm_regs::ctl) {
      m.write_ctl(v);
      return;
    }
    m.write_channel(sl.offset, v);
  }
  void write_channel(std::uint32_t off, std::uint32_t v) noexcept {
    const std::uint32_t n = off >= pwm_regs::rng(1) ? 1 : 0;
    channel& c = ch[n];
    (off == pwm_regs::rng(n) ? c.range_reg : c.duty_reg) = v;
    if (immediate && on(n)) {
      const std::uint64_t into = since_start(c);
      load(c);
      if (into >= c.range) { // past the new end: a new period starts here
        c.origin_ticks += into;
        log(c, 1);
      }
    }
  }
  void write_ctl(std::uint32_t v) noexcept {
    const std::uint32_t old = std::exchange(ctl, v);
    for (std::uint32_t n = 0; n < 2; ++n) {
      const std::uint32_t mine = v >> (8 * n);
      if ((mine & pwm_regs::ctl_pwen) == 0)
        continue;
      if ((mine & (pwm_regs::ctl_mode | pwm_regs::ctl_usef)) != 0 ||
          (mine & pwm_regs::ctl_msen) == 0)
        ++violations;
      if ((old >> (8 * n) & pwm_regs::ctl_pwen) == 0) {
        ch[n].origin = clock.t;
        ch[n].origin_ticks = 0;
        load(ch[n]);
      }
    }
  }
};

} // namespace vtr::bcm2835::testing
