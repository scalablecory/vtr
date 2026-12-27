// The Raspberry Pi 3 code of usb's usage guide that writes files, booted on QEMU's raspi3b:
// libraries/platform/usb/examples/usb_note_pi.cpp itself is linked into this image
// (CMakeLists.txt), and keeps what the test types on a stick. Before that this file makes a file
// system on the stick, and only on one that carries the mark of
// <vtr/block/testing/overwrite_mark.hpp>: any other keeps what it has. It cannot see who wrote
// the mark.
#include "guides_board.hpp"

#include <array>
#include <cstddef>
#include <vtr/aarch64/aarch64.hpp>
#include <vtr/block/testing/overwrite_mark.hpp>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/exec/on_line.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/exec/when_any.hpp>
#include <vtr/fat/drive.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/raspberry_pi/board.hpp>
#include <vtr/raspberry_pi/usb_port.hpp>
#include <vtr/usb/sockets.hpp>
#include <vtr/usb/stick.hpp>

bool notes_on_pi(vtr::exec::executor& time, vtr::aarch64::idle_source& idle,
                 interrupt_source& interrupts);

namespace {

namespace pi = vtr::raspberry_pi;

vtr::task<void> make_volume(auto& stick, vtr::exec::executor& time, bool& made) try {
  for (int second = 0; !stick.plugged(); ++second) {
    if (second == 10) {
      vtr::platform::print("guides: no stick\n");
      co_return;
    }
    co_await time.sleep_for(vtr::time::seconds(1));
  }
  alignas(64) static std::array<std::byte, 4096> memory; // as the controller wants it
  bool marked = false;
  if (co_await stick.find_medium())
    marked = co_await vtr::block::testing::has_overwrite_mark(stick, vtr::lease::borrow(memory));
  if (!marked) {
    vtr::platform::print("guides: the stick has no mark, and is left alone\n");
    co_return;
  }
  vtr::fat::drive drive(stick);
  co_await drive.erase_whole_disk({.label = "NOTES"}); // the drive does not know the mark
  made = true;
} catch (const vtr::failure& failed) {
  vtr::platform::print("guides: no volume was made: %s\n", failed.what());
}

vtr::task<void> prepare_stick(auto& sockets, auto& stick, vtr::exec::executor& time, bool& made) {
  vtr::io::cancel_source stop;
  co_await vtr::exec::when_any(stop, sockets.run(stop.token()), make_volume(stick, time, made));
}

bool prepare(guide_board& on) try {
  static vtr::paged_buffer_pool<> buffers{2048};
  static pi::board<vtr::aarch64::noncoherent_memory> board(pi::pi3, on.time);
  static pi::usb_port usb(board);
  static vtr::usb::stick stick(usb, on.time);
  static vtr::usb::sockets sockets(usb, on.time, buffers, stick);
  usb.start();
  vtr::exec::on_line usb_line(on.interrupts, 0, usb);
  bool made = false;
  vtr::exec::run(on.time, prepare_stick(sockets, stick, on.time, made), on.idle, on.interrupts,
                 usb_line);
  usb.shutdown();
  return made;
} catch (const vtr::failure& failed) {
  vtr::platform::print("guides: USB: %s\n", failed.what());
  return false;
}

} // namespace

int vtr::platform::app_main() noexcept {
  if (!map_mmio(phys_addr{0x3f00'0000}, 0x100'0000))
    return 1;
  guide_board on;
  if (!on.bind("brcm,bcm2708-usb", pi::usb_interrupt, 0) || !prepare(on))
    return 1;
  print("guides: type now\n");
  if (!notes_on_pi(on.time, on.idle, on.interrupts))
    return 1;
  print("guides note demo ok\n");
  return 0;
}
