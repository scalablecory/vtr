// The firmware's simulated twin (plan/adhoc/gpsdo-hat.md item F4): the composition of
// firmware.hpp, unchanged, on a board whose devices are the drivers' register models
// (hal/sciosense's AS6500, hal/ti's DAC8830 and TMP117) on simulated SPI and I2C buses,
// behind which the L8 clock model (clocksim/hat.hpp) runs the HAT's clocks one second at a
// time:
//   - the second's converter results go into the AS6500 models' FIFOs in the order the
//     edges came, and their coarse windows into the PIO's queues; the firmware drains a
//     converter whenever a FIFO holds half its depth, as its INTERRUPT service would;
//   - the receiver's $PSTMPPSDATA (with the qErr of the second's pulse) and $PSTMUTC are
//     written by vtr::nmea's writer into the receiver UART's bytes;
//   - the TMP117 models' dies follow the twin's sensor nodes (to the register's LSB);
//   - the DAC models' latches are the codes the twin's EFC chain is driven by.
// Faults are the twin's (GNSS outage, receiver time jump, a stuck or empty converter, an
// OCXO frequency step, an ambient step) and the buses' (serial_bus::sim's injectors).
#pragma once

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <vtr/clocksim/hat.hpp>
#include <vtr/gpsdo_hat/firmware.hpp>
#include <vtr/hatproto/frame.hpp>
#include <vtr/nmea/writer.hpp>
#include <vtr/sciosense/testing/as6500_model.hpp>
#include <vtr/serial_bus/sim.hpp>
#include <vtr/ti/testing/dac8830_model.hpp>
#include <vtr/ti/testing/tmp117_model.hpp>

namespace vtr::gpsdo_hat::twin {

namespace sb = vtr::serial_bus;
using clocksim::hat_input;

constexpr input input_of(hat_input i) noexcept {
  switch (i) {
  case hat_input::gnss_pps:
    return input::gnss_pps;
  case hat_input::clk_out:
    return input::clk_out;
  case hat_input::tcxo:
    return input::tcxo;
  case hat_input::ocxo_pps:
    return input::ocxo_pps;
  case hat_input::pi_clock:
    return input::pi_clock;
  }
  return input::marker;
}

// The hardware: the HAT as designed (hat_defaults()), with a salvaged OCXO whose EFC gain
// is 15% below the 1 ppm/V the firmware assumes.
inline clocksim::hat_params hardware() {
  clocksim::hat_params p = clocksim::hat_defaults();
  p.efc_gain = 0.85e-6;
  return p;
}

// The unit's calibration as the firmware stores it: the PPS channel's delay (the twin's
// receiver bias and TDC1.1's delay, as a calibration against a reference would find), and
// the stored coarse centre from the factory's EFC voltage, 20 mV off (a year's aging,
// 1.7e-8 at the true gain: beyond the recentring trigger, so the coarse DAC has to move).
inline firmware_config unit_config(const clocksim::hat_params& p) {
  firmware_config c;
  c.pps_delay = p.receiver.bias + p.tdc[0].offset / static_cast<double>(p.reference_hz);
  const double a = c.coarse_weight;
  const double v = p.efc_nominal + 20e-3;
  c.coarse_centre =
      std::llround((v - (1 - a) * p.efc.vref * 32768.0 / 65536.0) / (a * p.efc.vref) * 65536.0);
  return c;
}

// SPI1's chip selects (interfaces.md: TDC1_CS_N, TDC2_CS_N, DACC_CS_N, DACF_CS_N).
inline constexpr unsigned cs_tdc1 = 0, cs_tdc2 = 1, cs_dac_coarse = 2, cs_dac_fine = 3;

class board {
public:
  using spi_bus = sb::sim::spi_controller<4>;
  using i2c_bus = sb::sim::i2c_controller<4>;
  using spi = sb::spi_device<spi_bus>;
  using i2c = sb::i2c_device<i2c_bus>;
  using delay_type = sb::sim::clock;

  board() noexcept
      : tdc1(spi_bus_, {cs_tdc1, sciosense::as6500::spi_mode_required, 20'000'000}),
        tdc2(spi_bus_, {cs_tdc2, sciosense::as6500::spi_mode_required, 20'000'000}),
        dac_coarse(spi_bus_, {cs_dac_coarse, ti::dac8830::spi_mode_required, 20'000'000}),
        dac_fine(spi_bus_, {cs_dac_fine, ti::dac8830::spi_mode_required, 20'000'000}),
        sensor{i2c(i2c_bus_, 0x48), i2c(i2c_bus_, 0x49), i2c(i2c_bus_, 0x4A)} {
    spi_bus_.attach(cs_tdc1, tdc_model[0]);
    spi_bus_.attach(cs_tdc2, tdc_model[1]);
    spi_bus_.attach(cs_dac_coarse, dac_model[0]);
    spi_bus_.attach(cs_dac_fine, dac_model[1]);
    for (std::uint8_t i = 0; i < 3; ++i)
      i2c_bus_.attach(static_cast<std::uint8_t>(0x48 + i), sensor_model[i]);
  }
  board(const board&) = delete;
  board& operator=(const board&) = delete;

  // The devices (before the endpoints, which point at the buses).
  delay_type delay;

private:
  spi_bus spi_bus_;
  i2c_bus i2c_bus_;

public:
  std::array<sciosense::testing::as6500_model, 2> tdc_model{
      sciosense::testing::as6500_model(delay), sciosense::testing::as6500_model(delay)};
  std::array<ti::testing::dac8830_model, 2> dac_model{};
  std::array<ti::testing::tmp117_model, 3> sensor_model{ti::testing::tmp117_model(delay),
                                                        ti::testing::tmp117_model(delay),
                                                        ti::testing::tmp117_model(delay)};
  spi tdc1, tdc2, dac_coarse, dac_fine;
  std::array<i2c, 3> sensor;

  // ---- the board's operations (hat_board) ----
  std::optional<gpsdo::coarse_window> window(input in) noexcept {
    auto& q = windows_[static_cast<std::size_t>(in)];
    if (q.empty())
      return std::nullopt;
    const gpsdo::coarse_window w = q.front();
    q.pop_front();
    return w;
  }
  void clear_windows() noexcept {
    for (auto& q : windows_) {
      discarded += q.size();
      q.clear();
    }
  }
  std::int64_t release_rstidx() noexcept {
    ++rstidx_releases;
    index_zero = now;
    return index_zero * 15; // PIO ticks in a reference period
  }
  bool tdc_interrupt(unsigned t) noexcept { return tdc_model[t - 1].interrupt_low(); }
  std::size_t receiver_read(std::span<std::uint8_t> out) noexcept {
    std::size_t n = 0;
    while (n < out.size() && rx_pos_ < rx_.size())
      out[n++] = static_cast<std::uint8_t>(rx_[rx_pos_++]);
    if (rx_pos_ == rx_.size()) {
      rx_.clear();
      rx_pos_ = 0;
    }
    return n;
  }
  std::size_t host_read(std::span<std::uint8_t> out) noexcept {
    std::size_t n = 0;
    while (n < out.size() && !from_pi_.empty()) {
      out[n++] = static_cast<std::uint8_t>(from_pi_.front());
      from_pi_.pop_front();
    }
    return n;
  }
  bool host_baud(std::uint32_t rate) noexcept {
    baud = rate;
    return true;
  }
  void host_text(std::string_view s) noexcept { text.emplace_back(s); }
  void host_frame(std::span<const std::byte> f) noexcept {
    frames.emplace_back(f.begin(), f.end());
  }
  bool may_power_ocxo() const noexcept { return pi_booted; }
  void ocxo_power(bool on) noexcept { ocxo_on = on; }

  // ---- the twin's side ----
  void add_window(input in, gpsdo::coarse_window w) {
    windows_[static_cast<std::size_t>(in)].push_back(w);
  }
  void receiver_bytes(std::string_view s) { rx_.append(s); }
  void pi_writes(std::string_view s) { from_pi_.insert(from_pi_.end(), s.begin(), s.end()); }
  spi_bus& spi_controller() noexcept { return spi_bus_; }
  i2c_bus& i2c_controller() noexcept { return i2c_bus_; }

  bool pi_booted = true;
  std::uint32_t baud = 115'200; // the rate the firmware asked for
  bool ocxo_on = false;
  // In reference periods since the PIO began to count: now, and when RSTIDX was last
  // released. The converters count from there.
  std::int64_t now = 0, index_zero = 0;
  std::uint64_t rstidx_releases = 0;
  std::uint64_t discarded = 0; // windows left unpaired at a second's end
  std::vector<std::string> text;
  std::vector<std::vector<std::byte>> frames;

private:
  std::array<std::deque<gpsdo::coarse_window>, input_count> windows_{};
  std::string rx_;
  std::size_t rx_pos_ = 0;
  std::deque<char> from_pi_;
};

// The receiver's sentences for one second of the twin, written as the LC99T does.
inline void receiver_sentences(const clocksim::hat_second& r, std::uint64_t gps_base,
                               std::string& out) {
  std::array<char, 256> buf{};
  {
    nmea::writer w(buf);
    w.address("PSTMPPSDATA");
    // OnOff, PPS_Valid, SyncValid, OutMode, RefTime (GPS), RefConst
    w.field(1).field(r.pps ? 1 : 0).field(r.pps ? 1 : 0).field(0).field(1).field(0);
    // PulseDuration, PulseDelay and the constellation delays (the specification's example)
    w.field(nmea::decimal{500000, 6}).field(0).field(350).field(305).field(357).field(841);
    w.field(0).field(r.pps ? 3 : 1).field(0).field(10).field(22667); // polarity .. ConstMask
    w.field(static_cast<std::uint64_t>(r.second % 1'000'000));       // RefSec
    w.field(r.pps ? 3 : 1).field(r.pps ? 15 : 0).field(18);          // FixStatus, UsedSats, leap
    w.field(0).field(0).field(0);                                    // the UTC deltas
    if (r.qerr_valid) // femtoseconds: the decimal is exact
      w.field(nmea::decimal{static_cast<std::int64_t>(r.qerr * 1e15), 15});
    else
      w.field_empty();
    w.field(nmea::decimal{6547397184, 2}).field(nmea::decimal{2600000536, 2}).field(4);
    const auto s = w.finish();
    if (s)
      out.append(*s);
  }
  {
    nmea::writer w(buf);
    w.address("PSTMUTC");
    const auto tod = static_cast<std::uint32_t>(r.second % 86400);
    nmea::utc_time t;
    t.hour = static_cast<std::uint8_t>(tod / 3600);
    t.minute = static_cast<std::uint8_t>(tod / 60 % 60);
    t.second = static_cast<std::uint8_t>(tod % 60);
    t.fraction_digits = 3;
    w.field(t).field(std::string_view("12122026"));
    w.field(gps_base + static_cast<std::uint64_t>(r.second)).field(18).field(2);
    const auto s = w.finish();
    if (s)
      out.append(*s);
  }
}

// The HAT, its board and its firmware, with the truth the output is judged against.
struct rig {
  clocksim::gpsdo_hat hat;
  board b;
  firmware<board> fw;
  std::uint64_t gps_base = 1'449'446'400; // 2025-12-12 00:00:00 GPS, about
  // Converter results the twin gave and the models refused (a FIFO full).
  std::uint64_t pushed = 0, dropped = 0;
  // The firmware's timescale is anchored at its first accepted PPS edge: the output's true
  // error is x_o - (x_o + e + channel delay at that edge) + its phase steps.
  bool anchored = false;
  double anchor = 0.0;
  double channel_delay;
  // How long the converters had counted when the simulation began, in reference periods: a
  // board does not start at a whole second of GPS, or of its own OCXO's pulse.
  std::int64_t before;

  rig(const clocksim::hat_params& p, std::uint64_t seed, const firmware_config& c,
      std::int64_t started_before = 0)
      : hat(p, seed), fw(b, c), channel_delay(p.tdc[0].offset / 1e7), before(started_before) {
    hat.write_dacs(0, 0); // power-up: both DACs at code 0 until the firmware's first write
    fw.start();
    sync_dacs();
  }
  rig(const rig&) = delete;

  void sync_dacs() noexcept { hat.write_dacs(b.dac_model[0].latch, b.dac_model[1].latch); }

  // One second of the twin through the firmware.
  const second_report& step() {
    const clocksim::hat_second& r = hat.step();
    for (std::size_t i = 0; i < 3; ++i)
      b.sensor_model[i].celsius = clocksim::tmp117_celsius(r.tmp117[i]);
    b.delay.advance(1'000'000);
    std::string s;
    receiver_sentences(r, gps_base, s);
    b.receiver_bytes(s);
    for (const clocksim::hat_event& e : r.events()) {
      const input in = input_of(e.input);
      const channel ch = channel_of(in);
      auto& m = b.tdc_model[ch.tdc - 1];
      if (m.level(ch.channel - 1) >= m.depth() / 2) // the INTERRUPT is served
        fw.service_converters();
      std::int64_t span = e.span;
      // The board opens the window for the clock that was agreed, whatever the Pi sends.
      if (const auto hz = fw.core().config().pi_clock_hz; in == input::pi_clock && hz > 0)
        span = static_cast<std::int64_t>(fw.core().config().system_hz / hz) + 4;
      b.add_window(in, {e.earliest + before * 15, span});
      const auto raw = gpsdo::decode_result(std::span<const std::uint8_t, 6>(e.result),
                                            fw.core().config().converter);
      if (!raw && raw.error() == gpsdo::capture_error::empty)
        continue; // the converter took no result
      const std::uint32_t index =
          (std::uint32_t{e.result[0]} << 16) | (std::uint32_t{e.result[1]} << 8) | e.result[2];
      const std::uint32_t refid =
          (index + static_cast<std::uint32_t>(before - b.index_zero)) & 0xffffff;
      const std::uint32_t stop =
          (std::uint32_t{e.result[3]} << 16) | (std::uint32_t{e.result[4]} << 8) | e.result[5];
      ++pushed;
      if (!m.stop(ch.channel - 1, refid, stop))
        ++dropped;
    }
    fw.service_converters();
    b.now = before + r.second * 10'000'000 + 1000; // the second's edges are behind
    const second_report& rep = fw.end_second();
    sync_dacs();
    if (!anchored && rep.loop.used) {
      anchored = true;
      anchor = r.truth.ocxo_phase + r.truth.pps_error + channel_delay;
    }
    return rep;
  }
  // The output's true error against GNSS time, s.
  [[nodiscard]] double error() const {
    return hat.last().truth.ocxo_phase - anchor + fw.core().loop().output_offset();
  }
};

} // namespace vtr::gpsdo_hat::twin
