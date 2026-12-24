// The ScioSense AS6500 four-channel time-to-digital converter on SPI (datasheet DS000640
// v4-00). Configuration, start and FIFO read-out; turning a result into time is
// vtr::gpsdo's (capture.hpp: decode_result, tdc_converter), which this driver uses to
// decode the result bytes.
//
//   config_image   the 17 configuration bytes for a config (section 7): pins and hits
//                  per STOP channel, REFCLK and RSTIDX pins, HIGH_RESOLUTION, the FIFO
//                  read modes, REFCLK_DIVISIONS; CFG6 to CFG16 are fixed values
//   start          spiopc_power (0x30), tPOR, spiopc_write_config (0x80) with the image,
//                  spiopc_read_config (0x40) of all 17 bytes compared with it, then
//                  spiopc_init (0x18) and tPOR (section 8.5.3 and the example of 9.5).
//                  A read-back of all zeros or all ones is wrong_id (nothing answers on
//                  MISO); any other difference is verify_failed, and init is not sent
//   restart        spiopc_init alone: measurement restarts, configuration and FIFOs kept
//   read_channel   one channel's six result bytes (spiopc_read_results 0x60 + 8 + 6(n-1))
//   drain          on INTERRUPT low: reads all four channels (one 24-byte burst from
//                  address 8) round after round until every one reads empty, at most
//                  `max_rounds` rounds; each result goes to the sink. 24 zero bytes are
//                  wrong_id: a MISO that is held low, not an edge on each channel
//   check          the 17 configuration bytes read back: whether the chip is still there,
//                  and still has what start gave it
//
// The SPI binding must be mode 1 (CPOL 0, CPHA 1; section 8.5.1), at most 50 MHz. Each
// command starts with a rising SSN, which serial_bus gives every transfer.
//
// Overruns: a channel's FIFO holds 16, 8 or 4 results (HIGH_RESOLUTION off, 2x, 4x); when
// full it rejects stops, and after a read from a full FIFO the next two stops too
// (section 8.8.4). The chip reports none of this. A drain in which a channel gave a full
// FIFO's worth of results flags that channel in drain_report::full: stops may have been
// lost on it.
#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <vtr/gpsdo/capture.hpp>
#include <vtr/serial_bus/serial_bus.hpp>

namespace vtr::sciosense::as6500 {

namespace opcode {
inline constexpr std::uint8_t power = 0x30;
inline constexpr std::uint8_t init = 0x18;
inline constexpr std::uint8_t write_config = 0x80; // + address 0 to 16
inline constexpr std::uint8_t read_config = 0x40;  // + address 0 to 16
inline constexpr std::uint8_t read_results = 0x60; // + address 8 to 31
} // namespace opcode

inline constexpr unsigned config_size = 17;
inline constexpr std::uint8_t result_base = 8;
inline constexpr unsigned result_size = 6;
inline constexpr unsigned channels = 4;
inline constexpr std::uint32_t t_por_us = 100; // tPOR, Figure 9: at least 100 us
inline constexpr serial_bus::spi_mode spi_mode_required = serial_bus::spi_mode::mode1;
inline constexpr std::uint32_t max_hz = 50'000'000; // fSCK, Figure 11

enum class resolution : std::uint8_t { standard = 0, x2 = 1, x4 = 2 };

constexpr unsigned fifo_depth(resolution r) noexcept {
  return r == resolution::x4 ? 4 : r == resolution::x2 ? 8 : 16;
}

// CFG6 to CFG16. The register overview (Figure 20) and the example of section 9.5 differ
// on CFG7 and CFG13; these follow the example, which the AS6501's datasheet agrees with
// (README, "Datasheet questions"). CFG7's bit 7 (REFCLK_BY_XOSC) is 0 here: the HAT
// drives REFCLK.
inline constexpr std::array<std::uint8_t, 11> fixed_cfg6_to_16{0xC0, 0x53, 0xA1, 0x13, 0x00, 0x0A,
                                                               0xCC, 0xCC, 0xF1, 0x7D, 0x04};

struct config {
  std::uint8_t stops = 0x0F; // STOP1..STOP4 enabled (bit n-1): PIN_ENA_STOPn and HIT_ENA_STOPn
  bool refclk_pin = true;    // PIN_ENA_REFCLK: the reference comes in on REFCLK
  bool rstidx_pin = true;    // PIN_ENA_RSTIDX: the index counter resets on the RSTIDX pin
  resolution high_resolution = resolution::standard; // x4 needs REFCLK at most 10 MHz
  bool common_fifo_read = false;     // CFG2[6]: INTERRUPT when all active FIFOs hold a value
  bool blockwise_fifo_read = false;  // CFG2[7]
  std::uint32_t divisions = 100'000; // REFCLK_DIVISIONS: 1 ps at 10 MHz; 1 to 2^20 - 1
  // REFID's width over SPI (gpsdo::converter_config::refid_bits): a wider index is refused.
  unsigned refid_bits = 24;
  std::array<std::uint8_t, 11> fixed = fixed_cfg6_to_16;
};

// The 17 configuration bytes, or out_of_range.
constexpr serial_bus::result<std::array<std::uint8_t, config_size>>
config_image(const config& c) noexcept {
  if (c.stops > 0x0F || c.divisions == 0 || c.divisions > 0xF'FFFF ||
      static_cast<unsigned>(c.high_resolution) > 2 || c.refid_bits < 2 || c.refid_bits > 24)
    return std::unexpected(serial_bus::device_error::out_of_range);
  std::array<std::uint8_t, config_size> b{};
  b[0] = static_cast<std::uint8_t>(c.stops | (c.refclk_pin ? 0x10 : 0) | (c.rstidx_pin ? 0x80 : 0));
  b[1] = static_cast<std::uint8_t>(c.stops | static_cast<unsigned>(c.high_resolution) << 6);
  b[2] = static_cast<std::uint8_t>((c.common_fifo_read ? 0x40 : 0) |
                                   (c.blockwise_fifo_read ? 0x80 : 0));
  b[3] = static_cast<std::uint8_t>(c.divisions);
  b[4] = static_cast<std::uint8_t>(c.divisions >> 8);
  b[5] = static_cast<std::uint8_t>(c.divisions >> 16);
  for (std::size_t i = 0; i < c.fixed.size(); ++i)
    b[6 + i] = c.fixed[i];
  return b;
}

constexpr gpsdo::converter_config converter_for(const config& c) noexcept {
  gpsdo::converter_config cc;
  cc.divisions = c.divisions;
  cc.refid_bits = c.refid_bits;
  return cc;
}

struct drain_report {
  std::uint32_t results = 0;  // given to the sink
  std::uint32_t rejected = 0; // decoded out of range (gpsdo stop_range, refid_range)
  std::uint32_t rounds = 0;   // bursts read
  std::uint8_t full = 0;      // channels (bit n-1) that gave a full FIFO: stops may be lost
  bool pending = false;       // max_rounds reached with results still coming
};

template <serial_bus::spi_endpoint Spi, serial_bus::delay Delay>
class tdc {
public:
  constexpr tdc(Spi& spi, Delay& delay) noexcept : spi_(&spi), delay_(&delay) {}

  serial_bus::result<void> start(const config& c) noexcept {
    const auto image = config_image(c);
    if (!image)
      return std::unexpected(image.error());
    started_ = false;
    if (auto r = command(opcode::power); !r)
      return r;
    delay_->wait_us(t_por_us);
    std::array<std::uint8_t, 1 + config_size> w{};
    w[0] = opcode::write_config;
    for (unsigned i = 0; i < config_size; ++i)
      w[1 + i] = (*image)[i];
    if (auto r = transfer(w, {}); !r)
      return r;
    std::array<std::uint8_t, config_size> back{};
    if (auto r = transfer(std::array<std::uint8_t, 1>{opcode::read_config}, back); !r)
      return r;
    if (back != *image)
      return std::unexpected(undriven(back) ? serial_bus::device_error::wrong_id
                                            : serial_bus::device_error::verify_failed);
    if (auto r = command(opcode::init); !r)
      return r;
    delay_->wait_us(t_por_us);
    cfg_ = c;
    conv_ = converter_for(c);
    started_ = true;
    return {};
  }

  // spiopc_init: measurement restarts; configuration and FIFO contents are kept.
  serial_bus::result<void> restart() noexcept {
    if (auto r = command(opcode::init); !r)
      return r;
    delay_->wait_us(t_por_us);
    return {};
  }

  // Asks whether the chip still has the settings that start gave it; no result is taken. A
  // chip that is gone, or lost its power for a moment, reads as one without edges, so a
  // program that hears nothing asks this. `wrong_id`: nothing drives MISO, or it is held.
  // `restarted`: the settings are others, so the chip measures nothing that was asked for;
  // started() is false from then on, and start begins anew. `sequence` when not started.
  serial_bus::result<void> check() noexcept {
    if (!started_)
      return std::unexpected(serial_bus::device_error::sequence);
    std::array<std::uint8_t, config_size> back{};
    if (auto r = transfer(std::array<std::uint8_t, 1>{opcode::read_config}, back); !r)
      return r;
    if (back == *config_image(cfg_)) // which start has accepted
      return {};
    if (undriven(back))
      return std::unexpected(serial_bus::device_error::wrong_id);
    started_ = false;
    return std::unexpected(serial_bus::device_error::restarted);
  }

  // One result of channel n (1 to 4): empty when its FIFO is, bad_value when out of range.
  // A MISO that is held low gives index 0 and time 0, which only drain can tell from an edge.
  serial_bus::result<gpsdo::tdc_raw> read_channel(unsigned n) noexcept {
    if (n < 1 || n > channels)
      return std::unexpected(serial_bus::device_error::out_of_range);
    std::array<std::uint8_t, result_size> b{};
    const std::array<std::uint8_t, 1> w{
        static_cast<std::uint8_t>(opcode::read_results + result_base + result_size * (n - 1))};
    if (auto r = transfer(w, b); !r)
      return std::unexpected(r.error());
    return decode(b);
  }

  // Reads every channel until all are empty or `max_rounds` bursts were read (0: one more
  // than the deepest FIFO). sink(channel 1..4, gpsdo::tdc_raw) gets each result, channel
  // by channel within a round, so each channel's results arrive in order. A bus error ends
  // the drain: the results of the failed burst are lost (the chip popped them). So does a
  // burst of zeros alone, `wrong_id`: something holds MISO low. An edge at index 0 and time
  // 0 on all four channels at once would look the same.
  template <class Sink>
  serial_bus::result<drain_report> drain(Sink&& sink, unsigned max_rounds = 0) noexcept {
    const unsigned depth = fifo_depth(cfg_.high_resolution);
    if (max_rounds == 0)
      max_rounds = depth + 1;
    drain_report rep;
    std::array<unsigned, channels> count{};
    const std::array<std::uint8_t, 1> w{
        static_cast<std::uint8_t>(opcode::read_results + result_base)};
    std::array<std::uint8_t, result_size * channels> b{};
    for (;;) {
      if (rep.rounds == max_rounds) {
        rep.pending = true;
        break;
      }
      if (auto r = transfer(w, b); !r) {
        ++lost_bursts_;
        return std::unexpected(r.error());
      }
      if (b == std::array<std::uint8_t, result_size * channels>{}) {
        ++lost_bursts_;
        return std::unexpected(serial_bus::device_error::wrong_id);
      }
      ++rep.rounds;
      bool any = false;
      for (unsigned ch = 0; ch < channels; ++ch) {
        const auto x = decode(
            std::span<const std::uint8_t, result_size>(b.data() + result_size * ch, result_size));
        if (!x && x.error() == serial_bus::device_error::empty)
          continue;
        any = true;
        if (!x) {
          ++rep.rejected;
          continue;
        }
        if (++count[ch] == depth)
          rep.full = static_cast<std::uint8_t>(rep.full | 1u << ch);
        ++rep.results;
        sink(ch + 1, *x);
      }
      if (!any)
        break;
    }
    rejected_ += rep.rejected;
    if (rep.full != 0)
      ++full_drains_;
    return rep;
  }

  // Whether start succeeded and no check has found the settings gone.
  [[nodiscard]] constexpr bool started() const noexcept { return started_; }
  [[nodiscard]] constexpr const config& configuration() const noexcept { return cfg_; }
  [[nodiscard]] constexpr const gpsdo::converter_config& converter() const noexcept {
    return conv_;
  }
  [[nodiscard]] constexpr std::uint64_t rejected() const noexcept { return rejected_; }
  [[nodiscard]] constexpr std::uint64_t full_drains() const noexcept { return full_drains_; }
  // Drains that ended in an error, a bus's or a held MISO's: what that burst held is lost.
  [[nodiscard]] constexpr std::uint64_t lost_bursts() const noexcept { return lost_bursts_; }

private:
  // All zeros or all ones: what a line reads that nobody drives, or that something holds.
  static constexpr bool undriven(std::span<const std::uint8_t> bytes) noexcept {
    const std::uint8_t first = bytes.front();
    for (const std::uint8_t b : bytes)
      if (b != first)
        return false;
    return first == 0x00 || first == 0xFF;
  }
  serial_bus::result<gpsdo::tdc_raw>
  decode(std::span<const std::uint8_t, result_size> b) const noexcept {
    const auto x = gpsdo::decode_result(b, conv_);
    if (x)
      return *x;
    return std::unexpected(x.error() == gpsdo::capture_error::empty
                               ? serial_bus::device_error::empty
                               : serial_bus::device_error::bad_value);
  }
  serial_bus::result<void> transfer(std::span<const std::uint8_t> w,
                                    std::span<std::uint8_t> r) noexcept {
    if (auto x = spi_->transfer(w, r); !x)
      return std::unexpected(serial_bus::to_device_error(x.error()));
    return {};
  }
  serial_bus::result<void> command(std::uint8_t op) noexcept {
    return transfer(std::array<std::uint8_t, 1>{op}, {});
  }

  Spi* spi_;
  Delay* delay_;
  config cfg_{};
  gpsdo::converter_config conv_ = converter_for(config{});
  bool started_ = false;
  std::uint64_t rejected_ = 0, full_drains_ = 0, lost_bursts_ = 0;
};

} // namespace vtr::sciosense::as6500
