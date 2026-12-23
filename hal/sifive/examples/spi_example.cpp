// sifive example: a flash part's identity read over the SPI controller. The block is its
// register model, in virtual time; on a chip the bus is regs::mmio_bus at the controller's
// address, the clock the platform's, and the loop polls the controller among the rest.
#include <algorithm>
#include <cstdio>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/sifive/spi.hpp>
#include <vtr/sifive/testing/spi_model.hpp>

using namespace vtr;

namespace {

// A part that answers 9Fh with three bytes.
class identity final : public spi::sim::target {
public:
  void select(const spi::device_config&, std::uint32_t) noexcept override { at_ = 0; }
  std::uint32_t exchange(std::uint32_t) noexcept override {
    constexpr std::array<std::uint32_t, 4> answer{0xff, 0x9d, 0x70, 0x19};
    return answer[std::min<std::size_t>(at_++, 3)];
  }

private:
  std::size_t at_ = 0;
};

template <spi::device Device>
task<void> read_identity(Device& part, lease buffer, bool& ok) {
  buffer.append(4)[0] = std::byte{0x9f}; // the command, then room for the answer
  const spi::completion done =
      co_await part.transfer(std::move(buffer), spi::message::write_read(1, 3));
  if (!done.status.has_value()) {
    std::printf("sifive: the transfer failed\n");
    co_return;
  }
  const auto id = done.buffer.bytes().subspan(1);
  std::printf("sifive: identity %02x %02x %02x at %u Hz\n", static_cast<unsigned>(id[0]),
              static_cast<unsigned>(id[1]), static_cast<unsigned>(id[2]), part.clock_hz());
  ok = id[0] == std::byte{0x9d};
}

} // namespace

int main() {
  constexpr std::uint32_t input_hz = 500'000'000;
  sifive::testing::spi_model block(input_hz, 1);
  identity part;
  block.connect(0, part);

  sifive::spi_controller controller(block.registers.bus(), block.clock,
                                    {.input_hz = input_hz, .flash_interface = true});
  auto device = controller.attach({.max_hz = 50'000'000});
  if (!device)
    return 1;
  fixed_buffer_pool<64, 1> pool;
  bool ok = false;
  start_detached(read_identity(*device, pool.try_acquire(), ok));
  while (controller.in_flight() > 0)
    if (!controller.poll())
      block.advance_to(std::min(block.next_due(), controller.next_due()));
  return ok ? 0 : 1;
}
