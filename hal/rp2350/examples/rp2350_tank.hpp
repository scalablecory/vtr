// Eight coloured lights on one wire show how full a rainwater tank is. rp2350_tank.cpp runs
// this on a model of the chip, rp2350_tank_pico2.cpp has the lines for a Raspberry Pi Pico 2.
#pragma once

#include <cstdint>
#include <expected>
#include <vtr/rp2350/pio.hpp>
#include <vtr/rp2350/pio_asm.hpp>
#include <vtr/rp2350/pio_programs.hpp>

namespace tank {
namespace pio = vtr::rp2350::pio;

// guide: program
// The lights (WS2812B) want 24 bits each. A bit is a pulse: 0.4 us high for a 0, 0.8 us for
// a 1. One step here takes 0.1 us, and `delay` adds steps: 2 + 4 + 4 + 2 for each bit.
inline constexpr pio::program one_wire = [] {
  pio::assembler a;
  a.out(pio::out_dst::x, 1, {.delay = 1});                  // the next bit; without one, wait
  a.set(pio::set_dst::pins, 1, {.delay = 3});               // high
  a.mov(pio::mov_dst::pins, pio::mov_src::x, {.delay = 3}); // the bit: high or low
  a.set(pio::set_dst::pins, 0, {.delay = 1});               // low, and again from the start
  return a.finish();
}();
static_assert(one_wire.ok());
// guide: end

struct color {
  std::uint8_t red, green, blue;
};

// The lights on `pin`, driven by the first of the block's four state machines.
template <class Bus>
class strip {
public:
  explicit strip(pio::block<Bus>& block) : block_(block) {}

  std::expected<void, pio::pio_error> start(std::uint8_t pin) {
    const auto at = block_.load(one_wire, 0);
    if (!at)
      return std::unexpected(at.error());
    const auto set = block_.configure(0,
                                      {.clkdiv_int = 15, // 150 MHz / 15: a step is 0.1 us
                                       .autopull = true, // the next word after 24 bits
                                       .out_shift_right = false,
                                       .pull_threshold = 24,
                                       .out_base = pin,
                                       .out_count = 1,
                                       .set_base = pin,
                                       .set_count = 1},
                                      one_wire, *at);
    if (!set)
      return set;
    block_.exec(0, pio::ins_set_pins_0);
    block_.exec(0, pio::ins_set_pindirs_1); // the pin is an output
    block_.enable(1u << 0);
    return {};
  }

  // Queues the color of the next light. False: the queue has four already, ask again.
  bool send(color c) {
    return block_.put(0, std::uint32_t{c.green} << 24 | std::uint32_t{c.red} << 16 |
                             std::uint32_t{c.blue} << 8);
  }

private:
  pio::block<Bus>& block_;
};

inline constexpr int lights = 8;

// The color of light 0 to 7. Blue is water; the lowest light is red when that is all there is.
constexpr color light_for(int percent, int light) {
  const int lit = (percent * lights + 99) / 100;
  if (light >= lit)
    return {0, 0, 0};
  return lit == 1 ? color{40, 0, 0} : color{0, 0, 40};
}

} // namespace tank
