// Which card is in the slot of a Raspberry Pi 3, without an operating system? A start-up of your
// own calls it once, with the memory from 0x3f00'0000 on mapped as device memory and the caches on.
#include "card_report.hpp"

#include <vtr/aarch64/aarch64.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/exec/interrupt.hpp>
#include <vtr/exec/on_line.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/raspberry_pi/board.hpp>
#include <vtr/raspberry_pi/card_slot.hpp>

// guide: pi
namespace hw = vtr::aarch64;
namespace pi = vtr::raspberry_pi;

struct board_lines { // your start-up's: opens a line that its interrupt handler shut
  static void open(unsigned line) noexcept;
};
using interrupt_source = vtr::exec::basic_interrupt_source<board_lines>;

template <class Slot>
vtr::task<void> look(Slot& slot, vtr::exec::executor& time, bool& good) {
  vtr::sd::card card(slot, time);
  good = co_await report(card, &hw::print);
}

// The start-up has bound pi::card_interrupt to line 0 of `interrupts`.
bool card_in_pi(vtr::exec::executor& time, hw::idle_source& idle, interrupt_source& interrupts) {
  static pi::board<hw::noncoherent_memory> board(pi::pi3, time);
  pi::card_slot slot(board); // a vtr::sdhci::host, with what the Pi's needs
  try {
    slot.start();
  } catch (const vtr::failure& e) {
    hw::print("the card slot: %s\n", e.what());
    return false;
  }
  vtr::exec::on_line slot_line(interrupts, 0, slot);
  bool good = false;
  vtr::exec::run(time, look(slot, time, good), idle, interrupts, slot_line);
  return good;
}
// guide: end
