// note_start.hpp on a Raspberry Pi 3, without an operating system. A start-up of your own calls it
// at each start, with the memory from 0x3f00'0000 on mapped as device memory and the caches on.
#include "note_start.hpp"

#include <vtr/aarch64/aarch64.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/exec/interrupt.hpp>
#include <vtr/exec/on_line.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/raspberry_pi/board.hpp>
#include <vtr/raspberry_pi/card_slot.hpp>
#include <vtr/sd/card.hpp>

namespace hw = vtr::aarch64;
namespace pi = vtr::raspberry_pi;

struct board_lines { // your start-up's: opens a line that its interrupt handler shut
  static void open(unsigned line) noexcept;
};
using interrupt_source = vtr::exec::basic_interrupt_source<board_lines>;

// guide: pi
// The start-up has bound pi::card_interrupt to line 0 of `interrupts`.
void note_start_of_pi(vtr::exec::executor& time, hw::idle_source& idle,
                      interrupt_source& interrupts) {
  static pi::board<hw::noncoherent_memory> board(pi::pi3, time);
  pi::card_slot slot(board);
  try {
    slot.start();
  } catch (const vtr::failure& e) {
    hw::print("the card slot: %s\n", e.what());
    return;
  }
  vtr::sd::card card(slot, time);
  vtr::exec::on_line slot_line(interrupts, 0, slot);
  vtr::exec::run(time, note_start(card, &hw::print), idle, interrupts, slot_line);
}
// guide: end
