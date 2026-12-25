// Who is on this network? For a board with a Zynq UltraScale+ chip and no operating system. A
// start-up of your own calls it once, with the controller's registers mapped as device memory and
// memory for coroutines and exceptions.
#include "who_is_here.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <vtr/aarch64/aarch64.hpp>
#include <vtr/cadence/gem.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/exec/interrupt.hpp>
#include <vtr/exec/on_line.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/regs/regs.hpp>

// guide: board
using registers = vtr::regs::mmio_bus<>;
using memory = vtr::aarch64::identity_dma; // the controller sees the processor's caches
using controller = vtr::cadence::gem_device<registers, memory>;

struct board_lines { // your start-up's: opens a line that its interrupt handler shut
  static void open(unsigned line) noexcept;
};
using interrupt_source = vtr::exec::basic_interrupt_source<board_lines>;

struct served { // the controller holds its interrupt until acknowledge()
  controller& card;
  bool poll() {
    const bool told = card.acknowledge() != 0;
    return card.poll() || told;
  }
};

vtr::task<void> look_around(controller& card, vtr::buffer_pool& buffers, vtr::exec::executor& loop,
                            vtr::io::ipv4_address network, unsigned& machines) {
  const print_function print = &vtr::aarch64::print;
  try {
    // Only 1000 Mbit/s: at the others the controller needs another clock, too.
    const char* wrong = co_await connect(card, loop, {.mbps10 = false, .mbps100 = false});
    if (wrong != nullptr)
      print("%s\n", wrong);
    else
      machines = co_await who_is_here(card, buffers, loop, network, print);
  } catch (const vtr::failure& failed) {
    print("the network controller fails: %s\n", failed.what());
  }
}

// `base` is where the controller's registers are, and `clock_hz` the clock that drives them. The
// start-up has bound its interrupt to line 0 of `interrupts`. Returns how many machines answer.
unsigned scan_network(vtr::exec::executor& loop, vtr::aarch64::idle_source& idle,
                      interrupt_source& interrupts, std::uint64_t base, std::uint32_t clock_hz,
                      vtr::io::ipv4_address network) {
  static vtr::paged_buffer_pool<> buffers{2048}; // one frame each
  alignas(64) static std::array<std::byte, controller::memory_needed(256, 256)> rings;
  static memory dma;
  static controller card; // the last one, as it uses the others

  // Without a `mac` the card has the number that the firmware has set.
  const auto started = card.init(registers(base), dma, rings, buffers, {.pclk_hz = clock_hz});
  if (!started) {
    vtr::aarch64::print("the network controller does not start: %s\n", describe(started.error()));
    return 0;
  }
  served device{card};
  vtr::exec::on_line card_line(interrupts, 0, device);
  unsigned machines = 0;
  vtr::exec::run(loop, look_around(card, buffers, loop, network, machines), idle, interrupts,
                 card_line);
  card.shutdown(); // or it goes on writing into the buffers
  return machines;
}
// guide: end
