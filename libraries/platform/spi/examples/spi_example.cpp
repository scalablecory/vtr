// Reading a SPI NOR flash's JEDEC ID (command 0x9f, three bytes back) on a simulated
// controller: one lease laid out as [command][reply], one transaction, one chip-select
// assertion.
#include <array>
#include <cstdio>
#include <vtr/coro/detached.hpp>
#include <vtr/spi/sim.hpp>

namespace spi = vtr::spi;

namespace {
// The flash: answers 0x9f with its manufacturer and device ID.
class flash final : public spi::sim::target {
public:
  void select(const spi::device_config&, std::uint32_t) noexcept override { at_ = 0; }
  std::uint32_t exchange(std::uint32_t mosi) noexcept override {
    if (at_ == 0) {
      cmd_ = mosi;
      ++at_;
      return 0xff;
    }
    constexpr std::array<std::uint32_t, 3> id{0xef, 0x40, 0x18}; // W25Q128
    return cmd_ == 0x9f && at_ <= 3 ? id[at_++ - 1] : 0xff;
  }

private:
  std::uint32_t cmd_ = 0, at_ = 0;
};

vtr::task<void> read_id(spi::sim::controller<1>::device& d, std::array<std::byte, 4>& out,
                        bool& ok) {
  vtr::lease l = vtr::lease::borrow(out);
  l.append(4)[0] = std::byte{0x9f};
  auto c = co_await d.transfer(std::move(l), spi::message::write_read(1, 3));
  ok = c.status.has_value();
}
} // namespace

int main() {
  spi::sim::controller<1> bus;
  flash chip;
  bus.connect(0, &chip);
  auto dev = bus.attach({.chip_select = 0, .max_hz = 50'000'000});
  if (!dev)
    return 1;
  std::array<std::byte, 4> buf{};
  bool ok = false;
  vtr::start_detached(read_id(*dev, buf, ok));
  for (int i = 0; i < 100 && bus.in_flight() != 0; ++i)
    if (!bus.poll())
      bus.advance_to(bus.next_due());
  std::printf("JEDEC ID %02x %02x %02x at %u Hz\n", static_cast<unsigned>(buf[1]),
              static_cast<unsigned>(buf[2]), static_cast<unsigned>(buf[3]), dev->clock_hz());
  return ok && buf[1] == std::byte{0xef} ? 0 : 1;
}
