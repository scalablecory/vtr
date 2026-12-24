// Notices what is plugged in and pulled out while the program runs, and reads a stick meanwhile.
#include "xhci_bench.hpp"

#include <array>
#include <print>
#include <vtr/exec/scope.hpp>
#include <vtr/usb/mass_storage.hpp>
#include <vtr/usb/root_watch.hpp>
#include <vtr/usb/testing/next_port.hpp>

namespace usb = vtr::usb;
using vtr::time::milliseconds;

alignas(64) constinit std::array<std::byte, 4096> stick_memory{}; // the controller writes here

// guide: sink
// Tells what comes and goes, and reads one stick until it is pulled out or a read fails.
struct ports_sink {
  bench::driver& controller;
  vtr::exec::executor& time;
  vtr::io::cancel_token stop;
  usb::msc::disk<bench::driver, vtr::exec::executor> disk{controller, time};
  vtr::exec::task_scope reader{time};
  usb::device stick{};
  usb::place where{};

  void connected(usb::place at, const usb::device& found,
                 std::span<const std::byte> configuration) {
    std::println("port {}: {:04x}:{:04x}", at.port, found.descriptor.vendor,
                 found.descriptor.product);
    const auto storage = usb::msc::find_storage(configuration);
    if (!storage || reader.live() != 0)
      return;
    stick = found;
    where = at;
    try {
      if (reader.spawn(read_on(*storage)))
        return;
    } catch (const vtr::out_of_space&) { // for the task itself
    }
    std::println("port {}: no memory to read it", at.port);
  }
  vtr::task<void> disconnected(usb::place at) {
    std::println("port {}: gone", at.port);
    if (at == where)
      co_await reader.join(); // from here on nothing uses `stick`
  }
  void failed(usb::place at, vtr::io::error why) {
    std::println("port {}: {}", at.port, to_string(why));
  }

  vtr::task<void> read_on(usb::msc::storage_function function) try {
    if (const auto ready = co_await disk.start(stick, function, stop); !ready) {
      std::println("the stick: {}", to_string(ready.error()));
      co_return;
    }
    vtr::lease block = vtr::lease::borrow(stick_memory);
    while (!stop.requested()) { // the first block, ten times a second
      block.clear();
      auto got = co_await disk.read_blocks(0, 1, std::move(block), stop);
      block = std::move(got.buffer);
      co_await time.sleep_for(milliseconds(100), stop);
    }
  } catch (const vtr::failure& lost) {
    std::println("the stick: {}", lost.what());
  }
};
// guide: end

// guide: watch
vtr::task<void> watch(bench& on, vtr::io::cancel_token stop) {
  static ports_sink sink{on.controller, on.executor, stop};
  static usb::root_watcher ports(on.controller, on.executor, sink);
  vtr::lease scratch = vtr::lease::borrow(usb_memory);
  co_await ports.run(scratch, stop);
  co_await sink.reader.join();
}
// guide: end

int main() {
  static bench on;
  usb::testing::keyboard_model keyboard;
  usb::testing::storage_model stick;
  usb::testing::keyboard_model loose;
  usb::testing::breaking<usb::testing::keyboard_model> silent;
  silent.how = usb::testing::breaks::silent;
  if (!on.start())
    return 1;

  // guide: bench
  vtr::io::cancel_source stop;
  on.chip.attach(5, &keyboard);
  on.world.after(milliseconds(1000), [&] { on.chip.attach(6, &stick); });
  on.world.after(milliseconds(2000), [&] { on.chip.detach(5); });
  on.world.after(milliseconds(3000), [&] { on.chip.attach(5, &loose); });
  on.world.after(milliseconds(3180), [&] { on.chip.detach(5); }); // the plug still moves
  on.world.after(milliseconds(3185), [&] { on.chip.attach(5, &loose); });
  on.world.after(milliseconds(4000), [&] { on.chip.detach(6); });
  on.world.after(milliseconds(5000), [&] { on.chip.attach(7, &silent); });
  on.world.after(milliseconds(15000), [&] { stop.request_cancel(); });
  on.run(watch(on, stop.token()));
  // guide: end
}
