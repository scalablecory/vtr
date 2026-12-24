// A garden gate's servo motor, by a PIO program that goes on by itself: it repeats the last
// pulse until your program sends another width. On a PC, with a model of the chip's PIO.
#include <cstddef>
#include <cstdio>
#include <vtr/rp2350/pio.hpp>
#include <vtr/rp2350/pio_asm.hpp>
#include <vtr/rp2350/pio_programs.hpp>
#include <vtr/rp2350/testing/pio_model.hpp> // the model: only this file needs it

// guide: program
namespace pio = vtr::rp2350::pio;

// A step takes 10 us here. The queue has the length of the pulse, in steps, less 2.
constexpr pio::program servo = [] {
  pio::assembler a;
  const auto high = a.make_label(), low = a.make_label();
  a.pull(false, false);                         // the next word; if there is none, x again
  a.mov(pio::mov_dst::x, pio::mov_src::osr);    // x keeps it for the next round
  a.mov(pio::mov_dst::y, pio::mov_src::osr);    // y counts it down
  a.set(pio::set_dst::pins, 1);                 // the pulse begins
  a.bind(high).jmp(pio::jmp_cond::y_dec, high); // here y + 1 times
  a.set(pio::set_dst::pins, 0);
  a.set(pio::set_dst::y, 29);
  a.bind(low).nop({.delay = 31}); // 30 times 64 steps: about 19 ms
  a.jmp(pio::jmp_cond::y_dec, low, {.delay = 31});
  return a.finish(); // and again from the start
}();
static_assert(servo.ok());

constexpr std::uint32_t width(unsigned microseconds) { return microseconds / 10 - 2; }
// guide: end

int main() {
  constexpr std::uint8_t pin = 7;
  vtr::rp2350::testing::pio_model chip;
  pio::block block(chip.s.bus());

  // guide: start
  constexpr unsigned helper = 1; // 0 to 3: which of the block's four runs it
  constexpr unsigned place = 0;  // 0 to 31: where its first step goes
  if (!block.load(servo, place) ||
      !block.configure(helper, {.clkdiv_int = 1500, .set_base = pin, .set_count = 1}, servo, place))
    return 1;
  block.exec(helper, pio::ins_set_pins_0);
  block.exec(helper, pio::ins_set_pindirs_1);
  block.put(helper, width(1000)); // shut: a pulse of 1 ms
  block.enable(1u << helper);
  // guide: end
  chip.run(150'000 * 50);         // 50 ms: three pulses
  block.put(helper, width(2000)); // open
  chip.run(150'000 * 50);

  const auto up = chip.rises(pin), down = chip.falls(pin);
  for (std::size_t i = 0; i < down.size(); ++i)
    std::printf("%5.1f ms: a pulse of %.2f ms\n", static_cast<double>(up[i]) / 150'000,
                static_cast<double>(down[i] - up[i]) / 150'000);

  // guide: faults
  if (block.load(servo, place).error() == pio::pio_error::no_room)
    std::puts("these places are taken");
  if (block.load(servo, place + servo.length))
    std::puts("behind it there is room");

  pio::assembler hasty;
  hasty.set(pio::set_dst::pins, 1, {.delay = 40});
  const pio::program wrong = hasty.finish();
  if (block.load(wrong, 30).error() == pio::pio_error::bad_program &&
      wrong.error == pio::asm_error::delay)
    std::puts("a delay of 40 does not fit into a step");
  // guide: end
}
