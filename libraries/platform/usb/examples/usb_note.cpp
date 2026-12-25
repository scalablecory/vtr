// usb_note.hpp on a simulated controller: a hub with a keyboard, a stick that starts a PC, and one
// with nothing on it, which is pulled out and put back.
#include "usb_note.hpp"

#include <array>
#include <cstdarg>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <string_view>
#include <vector>
#include <vtr/block/memory_device.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/usb/testing/sim_host.hpp>
#include <vtr/usb/testing/sim_keyboard.hpp>
#include <vtr/usb/testing/sim_storage.hpp>

namespace usb = vtr::usb;
using vtr::time::seconds;

namespace {

void print(const char* format, ...) {
  va_list values;
  va_start(values, format);
  std::vprintf(format, values);
  va_end(values);
}

vtr::task<void> fill(vtr::block::memory_device<>& disk, bool starts_a_pc) {
  vtr::fat::drive drive(disk);
  co_await drive.erase_and_format({.label = "STICK"});
  if (!starts_a_pc)
    co_return;
  co_await drive.open();
  (co_await drive.volume().mkdir("/EFI")).value();
  (co_await drive.volume().mkdir("/EFI/BOOT")).value();
  co_await drive.keep("/EFI/BOOT/BOOTX64.EFI", "a program");
  co_await drive.close();
}

// Gives the stick a file system, as if a PC had made it.
void prepare(usb::testing::storage_model& stick, bool starts_a_pc) {
  std::vector<std::byte> bytes(stick.o_.blocks * stick.o_.block_size);
  vtr::block::memory_device<> disk({.volatile_cache = false}, bytes, {}, {});
  vtr::exec::run(fill(disk, starts_a_pc), disk);
  for (std::size_t block = 0; block < stick.o_.blocks; ++block) {
    const auto at = bytes.begin() + static_cast<std::ptrdiff_t>(block * stick.o_.block_size);
    stick.disk[block].assign(at, at + stick.o_.block_size);
  }
}

// Letters and spaces, and Enter.
void type(usb::testing::keyboard_model& keyboard, std::string_view text) {
  for (const char c : text) {
    if (c >= 'a' && c <= 'z')
      keyboard.type(static_cast<std::uint8_t>(0x04 + (c - 'a')));
    else
      keyboard.type(c == '\n' ? 0x28 : 0x2c);
  }
}

} // namespace

int main() {
  vtr::sim::world world;
  vtr::sim::virtual_clock clock(world);
  vtr::exec::executor time{vtr::time::clock_ref(clock)};
  static usb::testing::sim_host port;
  static notepad<usb::testing::sim_host> pad(port, time);

  usb::testing::storage_model starter({.blocks = 8192}), empty({.blocks = 8192});
  prepare(starter, true);
  prepare(empty, false);

  // guide: bench
  usb::testing::hub_model hub(4);
  usb::testing::keyboard_model keyboard;
  hub.plug(1, &keyboard);
  hub.plug(2, &starter);
  hub.plug(3, &empty);
  port.attach(&hub);
  world.after(seconds(3), [&] { type(keyboard, "\nmilk and bread\n\n"); });
  world.after(seconds(10), [&] { hub.unplug(3); });
  world.after(seconds(12), [&] { type(keyboard, "and eggs\n"); });
  world.after(seconds(14), [&] { hub.plug(3, &empty); });
  world.after(seconds(17), [&] { type(keyboard, "\n\nbye\n"); });
  // guide: end
  vtr::io::cancel_source stop;
  vtr::exec::run(time, pad.run(stop, &print), world, port);
  port.shutdown();
}
