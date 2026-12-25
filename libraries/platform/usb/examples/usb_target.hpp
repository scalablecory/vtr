// Target program (decision 0246, proposed): it is not built, and `usb::sockets`, `usb::keyboards`
// and `usb::stick` do not exist yet.
//
// Whatever is typed on any keyboard, in any socket, directly or behind hubs, is a line of a diary
// on whichever USB stick is plugged in, but for one that starts a PC. The same text runs on a PC's
// controller (hal/xhci/examples/xhci_target.cpp) and on a Raspberry Pi's
// (hal/dwc2/examples/dwc2_target.cpp).
#pragma once

#include <cstddef>
#include <span>
#include <string>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/when_any.hpp>
#include <vtr/fat/drive.hpp> // decision 0245
#include <vtr/io/cancel.hpp>
#include <vtr/io/error.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/usb/keyboards.hpp>
#include <vtr/usb/sockets.hpp>
#include <vtr/usb/stick.hpp>

// Says what comes. Its connected() returns nothing, so it is told of each device and takes none.
template <class Print>
struct doorman {
  Print print;

  void connected(vtr::usb::socket at, const vtr::usb::device& found,
                 std::span<const std::byte> configuration) {
    print("%s in %s\n", vtr::usb::name_of(found, configuration), vtr::usb::text(at).c_str());
  }
  void failed(vtr::usb::socket at, vtr::io::error why) {
    print("%s: %s\n", vtr::usb::text(at).c_str(), to_string(why).data());
  }
};

// Whether the diary may go on this stick. The one that the PC was started from is plugged in too,
// and has this file; so has any other that a PC can start from.
struct not_for_starting {
  vtr::task<bool> operator()(auto& disk, vtr::usb::socket) const {
    vtr::fat::drive drive(disk);
    co_return !co_await drive.holds("/EFI/BOOT/BOOTX64.EFI");
  }
};

vtr::task<void> write_diary(auto& keys, auto& stick, vtr::io::cancel_token stop, auto print) {
  vtr::fat::drive drive(stick, {.ours = "/diary.txt"});
  std::string line;
  while (const auto key = co_await keys.pressed(stop)) {
    if (key->ascii != '\n') {
      if (key->ascii != 0)
        line += key->ascii;
      continue;
    }
    try {
      co_await drive.append("/diary.txt", line + "\n");
      print("saved: %s\n", line.c_str());
      line.clear();
    } catch (const vtr::failure& e) { // no stick, a full one, one that was pulled out
      print("not saved: %s\n", e.what());
    }
  }
}

// All that the program has on the controller `host`. Static: the controller reads and writes in
// it while it runs.
template <class Host, class Timers, class Print>
struct diary {
  Print print;
  vtr::paged_buffer_pool<> buffers{2048};
  vtr::usb::keyboards<Host, Timers> keys;
  vtr::usb::stick<Host, Timers, not_for_starting> stick;
  doorman<Print> door{print};
  vtr::usb::sockets<Host, Timers, doorman<Print>, decltype(keys), decltype(stick)> usb;

  diary(Host& host, Timers& time, Print p)
      : print(p), keys(host, time, buffers), stick(host, time),
        usb(host, time, buffers, door, keys, stick) {}

  vtr::task<void> run(vtr::io::cancel_source& stop) {
    co_await vtr::exec::when_any(stop, usb.run(stop.token()),
                                 write_diary(keys, stick, stop.token(), print));
  }
};
