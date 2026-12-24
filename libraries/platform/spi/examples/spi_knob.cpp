// Reads how far a knob is turned, from an MCP3008 converter on a simulated SPI bus.
#include <array>
#include <cstdio>
#include <vtr/coro/detached.hpp>
#include <vtr/spi/sim.hpp>

namespace spi = vtr::spi;

// The chip takes three bytes, and puts its answer into the last ten bits while it gets them.
vtr::task<void> show_knob(spi::device auto& converter, unsigned input, vtr::lease buffer) {
  const auto bytes = buffer.append(3);
  bytes[0] = std::byte{0x01};                              // start
  bytes[1] = static_cast<std::byte>((8 | input % 8) << 4); // one of eight inputs
  bytes[2] = std::byte{0};
  const auto done = co_await converter.transfer(std::move(buffer), spi::message::exchange(3));
  if (!done.status) {
    std::puts(describe(done.status.error()));
    co_return;
  }
  const auto answer = done.buffer.bytes();
  if ((answer[1] & std::byte{0x04}) != std::byte{0}) { // the chip sends a 0 here
    std::puts("no chip answers");
    co_return;
  }
  const unsigned value = std::to_integer<unsigned>(answer[1] & std::byte{0x03}) << 8 |
                         std::to_integer<unsigned>(answer[2]);
  std::printf("the knob is at %.0f %%\n", value * 100.0 / 1023);
}

// The bench: a chip select begins a transaction, and each byte in gives a byte out.
struct mcp3008 final : spi::sim::target {
  unsigned value = 0;
  std::array<std::uint32_t, 3> in{};
  std::size_t got = 0;
  void select(const spi::device_config&, std::uint32_t) noexcept override { got = 0; }
  std::uint32_t exchange(std::uint32_t byte) noexcept override {
    if (got == in.size())
      return 0;
    in[got++] = byte;
    if (got == 1 || in[0] != 0x01)
      return 0xff; // not driven yet
    return got == 2 ? 0xf8 | value >> 8 : value & 0xff;
  }
};

int main() {
  std::array<std::byte, 3> storage; // outlives the bus that writes to it
  spi::sim::controller<2> bus;      // two chip selects
  mcp3008 part;
  bus.connect(0, &part);
  auto converter = bus.attach({.chip_select = 0, .max_hz = 1'000'000});
  auto nothing = bus.attach({.chip_select = 1, .max_hz = 1'000'000});
  if (!converter || !nothing)
    return 1;

  const auto run = [&] {
    while (bus.in_flight() != 0)
      if (!bus.poll()) // resumes a task whose transaction has ended
        bus.advance_to(bus.next_due());
  };
  for (const unsigned value : {0u, 700u, 1023u}) {
    part.value = value;
    vtr::start_detached(show_knob(*converter, 0, vtr::lease::borrow(storage)));
    run();
  }
  vtr::start_detached(show_knob(*nothing, 0, vtr::lease::borrow(storage)));
  run();
}
