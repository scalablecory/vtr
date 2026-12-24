// Asks the flash chip on a SiFive board what it is, over a model of the board's SPI block.
#include <algorithm>
#include <cstdio>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/sifive/spi.hpp>
#include <vtr/sifive/testing/spi_model.hpp>

namespace spi = vtr::spi;

vtr::task<void> show_chip(spi::device auto& flash, vtr::lease buffer) {
  buffer.append(4)[0] = std::byte{0x9f}; // "who are you?", and room for three bytes
  const auto done = co_await flash.transfer(std::move(buffer), spi::message::write_read(1, 3));
  if (!done.status) {
    std::puts("the bus failed");
    co_return;
  }
  const auto id = done.buffer.bytes().subspan(1);
  const auto number = [&](int i) { return std::to_integer<unsigned>(id[i]); };
  std::printf("maker %02x, type %02x, %u MiB\n", number(0), number(1), (1u << number(2)) >> 20);
}

// The bench: a flash chip that knows this one question.
struct flash_chip final : spi::sim::target {
  unsigned sent = 0;
  void select(const spi::device_config&, std::uint32_t) noexcept override { sent = 0; }
  std::uint32_t exchange(std::uint32_t) noexcept override {
    constexpr std::uint32_t answer[] = {0xff, 0x9d, 0x60, 0x19};
    return answer[std::min(sent++, 3u)];
  }
};

int main() {
  constexpr std::uint32_t input_hz = 500'000'000; // the clock that feeds the block
  vtr::sifive::testing::spi_model block(input_hz);
  flash_chip chip;
  block.connect(0, chip);

  // On a board: vtr::regs::mmio_bus<>(0x10040000) for the first, a clock of the board's.
  vtr::sifive::spi_controller controller(block.registers.bus(), block.clock,
                                         {.input_hz = input_hz, .flash_interface = true});
  auto flash = controller.attach({.chip_select = 0, .max_hz = 50'000'000});
  if (!flash)
    return 1;

  vtr::fixed_buffer_pool<64, 1> buffers;
  vtr::start_detached(show_chip(*flash, buffers.try_acquire()));
  while (controller.in_flight() != 0)
    if (!controller.poll()) // moves bytes, and resumes a task whose transfer has ended
      block.advance_to(std::min(block.next_due(), controller.next_due()));
}
