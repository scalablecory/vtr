// Reads how far a knob is turned, from an MCP3008 converter on a simulated SPI bus.
#include <cstdio>
#include <vtr/core/bytes.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/spi/chip.hpp>
#include <vtr/spi/sim.hpp>

namespace spi = vtr::spi;

// The command names one of eight inputs. The answer: a bit of nothing, a zero, the ten bits
// of the number, and four that do not matter.
vtr::task<void> show_knob(spi::chip auto& converter, unsigned input) {
  const auto first = static_cast<std::uint8_t>(0x18 | input % 8);
  const auto answer = co_await spi::command<2>(converter, first);
  if (!answer) {
    std::puts(describe(answer.error()));
    co_return;
  }
  const auto bits = vtr::from_be<std::uint16_t>(*answer);
  if ((bits & 0x4000) != 0) // the chip sends a 0 here
    std::puts("no chip answers");
  else
    std::printf("the knob is at %.0f %%\n", ((bits >> 4) & 0x3ff) * 100.0 / 1023);
}

// The bench: a chip select begins a transaction, and each byte in gives a byte out.
struct mcp3008 final : spi::sim::target {
  unsigned value = 0;
  unsigned got = 0;
  bool asked = false;
  void select(const spi::device_config&, std::uint32_t) noexcept override { got = 0; }
  std::uint32_t exchange(std::uint32_t byte) noexcept override {
    if (++got == 1)
      asked = (byte & 0xf8) == 0x18;
    if (got == 1 || !asked)
      return 0xff; // not driven yet
    return got == 2 ? 0x80 | value >> 4 : (value << 4) & 0xff;
  }
};

int main() {
  vtr::paged_buffer_pool<> buffers(16); // what travels on the wire; before the bus
  spi::sim::controller<2> bus;          // two chip selects
  mcp3008 part;
  bus.connect(0, &part);
  auto converter = spi::chip_at(bus, buffers, {.chip_select = 0, .max_hz = 1'000'000});
  auto nothing = spi::chip_at(bus, buffers, {.chip_select = 1, .max_hz = 1'000'000});
  if (!converter || !nothing)
    return 1;

  for (const unsigned value : {0u, 700u, 1023u}) {
    part.value = value;
    vtr::exec::run(show_knob(*converter, 0), bus);
  }
  vtr::exec::run(show_knob(*nothing, 0), bus);
}
