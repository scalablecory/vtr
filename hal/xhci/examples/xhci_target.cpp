// Target program (decision 0246, proposed): it is not built, and `xhci::controller` and the
// simulated PC do not exist yet.
//
// The diary of libraries/platform/usb/examples/usb_target.hpp on a PC, whose USB sockets belong to
// an xHCI controller.
#include "usb_target.hpp"

#include <cstdio>
#include <vtr/core/failure.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/usb/testing/sim_host.hpp>
#include <vtr/usb/testing/sim_keyboard.hpp>
#include <vtr/usb/testing/sim_storage.hpp>
#include <vtr/xhci/controller.hpp>
#include <vtr/xhci/testing/sim_pc.hpp>

// `sources` are what the loop waits for: in an image `idle` and the interrupts, on the bench the
// world and the simulated PC. `line` is the message that the controller sends.
void keep_diary(auto& pc, auto& time, vtr::machine::msi_message line, vtr::io::cancel_source& stop,
                auto print, auto&... sources) {
  static vtr::xhci::controller usb(pc);
  try {
    usb.start(pc.first(vtr::xhci::is_controller), time, {.interrupt = line});
  } catch (const vtr::failure& e) {
    print("USB: %s\n", e.what());
    return;
  }
  static diary book(usb, time, print);
  vtr::exec::run(time, book.run(stop), sources..., usb);
}

int main() {
  using vtr::time::seconds;
  vtr::sim::world world;
  vtr::sim::virtual_clock clock{world};
  vtr::exec::executor time{vtr::time::clock_ref(clock)};
  static vtr::xhci::testing::sim_pc pc(world);
  static vtr::usb::testing::keyboard_model keyboard(vtr::usb::speed::low);
  static vtr::usb::testing::storage_model started_from; // a FAT volume with /EFI/BOOT/BOOTX64.EFI
  static vtr::usb::testing::storage_model stick;        // a FAT volume, from a shop
  static vtr::usb::testing::hub_model hub{4};
  pc.chip.attach(2, &started_from);
  pc.chip.attach(3, &hub);
  hub.plug(1, &keyboard);
  world.after(seconds(1), [&] { keyboard.type("hello\n"); }); // not onto the PC's own stick
  world.after(seconds(2), [&] { hub.plug(4, &stick); });
  world.after(seconds(3), [&] { keyboard.type("\n"); }); // tries the same line again
  world.after(seconds(4), [&] { hub.unplug(4); });
  world.after(seconds(5), [&] { keyboard.type("bye\n"); });
  vtr::io::cancel_source stop;
  world.after(seconds(6), [&] { stop.request_cancel(); });
  keep_diary(pc, time, pc.line(0), stop, &std::printf, world, pc);
}
// a disk in socket 2
// a hub in socket 3
// a keyboard in socket 1 of the hub in socket 3
// not saved: no card or disk answers: see that it is in its place
// a disk in socket 4 of the hub in socket 3
// saved: hello
// not saved: no card or disk answers: see that it is in its place
