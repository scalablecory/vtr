// The temperature of an oven, from a MAX31855 and its thermocouple, on SPI.
#include <array>
#include <cstdio>
#include <vtr/serial_bus/serial_bus.hpp>
#include <vtr/serial_bus/sim.hpp>

namespace sb = vtr::serial_bus;

// guide: oven
// The chip takes no command: it sends 32 bits, the temperature in the upper 14.
void show_oven(sb::spi_endpoint auto& chip) {
  std::array<std::uint8_t, 4> in{};
  if (const auto done = chip.transfer({}, in); !done) {
    std::puts(describe(done.error()));
    return;
  }
  const std::uint32_t bits = std::uint32_t{in[0]} << 24 | in[1] << 16 | in[2] << 8 | in[3];
  if (bits == 0 || (bits & 0x0002'0008) != 0) // two bits are always 0: this is no MAX31855
    std::puts("no chip answers");
  else if (bits & 1 << 16)
    std::puts(bits & 1 ? "the thermocouple is not connected" : "the thermocouple has a short");
  else
    std::printf("%.2f C\n", (static_cast<std::int32_t>(bits) >> 18) * 0.25);
}
// guide: end

struct max31855 final : sb::sim::spi_target {
  std::uint32_t bits = 0;
  int sent = 0;
  void select(const sb::spi_config&) noexcept override { sent = 0; }
  std::uint8_t exchange(std::uint8_t) noexcept override {
    return static_cast<std::uint8_t>(sent < 4 ? bits >> (24 - 8 * sent++) : 0);
  }
};

int main() {
  // guide: bus
  sb::sim::spi_controller<2> bus; // two chip selects
  max31855 part;
  bus.attach(0, part);
  sb::spi_device oven(bus, {.chip_select = 0, .mode = sb::spi_mode::mode0, .max_hz = 5'000'000});
  // guide: end

  part.bits = 0x0b40'1900; // 180 C, and 25 C at the chip
  show_oven(oven);
  part.bits = 0xfffc'1900; // a quarter of a degree below 0
  show_oven(oven);
  part.bits = 0x0001'1901;
  show_oven(oven);
  sb::spi_device empty(bus, {.chip_select = 1, .max_hz = 5'000'000});
  show_oven(empty);
}
