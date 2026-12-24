// A register model of the AS6500 (DS000640 v4-00), written from the datasheet, for tests,
// examples and simulated boards: an SPI target on vtr/serial_bus/sim.hpp. Not for images.
//
// The SPI side: an opcode per chip select (section 8.5.3), the 17 configuration bytes
// written and read with auto-increment, the result registers read from address 8 to 31.
// Reading the last byte of a channel's six (STOP byte #1) pops its FIFO; a channel read
// while its FIFO is empty gives 0xFFFFFF twice (section 8.5.4). Power-on reset clears the
// configuration (registers 13 and 14 to 5, section 7.1) and the FIFOs and stops
// measuring; init starts measuring and keeps the configuration and the FIFOs. Any access
// within tPOR (100 us) of either is counted as early.
//
// The measuring side: stop(ch, refid, tstop) is an edge on STOPch. It is stored if the
// chip measures and the channel's pin and hit are enabled and its FIFO (16, 8 or 4 deep by
// HIGH_RESOLUTION) has room; a full FIFO rejects it, and after a read from a full FIFO
// the next two stops too (tFIFO_RESTART, section 8.8.4; the model applies this to any
// read from a full FIFO, whether or not a stop was rejected meanwhile). interrupt_low() is the
// INTERRUPT pin: low while any FIFO holds a result (with COMMON_FIFO_READ, every enabled one).
#pragma once

#include <array>
#include <cstdint>
#include <vtr/serial_bus/sim.hpp>

namespace vtr::sciosense::testing {

namespace sb = vtr::serial_bus;

// One AS6500: attach it to a chip select of a sim::spi_controller, and give it edges with
// stop().
class as6500_model final : public sb::sim::spi_target {
public:
  // `clock` must outlive the model.
  explicit as6500_model(const sb::sim::clock& clock) noexcept : clock_(&clock) { power_on(); }

  // Faults.
  bool ignore_config_writes = false; // configuration writes are lost (a bad MOSI line)
  bool miso_stuck_low = false;       // MISO reads 0x00 whatever the chip sends
  bool absent = false;               // nothing answers: MISO floats high, nothing is taken
  // What the driver did.
  std::uint64_t wrong_mode = 0, early = 0, bad_opcode = 0, bad_address = 0, power_resets = 0,
                inits = 0;
  // What the chip did.
  std::uint64_t dropped = 0;
  bool measuring = false;
  std::array<std::uint8_t, 17> cfg{};

  void power_on() noexcept {
    cfg = {};
    cfg[13] = 5;
    cfg[14] = 5;
    measuring = false;
    for (auto& f : fifo_)
      f = {};
  }

  [[nodiscard]] unsigned depth() const noexcept {
    const unsigned hr = (cfg[1] >> 6) & 3u;
    return hr == 2 ? 4 : hr == 1 ? 8 : 16;
  }
  [[nodiscard]] bool enabled(unsigned ch) const noexcept { // ch 0..3
    return ((cfg[0] >> ch) & 1u) != 0 && ((cfg[1] >> ch) & 1u) != 0;
  }
  [[nodiscard]] unsigned level(unsigned ch) const noexcept { return fifo_[ch].n; }

  // An edge on STOP(ch + 1) whose result is (refid, tstop); false if not stored.
  bool stop(unsigned ch, std::uint32_t refid, std::uint32_t tstop) noexcept {
    auto& f = fifo_[ch & 3];
    if (!measuring || !enabled(ch & 3))
      return false;
    if (f.restart > 0) {
      --f.restart;
      ++dropped;
      return false;
    }
    if (f.n >= depth()) {
      ++dropped;
      return false;
    }
    f.entries[(f.head + f.n) % 16] = {refid & 0xFF'FFFFu, tstop & 0xFF'FFFFu};
    ++f.n;
    return true;
  }

  [[nodiscard]] bool interrupt_low() const noexcept {
    bool any = false, all = true;
    for (unsigned ch = 0; ch < 4; ++ch) {
      if (!enabled(ch))
        continue;
      any = any || fifo_[ch].n > 0;
      all = all && fifo_[ch].n > 0;
    }
    return (cfg[2] & 0x40) != 0 ? any && all : any;
  }

  void select(const sb::spi_config& config) noexcept override {
    if (config.mode != sb::spi_mode::mode1)
      ++wrong_mode;
    if (clock_->now_us() < ready_at_)
      ++early;
    index_ = 0;
    op_ = none;
  }
  std::uint8_t exchange(std::uint8_t mosi) noexcept override {
    if (absent)
      return 0xFF;
    const std::uint8_t out = index_ == 0 ? 0x00 : respond(mosi);
    if (index_ == 0)
      decode(mosi);
    ++index_;
    return miso_stuck_low ? 0x00 : out;
  }
  void deselect() noexcept override {
    if (absent)
      return;
    if (op_ == power) {
      power_on();
      ready_at_ = clock_->now_us() + 100;
      ++power_resets;
    } else if (op_ == init) {
      measuring = true;
      ready_at_ = clock_->now_us() + 100;
      ++inits;
    }
  }

private:
  enum kind : std::uint8_t { none, power, init, write_cfg, read_cfg, read_res };
  struct entry {
    std::uint32_t refid = 0, tstop = 0;
  };
  struct channel_fifo {
    std::array<entry, 16> entries{};
    unsigned head = 0, n = 0, restart = 0;
    entry latched{};
  };

  void decode(std::uint8_t op) noexcept {
    addr_ = op & 0x1Fu;
    if (op == 0x30)
      op_ = power;
    else if (op == 0x18)
      op_ = init;
    else if ((op & 0xE0) == 0x80)
      op_ = write_cfg;
    else if ((op & 0xE0) == 0x40)
      op_ = read_cfg;
    else if ((op & 0xE0) == 0x60)
      op_ = read_res;
    else {
      op_ = none;
      ++bad_opcode;
    }
  }
  std::uint8_t respond(std::uint8_t mosi) noexcept {
    const unsigned a = addr_++;
    switch (op_) {
    case write_cfg:
      if (a >= 17)
        ++bad_address;
      else if (!ignore_config_writes)
        cfg[a] = mosi;
      return 0x00;
    case read_cfg:
      if (a >= 17) {
        ++bad_address;
        return 0x00;
      }
      return cfg[a];
    case read_res:
      return result_byte(a);
    default:
      return 0x00;
    }
  }
  std::uint8_t result_byte(unsigned a) noexcept {
    if (a < 8 || a > 31) {
      ++bad_address;
      return 0x00;
    }
    auto& f = fifo_[(a - 8) / 6];
    const unsigned k = (a - 8) % 6;
    if (k == 0 || index_ == 1) // a channel's first byte, or a read that starts inside it
      f.latched = f.n > 0 ? f.entries[f.head] : entry{0xFF'FFFFu, 0xFF'FFFFu};
    const std::uint32_t v = k < 3 ? f.latched.refid : f.latched.tstop;
    const unsigned shift = 8 * (2 - k % 3);
    if (k == 5 && f.n > 0) { // STOP byte #1: the result is taken
      f.head = (f.head + 1) % 16;
      if (f.n-- == depth()) // read from a full FIFO: two stops restart it
        f.restart = 2;
    }
    return static_cast<std::uint8_t>(v >> shift);
  }

  const sb::sim::clock* clock_;
  std::array<channel_fifo, 4> fifo_{};
  std::uint64_t ready_at_ = 0;
  unsigned index_ = 0, addr_ = 0;
  kind op_ = none;
};

} // namespace vtr::sciosense::testing
