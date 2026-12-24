// What each operation on an SDIO card costs: the memory of its coroutine frames, and the
// commands it sends.
#include <cstddef>
#include <cstdio>
#include <utility>
#include <vector>
#include <vtr/allocators/pool.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/sdio/bus.hpp>
#include <vtr/sdio/testing/sim_io_card.hpp>
#include <vtr/sim/world.hpp>

namespace sdio = vtr::sdio;
namespace simulated = vtr::sdio::testing;
namespace buckets = vtr::alloc::buckets;
using vtr::alloc::default_pool;
using bus_type = sdio::bus<simulated::sim_io_host>;

// Empties the free lists of the default pool, and returns the bytes that were in them. After
// a task those are the blocks it used, at most so many at once.
std::size_t take_free_blocks() {
  std::size_t bytes = 0;
  for (std::size_t bucket = 0; bucket < buckets::count; ++bucket)
    for (;;) {
      const auto made = default_pool::stats().carved;
      if (default_pool::allocate(buckets::size(bucket)) == nullptr ||
          default_pool::stats().carved != made) // a new block: the list was empty
        break;
      bytes += buckets::size(bucket);
    }
  return bytes;
}

vtr::task<void> nothing() { co_return; }
vtr::task<void> start(bus_type& bus) { (void)co_await bus.start(); }
vtr::task<void> enable(bus_type::function_type radio) {
  (void)co_await radio.enable({.block_size = 512});
}
vtr::task<void> read_register(bus_type::function_type radio) {
  (void)co_await radio.read_byte(0x10);
}
vtr::task<void> read_frame(bus_type::function_type radio, vtr::lease into) {
  (void)co_await radio.read(simulated::fifo_address, sdio::addressing::fixed, 1536,
                            std::move(into));
}
vtr::task<void> wait(bus_type& bus) { (void)co_await bus.wait_interrupt(1u << 2); }

int main() {
  vtr::sim::world world;
  vtr::sim::virtual_clock clock{world};
  vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  simulated::sim_io_card card;
  simulated::sim_io_host socket(card);
  bus_type bus(loop, socket);
  std::vector<std::byte> memory(1536);

  const auto measure = [&](const char* what, vtr::task<void> work) {
    const std::uint64_t before = bus.stats().commands;
    vtr::exec::run(loop, std::move(work), world, socket);
    std::printf("%-22s %6zu %9llu\n", what, take_free_blocks(),
                static_cast<unsigned long long>(bus.stats().commands - before));
  };
  std::puts("                       bytes of  commands");
  std::puts("                       frames");
  take_free_blocks();
  measure("nothing", nothing());
  measure("start", start(bus));
  auto radio = bus.function(2);
  measure("enable a function", enable(radio));
  measure("read a register", read_register(radio));
  measure("read 1536 bytes", read_frame(radio, vtr::lease::borrow(memory)));
  card.functions[2].cause = true;
  measure("wait for the interrupt", wait(bus));
  std::printf("the bus: %zu bytes\n", sizeof(bus_type));
}
