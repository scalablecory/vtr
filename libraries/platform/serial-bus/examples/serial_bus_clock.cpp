// Reads the time from a DS3231 clock chip, on a simulated I2C bus with the chip on it.
#include <array>
#include <cstdio>
#include <vtr/serial_bus/serial_bus.hpp>
#include <vtr/serial_bus/sim.hpp>

// The program, written from the chip's data sheet. The registers from 0x00 on are seconds,
// minutes, hours, weekday, day, month and year, two decimal digits to a byte.
void show_time(vtr::serial_bus::i2c_endpoint auto& chip) {
  const std::array<std::uint8_t, 1> first_register{0x00};
  std::array<std::uint8_t, 16> r{};
  if (!chip.write_read(first_register, r)) {
    std::puts("the clock does not answer");
    return;
  }
  if (r[0x0f] & 0x80) { // it has stood still since somebody set it: a flat battery
    std::puts("the clock has to be set");
    return;
  }
  const bool twelve = r[2] & 0x40; // the chip counts to 12, and bit 5 is PM
  std::printf("20%02x-%02x-%02x %02x:%02x:%02x%s\n", r[6], r[5] & 0x1f, r[4],
              r[2] & (twelve ? 0x1f : 0x3f), r[1], r[0],
              !twelve       ? ""
              : r[2] & 0x20 ? " PM"
                            : " AM");
}

// The bench. A simulated chip says what it does with each byte: the one written chooses a
// register, and each one read comes from the next.
struct ds3231 final : vtr::serial_bus::sim::i2c_target {
  std::array<std::uint8_t, 0x13> registers{0x42, 0x05, 0x17, 0x04, 0x24, 0x12, 0x26};
  std::size_t next = 0;
  bool write(std::uint8_t byte) noexcept override {
    next = byte;
    return true; // acknowledged
  }
  std::uint8_t read() noexcept override { return registers[next++ % registers.size()]; }
};

int main() {
  vtr::serial_bus::sim::i2c_controller<1> bus; // room for one chip
  vtr::serial_bus::i2c_device chip(bus, 0x68);
  show_time(chip); // nothing is on the bus yet

  ds3231 part;
  bus.attach(0x68, part);
  show_time(chip);
  part.registers[2] = 0x65; // five in the afternoon, on a chip set to 12 hours
  show_time(chip);
  part.registers[0x0f] = 0x80;
  show_time(chip);
}
