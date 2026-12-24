// Who is on this network? For a board with a Zynq UltraScale+ chip and no operating system. A
// start-up of your own calls it, with the controller's registers mapped as device memory, the
// counter set up (vtr::aarch64::init_counter) and memory for coroutines and exceptions.
#include "who_is_here.hpp"
#include "why.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <vtr/aarch64/aarch64.hpp>
#include <vtr/cadence/gem.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/regs/regs.hpp>

// guide: board
using registers = vtr::regs::mmio_bus<>;
using memory = vtr::aarch64::identity_dma; // the controller sees the processor's caches
using controller = vtr::cadence::gem_device<registers, memory>;

struct no_sleep { // the loop asks the controller again and again
  bool poll() noexcept { return false; }
  void wait(vtr::time::instant) noexcept {}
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

// `base` is where the controller's registers are, `clock_hz` the clock that drives them, and `mac`
// the number of this network card, or zeros for the one that the firmware has set. Returns how
// many machines answer.
unsigned scan_network(std::uint64_t base, std::uint32_t clock_hz, vtr::io::mac_address mac,
                      vtr::io::ipv4_address network) {
  static vtr::aarch64::counter_clock clock;
  static vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  static vtr::paged_buffer_pool<> buffers{2048}; // one frame each
  alignas(64) static std::array<std::byte, controller::memory_needed(256, 256)> rings;
  static memory dma;
  static controller card; // the last one, as it uses the others

  const auto started = card.init(registers(base), dma, rings, buffers,
                                 {.interrupts = false, .mac = mac, .pclk_hz = clock_hz});
  if (!started) {
    vtr::aarch64::print("the network controller does not start: %s\n", why(started.error()));
    return 0;
  }
  no_sleep idle;
  unsigned machines = 0;
  vtr::exec::run(loop, look_around(card, buffers, loop, network, machines), idle, card);
  card.shutdown(); // or it goes on writing into the buffers
  return machines;
}
// guide: end
