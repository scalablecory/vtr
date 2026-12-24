// Target program of decision 0243: a flash chip says who it is, and a converter how far a knob
// is turned, each in one line. In no CMakeLists.txt: it does not compile until the calls exist.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <vtr/core/bytes.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/spi/chip.hpp>
#include <vtr/spi/sim.hpp>

namespace spi = vtr::spi;

// guide: tasks
vtr::task<void> show_flash(spi::chip auto& flash) {
  const auto id = co_await spi::command<3>(flash, 0x9f); // "who are you?"
  if (!id) {
    std::puts(describe(id.error()));
    co_return;
  }
  if (spi::silent(*id)) { // all ones or all zeros: SPI has no acknowledgement to tell by
    std::puts("no flash chip answers");
    co_return;
  }
  const auto maker = std::to_integer<unsigned>((*id)[0]);
  const auto size = std::to_integer<unsigned>((*id)[2]); // a power of two, as most makers count
  if (size >= 10 && size < 32)
    std::printf("maker %02x, %u KiB\n", maker, 1u << (size - 10));
  else
    std::printf("maker %02x, a size that this program does not know\n", maker);
}

// An MCP3008 converts one of eight inputs. The command ends where the chip starts to sample, so
// its answer is what follows: a bit of nothing, a zero, ten bits, and four that do not matter.
// Without a chip the zero is missing when the line rests high. When it is held low, that looks
// like a knob at 0 %, and nothing in the answer tells the two apart.
vtr::task<void> show_knob(spi::chip auto& converter, std::uint8_t input) {
  const auto answer =
      co_await spi::command<2>(converter, static_cast<std::uint8_t>(0x18 | input % 8));
  if (!answer) {
    std::puts(describe(answer.error()));
    co_return;
  }
  const auto bits = vtr::from_be<std::uint16_t>(*answer);
  if ((bits & 0x4000) != 0)
    std::puts("no converter answers");
  else
    std::printf("the knob is at %d %%\n", ((bits >> 4) & 0x3ff) * 100 / 1023);
}
// guide: end

// The bench: a chip select begins a transaction, and each byte in gives a byte out.
struct flash_model final : spi::sim::target {
  unsigned sent = 0;
  void select(const spi::device_config&, std::uint32_t) noexcept override { sent = 0; }
  std::uint32_t exchange(std::uint32_t) noexcept override {
    constexpr std::uint32_t answer[] = {0xff, 0xef, 0x40, 0x14};
    return answer[std::min(sent++, 3u)];
  }
};
struct mcp3008 final : spi::sim::target {
  unsigned value = 700, sent = 0;
  void select(const spi::device_config&, std::uint32_t) noexcept override { sent = 0; }
  std::uint32_t exchange(std::uint32_t) noexcept override {
    const std::uint32_t answer[] = {0xff, 0x80 | value >> 4, value << 4 & 0xff};
    return answer[std::min(sent++, 2u)];
  }
};

int main() {
  vtr::fixed_buffer_pool<16, 2> buffers; // before the bus, which writes to them
  spi::sim::controller<3> bus;           // three chip selects
  flash_model memory;
  mcp3008 part;
  bus.connect(0, &memory);
  bus.connect(1, &part);

  auto flash = spi::chip_at(bus, buffers, {.chip_select = 0, .max_hz = 10'000'000});
  auto knob = spi::chip_at(bus, buffers, {.chip_select = 1, .max_hz = 1'000'000});
  auto nothing = spi::chip_at(bus, buffers, {.chip_select = 2, .max_hz = 1'000'000});
  if (!flash || !knob || !nothing)
    return 1;

  vtr::exec::run(show_flash(*flash), bus);
  vtr::exec::run(show_knob(*knob, 0), bus);
  vtr::exec::run(show_flash(*nothing), bus);
  vtr::exec::run(show_knob(*nothing, 0), bus);
}
// Prints:
//   maker ef, 1024 KiB
//   the knob is at 68 %
//   no flash chip answers
//   no converter answers
