// Reads from the stick in one port of an xHCI controller.
#include "xhci_bench.hpp"
#include "xhci_ports.hpp"

#include <print>
#include <utility>

namespace usb = vtr::usb;

// guide: stick
// `device` and `disk` stay where they are for as long as the stick is used, and nothing ever
// frees `memory`, because the controller writes into it: make all three `static`.
template <class Controller, class Disk>
vtr::task<void> read_stick(Controller& controller, vtr::exec::executor& time, unsigned port,
                           std::span<std::byte> memory, usb::device& device, Disk& disk) try {
  vtr::lease scratch = vtr::lease::borrow(memory);
  if (const auto met = co_await meet(controller, time, port, device, scratch); !met) {
    std::println("port {}: {}", port, to_string(met.error()));
    co_return;
  }
  const auto found = usb::msc::find_storage(scratch.bytes());
  if (!found) {
    std::println("port {}: that is no stick", port);
    co_return;
  }
  if (const auto ready = co_await disk.start(device, *found, {}); !ready) {
    std::println("port {}: {}", port, to_string(ready.error()));
    co_return;
  }
  const auto shape = disk.geometry();
  std::println("port {}: {} blocks of {} bytes", port, shape.block_count, shape.block_size);
  scratch.clear();
  const auto got = co_await disk.read_blocks(0, 1, std::move(scratch));
  if (got.status)
    std::println("port {}: the first byte is {:02x}", port,
                 std::to_integer<unsigned>(got.buffer.bytes()[0]));
} catch (const vtr::failure& failed) {
  std::println("port {}: {}", port, failed.what());
}
// guide: end

int main() {
  static bench on;
  usb::testing::storage_model stick(
      {.speed = usb::speed::super, .bulk_packet = 1024, .blocks = 65536});
  stick.disk[0].assign(512, std::byte{0xeb});
  usb::testing::keyboard_model keyboard;
  on.chip.attach(1, &stick);
  on.chip.attach(5, &keyboard);
  if (!on.start())
    return 1;

  // guide: call
  static usb::device device;
  static usb::msc::disk<bench::driver, vtr::exec::executor> disk(on.controller, on.executor);
  for (const unsigned port : {1u, 2u, 5u})
    on.run(read_stick(on.controller, on.executor, port, usb_memory, device, disk));
  // guide: end
}
