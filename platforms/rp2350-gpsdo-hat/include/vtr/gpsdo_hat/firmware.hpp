// The GPSDO HAT firmware (plan/adhoc/gpsdo-hat.md item F3): the composition of the
// measurement core, the device drivers, the receiver's and the host's protocols and the
// outputs' seam, over a board. The board is the only thing that differs between the
// RP2350 image (rp2350_board.hpp: the chip's SPI, I2C, UART, PIO and DMA), the same
// board over the chip's register models, and the simulated twin (tests/twin.hpp: the
// L8 clock model behind the drivers' register models).
//
// The run loop, one call per event the board reports (no threads, no coroutines: the
// single core runs it in order):
//   start()               bring the devices up: the OCXO's power (when the board allows
//                         it: interfaces.md, only after the Pi has booted), both DACs to
//                         the stored centre, both AS6500s configured and started, RSTIDX
//                         released (the PIO count of reference index 0 recorded), the three
//                         TMP117s probed and set converting once a second. A device that
//                         did not answer is retried at the next second's end.
//   service_converters()  on an AS6500's INTERRUPT: drains it, and pairs each result with
//                         its input's next coarse window from the PIO, in order; a result
//                         without a window is dropped and counted
//   service_receiver()    bytes from the receiver's UART into its framer
//   service_host()        the Pi's bytes: each $PVTRC line done and answered
//   end_second()          after the receiver's report of the second's PPS: the second's
//                         samples through the loop, the codes to the DACs, the outputs'
//                         controller, the host's messages; windows left unpaired are
//                         discarded, so a lost result costs one second's pairing at most. A
//                         converter that gave no result in the whole second is asked for its
//                         settings: one that lost its supply alone has none, and is started
//                         again at once, with a new reference index 0 for both
//
// The board (concept hat_board): its SPI devices (`tdc1`, `tdc2`, `dac_coarse`,
// `dac_fine`, of type `B::spi`), its I2C devices (`sensor[3]`: the TMP117s at 0x48 by the
// OCXO, 0x49 by the TCXO, 0x4A by the reference, of type `B::i2c`), a `delay`, and the
// operations below.
#pragma once

#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <utility>

#include <vtr/gpsdo_hat/commands.hpp>
#include <vtr/gpsdo_hat/config.hpp>
#include <vtr/gpsdo_hat/host.hpp>
#include <vtr/gpsdo_hat/measurement.hpp>
#include <vtr/gpsdo_hat/outputs.hpp>
#include <vtr/gpsdo_hat/receiver.hpp>
#include <vtr/nmea/fields.hpp>
#include <vtr/sciosense/as6500.hpp>
#include <vtr/serial_bus/serial_bus.hpp>
#include <vtr/ti/dac8830.hpp>
#include <vtr/ti/tmp117.hpp>

namespace vtr::gpsdo_hat {

template <class B>
concept hat_board =
    serial_bus::spi_endpoint<typename B::spi> && serial_bus::i2c_endpoint<typename B::i2c> &&
    serial_bus::delay<typename B::delay_type> &&
    requires(B& b, input in, std::span<std::uint8_t> rx, std::string_view text,
             std::span<const std::byte> frame, bool on) {
      { b.tdc1 } -> std::same_as<typename B::spi&>;
      { b.tdc2 } -> std::same_as<typename B::spi&>;
      { b.dac_coarse } -> std::same_as<typename B::spi&>;
      { b.dac_fine } -> std::same_as<typename B::spi&>;
      { b.sensor[0] } -> std::same_as<typename B::i2c&>;
      { b.delay } -> std::same_as<typename B::delay_type&>;
      // The next coarse window the PIO captured for an input, oldest first.
      { b.window(in) } noexcept -> std::same_as<std::optional<gpsdo::coarse_window>>;
      // Drops every window not yet taken (the second's end).
      { b.clear_windows() } noexcept;
      // Pulses RSTIDX; returns the PIO count of reference index 0's edge.
      { b.release_rstidx() } noexcept -> std::same_as<std::int64_t>;
      { b.tdc_interrupt(1u) } noexcept -> std::same_as<bool>;
      // Bytes waiting from the receiver's UART, copied out.
      { b.receiver_read(rx) } noexcept -> std::same_as<std::size_t>;
      // Bytes waiting from the Pi's UART, copied out.
      { b.host_read(rx) } noexcept -> std::same_as<std::size_t>;
      // The Pi's UART at another rate, once the text given to host_text up to now and right
      // after this call has gone out. False, changing nothing, for a rate it cannot have.
      { b.host_baud(115'200u) } noexcept -> std::same_as<bool>;
      { b.host_text(text) } noexcept;
      { b.host_frame(frame) } noexcept;
      // Whether the OCXO may be powered (the Pi booted, enough supply).
      { b.may_power_ocxo() } noexcept -> std::same_as<bool>;
      { b.ocxo_power(on) } noexcept;
    };

inline constexpr hatproto::version_triple firmware_version{0, 1, 0};

struct firmware_counters {
  std::uint64_t unpaired = 0;      // converter results with no window, or from before index 0
  std::uint64_t drain_errors = 0;  // drains that a bus error or a MISO held low ended
  std::uint64_t dac_errors = 0;    // DAC writes a bus error ended (retried next second)
  std::uint64_t sensor_errors = 0; // temperature reads that failed
  std::uint64_t start_attempts = 0;
  std::uint64_t converter_restarts = 0; // converters found without their settings
  std::uint64_t converter_absent = 0;   // seconds in which a silent one did not answer either
  std::uint64_t commands_done = 0;      // the Pi's commands, by what came of them
  std::uint64_t commands_refused = 0;   // answered with ERR
  std::uint64_t commands_garbled = 0;   // $PVTRC lines that were none; not answered
};

template <hat_board Board, outputs_controller Outputs = no_outputs>
class firmware {
  using tdc_t = sciosense::as6500::tdc<typename Board::spi, typename Board::delay_type>;
  using dac_t = ti::dac8830::dac<typename Board::spi>;
  using sensor_t = ti::tmp117::sensor<typename Board::i2c, typename Board::delay_type>;

public:
  firmware(Board& b, const firmware_config& c, Outputs outputs = {}) noexcept
      : b_(&b), c_(c), outputs_(outputs), meas_(c),
        tdc_{tdc_t(b.tdc1, b.delay), tdc_t(b.tdc2, b.delay)}, dac_coarse_(b.dac_coarse),
        dac_fine_(b.dac_fine),
        sensor_{sensor_t(b.sensor[0], b.delay), sensor_t(b.sensor[1], b.delay),
                sensor_t(b.sensor[2], b.delay)},
        host_(c.status_every, firmware_version) {}

  // Brings up what is not up; true when everything is.
  bool start() noexcept {
    ++n_.start_attempts;
    if (!ocxo_on_ && b_->may_power_ocxo()) {
      b_->ocxo_power(true);
      ocxo_on_ = true;
    }
    write_dacs(meas_.actuator().last());
    bool converters = true;
    for (unsigned i = 0; i < 2; ++i)
      if (!tdc_[i].started()) {
        sciosense::as6500::config tc;
        tc.divisions = c_.converter.divisions;
        tc.refid_bits = c_.converter.refid_bits;
        converters = tdc_[i].start(tc).has_value() && converters;
      }
    if (converters && !indexed_) {
      // Both converters count reference periods from the same RSTIDX release.
      c_.converter.coarse_at_zero = b_->release_rstidx();
      meas_.set_coarse_at_zero(c_.converter.coarse_at_zero);
      service_converters(); // what the FIFOs still hold counts from another index 0: dropped
      b_->clear_windows();
      indexed_ = true;
    }
    for (unsigned i = 0; i < 3; ++i)
      if (!sensor_up_[i]) {
        ti::tmp117::config sc;
        sc.conversion_mode = ti::tmp117::mode::continuous;
        sc.cycle = 4; // 1 s
        sc.average = ti::tmp117::averaging::x8;
        sensor_up_[i] = sensor_[i].probe().has_value() && sensor_[i].configure(sc).has_value();
      }
    if (!hello_sent_) {
      host_.hello([this](std::span<const std::byte> f) { b_->host_frame(f); });
      hello_sent_ = true;
    }
    return up();
  }

  [[nodiscard]] bool up() const noexcept {
    return ocxo_on_ && indexed_ && tdc_[0].started() && tdc_[1].started() && sensor_up_[0] &&
           sensor_up_[1] && sensor_up_[2];
  }

  void service_converters() noexcept {
    for (unsigned t = 1; t <= 2; ++t) {
      tdc_t& d = tdc_[t - 1];
      if (!d.started() || !b_->tdc_interrupt(t))
        continue;
      const auto r = d.drain([this, t](unsigned ch, gpsdo::tdc_raw raw) {
        heard_[t - 1] = true;
        const input in = input_at(t, ch);
        const auto w = b_->window(in);
        if (!w || !indexed_) {
          ++n_.unpaired;
          return;
        }
        meas_.edge(in, raw, *w);
      });
      if (!r)
        ++n_.drain_errors;
    }
  }

  void service_receiver() noexcept {
    std::array<std::uint8_t, 128> buf{};
    for (;;) {
      const std::size_t n = b_->receiver_read(buf);
      if (n == 0)
        break;
      rx_.feed(std::span<const std::uint8_t>(buf.data(), n));
      if (n < buf.size())
        break;
    }
  }

  void service_host() noexcept {
    std::array<std::uint8_t, 64> buf{};
    const std::size_t n = b_->host_read(buf);
    from_pi_.feed(std::span<const std::uint8_t>(buf.data(), n),
                  [this](std::string_view line) { answer(line); });
  }

  // Whether the loop runs: the OCXO powered and both converters indexed. The sensors are
  // not needed (the loop runs without a temperature, the host is told).
  [[nodiscard]] bool running() const noexcept { return ocxo_on_ && indexed_; }

  const second_report& end_second() noexcept {
    if (!up())
      start();
    if (!running()) {
      b_->clear_windows();
      return meas_.last();
    }
    service_converters();
    service_receiver();
    std::array<std::optional<std::int16_t>, 3> raw{};
    for (unsigned i = 0; i < 3; ++i) {
      if (!sensor_up_[i])
        continue;
      const auto t = sensor_[i].read();
      if (t)
        raw[i] = t->raw;
      else
        ++n_.sensor_errors;
    }
    const double celsius = raw[0] ? static_cast<double>(*raw[0]) * 0.0078125 : __builtin_nan("");
    const second_report& r = meas_.end_second(rx_.take_qerr(), celsius);
    write_dacs(r.codes);
    b_->clear_windows();
    const outputs_report o = outputs_.second(outputs_input{r, meas_.readbacks()});
    host_status st;
    if (raw[0])
      st.ocxo_millicelsius = static_cast<std::int32_t>(*raw[0]) * 1000 / 128;
    else
      st.alarms |= hatproto::hat_alarm::temperature;
    if (r.codes.status == servo::two_dac_status::saturated_high ||
        r.codes.status == servo::two_dac_status::saturated_low)
      st.alarms |= hatproto::hat_alarm::efc_limit;
    st.coarse = static_cast<std::uint32_t>(r.codes.coarse);
    st.fine = static_cast<std::uint32_t>(r.codes.fine);
    host_.second(
        r, rx_.state(), o, st, [this](std::string_view s) { b_->host_text(s); },
        [this](std::span<const std::byte> f) { b_->host_frame(f); });
    ask_silent_converters();
    return r;
  }

  [[nodiscard]] const measurement& core() const noexcept { return meas_; }
  [[nodiscard]] const receiver_link& receiver() const noexcept { return rx_; }
  [[nodiscard]] const host_link& host() const noexcept { return host_; }
  [[nodiscard]] const firmware_counters& counters() const noexcept { return n_; }
  [[nodiscard]] const tdc_t& converter(unsigned tdc) const noexcept { return tdc_[tdc - 1]; }
  [[nodiscard]] Outputs& outputs() noexcept { return outputs_; }

private:
  // One line of the Pi's: done if it is a command, and answered with the command's name.
  void answer(std::string_view line) noexcept {
    const auto c = hatproto::parse_command(line);
    if (!c) {
      n_.commands_garbled += line.starts_with("$PVTRC") ? 1 : 0;
      return;
    }
    if (is_answer(*c))
      return;
    const std::string_view why_not = obey(*c);
    ++(why_not.empty() ? n_.commands_done : n_.commands_refused);
    const std::array<std::string_view, 2> said{why_not.empty() ? "OK" : "ERR", why_not};
    std::array<char, hatproto::max_sentence> text{};
    const auto size =
        hatproto::format_command(text, c->name, std::span(said).first(why_not.empty() ? 1 : 2));
    if (size)
      b_->host_text(std::string_view(text.data(), *size));
  }
  // Does it, or says why not (commands.hpp).
  std::string_view obey(const hatproto::command& c) noexcept {
    const std::string_view first = c.args[0], second = c.args[1];
    if (c.name == "OUTPUT") {
      if (c.arg_count != 2 || (second != "ON" && second != "OFF"))
        return refusal::argument;
      if (host_.send(first, second == "ON"))
        return {};
      return first == "OCXO10M" || first == "ENS10M" ? refusal::not_yet : refusal::argument;
    }
    if (c.name == "DELAY") {
      // Up to 100 us: a cable of 20 km.
      const auto ns = nmea::parse_decimal(first);
      const auto ps = ns && *ns ? (*ns)->at_scale(3) : std::nullopt;
      if (c.arg_count != 1 || !ps || *ps < 0 || *ps > 100'000'000)
        return refusal::argument;
      meas_.set_pps_delay(static_cast<double>(*ps) * 1e-12);
      return {};
    }
    if (c.name == "BAUD") {
      const auto rate = nmea::parse_uint(first);
      if (c.arg_count != 1 || !rate || !*rate ||
          (**rate != 115'200 && **rate != 230'400 && **rate != 460'800 && **rate != 921'600))
        return refusal::argument;
      return b_->host_baud(**rate) ? std::string_view{} : refusal::not_yet;
    }
    return c.name == "SURVEY" || c.name == "SAVE" ? refusal::not_yet : refusal::unknown;
  }

  // A converter without its settings measures nothing, and so does one without edges: only
  // the first is started again. The other converter goes on, but its index 0 is a new one.
  void ask_silent_converters() noexcept {
    bool lost = false;
    for (unsigned i = 0; i < 2; ++i) {
      if (std::exchange(heard_[i], false) || !tdc_[i].started())
        continue;
      const auto there = tdc_[i].check();
      if (there)
        continue;
      const bool restarted = there.error() == serial_bus::device_error::restarted;
      ++(restarted ? n_.converter_restarts : n_.converter_absent);
      lost = lost || restarted;
    }
    if (lost) {
      indexed_ = false;
      start();
    }
  }
  // Both codes every second, changed or not: the DAC8830 cannot be read back, so a latch
  // a cut-short word or a glitch left wrong is rewritten within a second.
  void write_dacs(const servo::two_dac_codes& codes) noexcept {
    if (!dac_coarse_.write(clamp16(codes.coarse)))
      ++n_.dac_errors;
    if (!dac_fine_.write(clamp16(codes.fine)))
      ++n_.dac_errors;
  }
  static constexpr std::uint16_t clamp16(std::int64_t c) noexcept {
    return static_cast<std::uint16_t>(c < 0 ? 0 : (c > 65535 ? 65535 : c));
  }

  Board* b_;
  firmware_config c_;
  [[no_unique_address]] Outputs outputs_;
  measurement meas_;
  std::array<tdc_t, 2> tdc_;
  dac_t dac_coarse_, dac_fine_;
  std::array<sensor_t, 3> sensor_;
  receiver_link rx_;
  host_link host_;
  command_lines from_pi_;
  firmware_counters n_{};
  std::array<bool, 3> sensor_up_{};
  std::array<bool, 2> heard_{}; // the converter gave a result since the last second's end
  bool ocxo_on_ = false, indexed_ = false, hello_sent_ = false;
};

} // namespace vtr::gpsdo_hat
