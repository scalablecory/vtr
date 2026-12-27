// The Raspberry Pi 3 code of sdhci's usage guide that writes files, booted on QEMU's raspi3b:
// hal/sdhci/examples/sdhci_log_pi.cpp itself is linked into this image (CMakeLists.txt), and notes
// two starts. Before that this file makes a file system on the card, and only on one that carries
// the mark of <vtr/block/testing/overwrite_mark.hpp>: any other keeps what it has. It cannot see
// who wrote the mark.
#include "guides_board.hpp"

#include <vtr/aarch64/aarch64.hpp>
#include <vtr/block/testing/overwrite_mark.hpp>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/exec/on_line.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/fat/drive.hpp>
#include <vtr/raspberry_pi/board.hpp>
#include <vtr/raspberry_pi/card_slot.hpp>
#include <vtr/sd/card.hpp>

void note_start_of_pi(vtr::exec::executor& time, vtr::aarch64::idle_source& idle,
                      interrupt_source& interrupts);

namespace {

namespace pi = vtr::raspberry_pi;

vtr::task<void> make_volume(auto& card, bool& made) try {
  static vtr::static_storage<4096> memory;
  bool marked = false;
  if (co_await card.find_medium())
    marked = co_await vtr::block::testing::has_overwrite_mark(card, memory.borrow());
  if (!marked) {
    vtr::platform::print("guides: the card has no mark, and is left alone\n");
    co_return;
  }
  vtr::fat::drive drive(card);
  co_await drive.erase_whole_disk({.label = "PUMP"}); // the drive does not know the mark
  made = true;
} catch (const vtr::failure& failed) {
  vtr::platform::print("guides: no volume was made: %s\n", failed.what());
}

bool prepare(guide_board& on) {
  static pi::board<vtr::aarch64::noncoherent_memory> board(pi::pi3, on.time);
  pi::card_slot slot(board);
  slot.start();
  vtr::sd::card card(slot, on.time);
  vtr::exec::on_line slot_line(on.interrupts, 0, slot);
  bool made = false;
  vtr::exec::run(on.time, make_volume(card, made), on.idle, on.interrupts, slot_line);
  return made;
}

} // namespace

int vtr::platform::app_main() noexcept {
  if (!map_mmio(phys_addr{0x3f00'0000}, 0x100'0000))
    return 1;
  guide_board on;
  if (!on.bind("brcm,bcm2835-sdhci", pi::card_interrupt, 0))
    return 1;
  const bool made = prepare(on);
  note_start_of_pi(on.time, on.idle, on.interrupts);
  note_start_of_pi(on.time, on.idle, on.interrupts);
  print(made ? "guides card log demo ok\n" : "guides: nothing was prepared\n");
  return made ? 0 : 1;
}
