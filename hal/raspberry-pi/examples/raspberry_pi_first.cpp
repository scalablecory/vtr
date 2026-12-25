// A Raspberry Pi 3B at a desk, with a keyboard and a card. Here the Pi, the keyboard and the card
// are models.
#include "desk.hpp"

#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <vtr/core/failure.hpp>
#include <vtr/exec/on_line.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/raspberry_pi/board.hpp>
#include <vtr/raspberry_pi/card_slot.hpp>
#include <vtr/raspberry_pi/testing/sim_pi.hpp>
#include <vtr/raspberry_pi/usb_port.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/usb/testing/sim_host.hpp>
#include <vtr/usb/testing/sim_keyboard.hpp>

namespace {

namespace pi = vtr::raspberry_pi;
namespace model = pi::testing;
constexpr std::uint8_t key_b = 0x05, key_e = 0x08, key_i = 0x0c, key_h = 0x0b, key_y = 0x1c,
                       key_enter = 0x28;

void print(const char* format, ...) {
  va_list values;
  va_start(values, format);
  std::vprintf(format, values);
  va_end(values);
}

} // namespace

int main() {
  // The bench: a Pi 3B whose sockets are on a hub, with a keyboard in the second one.
  vtr::sim::world world; // simulated time
  vtr::sim::virtual_clock clock(world);
  vtr::exec::executor time{vtr::time::clock_ref(clock)};
  model::sim_pi chip(world);
  vtr::usb::testing::hub_model hub(5);
  hub.speed = vtr::usb::speed::high;
  vtr::usb::testing::keyboard_model keyboard(vtr::usb::speed::low);
  hub.plug(2, &keyboard);
  chip.usb.attach(&hub);
  for (const auto key : {key_h, key_i, key_enter, key_b, key_y, key_e, key_enter})
    keyboard.type(key); // it keeps them until it is asked
  vtr::exec::basic_interrupt_source<model::interrupt_gate> interrupts(time);
  chip.bind(pi::usb_interrupt, interrupts, 0);
  chip.bind(pi::card_interrupt, interrupts, 1);

  // The program.
  decltype(chip)::board_type board(pi::pi3, time, chip.board());
  pi::card_slot slot(board);
  pi::usb_port usb(board);
  vtr::paged_buffer_pool<> buffers{2048};
  try {
    slot.start();
    usb.start();
  } catch (const vtr::failure& e) {
    std::printf("the Pi: %s\n", e.what());
    return 1;
  }
  vtr::exec::on_line usb_line(interrupts, 0, usb);
  vtr::exec::on_line slot_line(interrupts, 1, slot);
  vtr::exec::run(time, sit_at_desk(slot, usb, time, buffers, print), world, chip, interrupts,
                 usb_line, slot_line);
}
