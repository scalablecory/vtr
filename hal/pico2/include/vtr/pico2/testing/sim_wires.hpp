// What hangs on the wires of a simulated Pico 2: the chips on its I2C buses, and who reads its
// text (decision 0276). For sim_pico.hpp, which has two of each. Not for images.
//
// Both take the time that the wire takes, from the dividers that the program set: a wrong one
// gives a wrong time on a bus, and text that cannot be read. And both look at the pins: a pin
// that is not handed to its block connects nothing.
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>
#include <vtr/arm/pl011.hpp>
#include <vtr/arm/testing/pl011_model.hpp>
#include <vtr/pico2/parts.hpp>
#include <vtr/rp2350/gpio.hpp>
#include <vtr/rp2350/i2c.hpp>
#include <vtr/rp2350/pwm.hpp>
#include <vtr/rp2350/rp2350.hpp>
#include <vtr/rp2350/testing/i2c_model.hpp>
#include <vtr/rp2350/testing/models.hpp>
#include <vtr/rp2350/testing/pwm_model.hpp>
#include <vtr/serial_bus/sim.hpp>

namespace vtr::pico2::testing {

namespace detail {
[[nodiscard]] inline bool has_function(const rp2350::testing::gpio_model& pins, unsigned pin,
                                       rp2350::function wanted) noexcept {
  return (pins.ctrl(pin) & rp2350::gpio_regs::ctrl_funcsel_mask) ==
         static_cast<std::uint32_t>(wanted);
}
// Each pin that is a PWM output is given the level that it has at this instant.
inline void give_levels(const rp2350::testing::pwm_model& pwm,
                        rp2350::testing::gpio_model& pins) noexcept {
  for (unsigned pin = 0; pin < pin_count; ++pin)
    if (has_function(pins, pin, rp2350::function::pwm))
      pins.peripheral_out[pin] = pwm.level(rp2350::pwm_slice_of(pin), rp2350::pwm_output_of(pin));
}
} // namespace detail

// One I2C block with its bus.
class sim_i2c {
public:
  rp2350::testing::i2c_model model;

  // `part` hangs on these two pins.
  void connect(unsigned sda, unsigned scl, std::uint8_t address,
               serial_bus::sim::i2c_target& part) {
    chips_.push_back({sda, scl, address});
    model.devices.push_back({.addr = nobody, .part = &part});
  }
  // Before each access to the block: a byte goes over the wire when its time has passed.
  void before(std::int64_t now_ns, std::uint64_t clock_hz,
              const rp2350::testing::gpio_model& pins) noexcept {
    for (std::size_t n = 0; n < chips_.size(); ++n)
      model.devices[n].addr =
          detail::has_function(pins, chips_[n].sda, rp2350::function::i2c) &&
                  detail::has_function(pins, chips_[n].scl, rp2350::function::i2c)
              ? chips_[n].address
              : nobody;
    const std::int64_t byte = byte_ns(clock_hz);
    // The address goes with the first byte after it; its time is added to the next one's.
    if (model.bus_bytes != bytes_) {
      due_ns_ += static_cast<std::int64_t>(model.bus_bytes - bytes_) * byte;
      bytes_ = model.bus_bytes;
    }
    if (model.tx_size() == 0)
      due_ns_ = now_ns + byte > due_ns_ ? now_ns + byte : due_ns_;
    model.commands_per_tick = model.tx_size() == 0 || now_ns >= due_ns_ ? 1 : 0;
  }
  void reset() noexcept {
    auto bus = model.resets.bus();
    bus.write<std::uint32_t>(rp2350::resets_regs::reset::offset,
                             1u << rp2350::testing::i2c_model::reset_bit_n);
    bus.write<std::uint32_t>(rp2350::resets_regs::reset::offset, 0);
  }
  [[nodiscard]] unsigned faults() const noexcept {
    return model.s.faults() + model.s.alias_reads + model.config_live + model.lost_cmds +
           model.rx_under + model.rx_over;
  }

private:
  static constexpr std::uint8_t nobody = 0xff; // no 7-bit address
  struct wired {
    unsigned sda, scl;
    std::uint8_t address;
  };
  // Eight bits and the acknowledgement, from the counts (datasheet 12.2.14).
  [[nodiscard]] std::int64_t byte_ns(std::uint64_t clock_hz) const noexcept {
    namespace r = rp2350::i2c_regs;
    const bool fast = ((model.s.peek(r::con) >> r::con_speed_shift) & 3u) != 1;
    const std::uint64_t high = model.s.peek(fast ? r::fs_scl_hcnt : r::ss_scl_hcnt),
                        low = model.s.peek(fast ? r::fs_scl_lcnt : r::ss_scl_lcnt),
                        bit = high + model.s.peek(r::fs_spklen) + 7 + low + 1;
    return clock_hz == 0 ? 0 : static_cast<std::int64_t>(9 * bit * 1'000'000'000 / clock_hz);
  }

  std::vector<wired> chips_;
  unsigned bytes_ = 0;
  std::int64_t due_ns_ = 0;
};

// One UART and what is heard on each pin by somebody who listens at 115,200 baud.
class sim_uart {
public:
  explicit sim_uart(unsigned number) : number_(number) { model.step_on_fr = false; }

  arm::testing::pl011_model model;
  std::array<std::string, 30> heard; // by pin; a character at another speed is a '?'

  // What leaves the UART from the last call up to `now_ns`.
  void pass(std::int64_t now_ns, std::uint64_t clock_hz, const rp2350::testing::gpio_model& pins) {
    const std::uint64_t divisor = 64 * model.reg(0x024) + model.reg(0x028);
    if (model.tx.empty() || !model.enabled() || clock_hz == 0 || divisor == 0) {
      done_ns_ = 0;
      return;
    }
    // Ten bits, each of 16 * divisor / 64 cycles.
    const auto character = static_cast<std::int64_t>(10 * divisor * 1'000'000'000 / 4 / clock_hz);
    if (done_ns_ == 0)
      done_ns_ = now_ns + character;
    for (; done_ns_ <= now_ns && !model.tx.empty(); done_ns_ += character) {
      model.step();
      const bool plain = model.reg(0x02c) == 0x70; // eight bits, no parity, one stop bit; FIFOs
      const bool in_time = character > 84'000 && character < 89'500;
      const char said = plain && in_time ? static_cast<char>(model.wire.back()) : '?';
      for (unsigned pin = 0; pin < heard.size(); ++pin)
        if (sends_on(pin, pins))
          heard[pin] += said;
    }
    if (model.tx.empty())
      done_ns_ = 0;
  }
  // As after a reset of the block: what it had not sent yet is lost.
  void reset() noexcept {
    namespace p = arm::pl011;
    for (const std::uint32_t zero :
         {p::ibrd::offset, p::fbrd::offset, p::lcr_h::offset, p::imsc::offset, p::dmacr::offset})
      model.s.poke(zero, 0);
    model.s.poke(p::cr::offset, 0x300);
    model.s.poke(p::ifls::offset, 0x12);
    model.tx.clear();
    model.rx.clear();
    model.latched = 0;
    model.break_pending = false;
    done_ns_ = 0;
  }
  [[nodiscard]] unsigned faults() const noexcept { return model.s.faults() + model.misuse; }

private:
  // Datasheet table 4: UART0 TX is on GPIO 0, 12, 16 and 28, UART1's on 4, 8, 20 and 24, and as
  // the auxiliary function each is two pins further on.
  [[nodiscard]] bool sends_on(unsigned pin,
                              const rp2350::testing::gpio_model& pins) const noexcept {
    static constexpr std::array<std::array<unsigned, 4>, 2> first{
        {{0, 12, 16, 28}, {4, 8, 20, 24}}};
    for (const unsigned tx : first[number_])
      if ((pin == tx && detail::has_function(pins, pin, rp2350::function::uart)) ||
          (pin == tx + 2 && detail::has_function(pins, pin, rp2350::function::uart_aux)))
        return true;
    return false;
  }

  unsigned number_;
  std::int64_t done_ns_ = 0; // when the character that is on its way has left, or 0
};

} // namespace vtr::pico2::testing
