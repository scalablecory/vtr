// Reads the first block of a simulated stick, and shows what goes wrong with one.
#include "usb_meet.hpp"

#include <array>
#include <cstdio>
#include <vtr/core/failure.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/usb/mass_storage.hpp>
#include <vtr/usb/testing/sim_host.hpp>
#include <vtr/usb/testing/sim_storage.hpp>

namespace usb = vtr::usb;

// guide: stick
// The controller writes into these: make a `static` one.
template <class Host>
struct stick_port {
  stick_port(Host& host, vtr::exec::executor& time) : disk(host, time) {}
  alignas(64) std::array<std::byte, 4096> memory{}; // a block has 512 to 4096 bytes
  usb::device device;
  usb::msc::disk<Host, vtr::exec::executor> disk;
};

template <class Host>
vtr::task<vtr::io::result<void>> open_stick(Host& host, vtr::exec::executor& time,
                                            stick_port<Host>& on, vtr::io::cancel_token stop) {
  vtr::lease scratch = vtr::lease::borrow(on.memory);
  if (const auto met = co_await meet(host, time, on.device, scratch, stop); !met)
    co_return std::unexpected(met.error());
  const auto found = usb::msc::find_storage(scratch.bytes());
  if (!found)
    co_return std::unexpected(vtr::io::error::unsupported);
  co_return co_await on.disk.start(on.device, *found, stop);
}

// Says what is in block 0: a stick that a PC can use ends it with 55 aa.
template <class Host>
vtr::task<void> look(stick_port<Host>& on) try {
  const auto shape = on.disk.geometry();
  const auto got = co_await on.disk.read_blocks(0, 1, vtr::lease::borrow(on.memory));
  if (!got.status) {
    std::puts("another request runs");
    co_return;
  }
  const auto block = got.buffer.bytes();
  const bool marked = block[510] == std::byte{0x55} && block[511] == std::byte{0xaa};
  std::printf("%u MiB, %s\n",
              static_cast<unsigned>(shape.block_count * shape.block_size / (1024 * 1024)),
              marked ? "with a partition table or a file system" : "empty");
} catch (const vtr::failure& failed) {
  std::printf("no answer: %s\n", failed.what());
}
// guide: end

vtr::task<void> show(auto& host, vtr::exec::executor& time, auto& on) {
  const auto opened = co_await open_stick(host, time, on, {});
  std::puts(opened                                            ? "ready"
            : opened.error() == vtr::io::error::not_connected ? "no stick, or no card in it"
                                                              : "not usable");
}

int main() {
  vtr::sim::world world;
  vtr::sim::virtual_clock clock(world);
  vtr::exec::executor executor{vtr::time::clock_ref(clock)};
  static usb::testing::sim_host port;
  static stick_port on(port, executor);
  const auto run = [&](vtr::task<void> work) {
    vtr::exec::run(executor, std::move(work), world, port);
  };

  // guide: bench
  usb::testing::storage_model stick({.blocks = 65536});
  port.attach(&stick);
  run(show(port, executor, on));
  run(look(on));
  stick.disk[0].assign(512, std::byte{0});
  stick.disk[0][510] = std::byte{0x55};
  stick.disk[0][511] = std::byte{0xaa};
  run(look(on));
  // guide: end

  // guide: faults
  port.detach(); // pulled out
  run(look(on));
  stick.medium = false; // a card reader without a card
  port.attach(&stick);
  run(show(port, executor, on));
  run(look(on));
  // guide: end
  port.shutdown();
}
