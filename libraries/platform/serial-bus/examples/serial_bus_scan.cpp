// Lists the addresses of an I2C bus at which a chip answers, and asks one of them who it is.
#include <array>
#include <cstdint>
#include <cstdio>
#include <vtr/serial_bus/driver.hpp>
#include <vtr/serial_bus/sim.hpp>

namespace sb = vtr::serial_bus;

// guide: scan
// A chip that is there acknowledges its address.
void scan(sb::i2c_controller auto& bus) {
  int found = 0;
  for (std::uint8_t address = 0x08; address <= 0x77; ++address) {
    const auto answer = sb::probe(bus, address);
    if (answer) {
      std::printf("0x%02x answers\n", address);
      ++found;
    } else if (answer.error() != sb::device_error::nak_address) {
      std::printf("0x%02x: %s\n", address, describe(answer.error()));
      if (answer.error() == sb::device_error::arbitration)
        return; // the bus is held, and would be so at every other address
    }
  }
  std::printf("%d found\n", found);
}
// guide: end

// guide: who
// Registers of a TMP117 thermometer, two bytes each.
constexpr sb::register_of<std::uint16_t> configuration{0x01}, device_id{0x0f};

// Makes sure that it is one, and then lets it measure four times a second.
sb::result<void> start_thermometer(sb::i2c_endpoint auto& chip) {
  const auto id = sb::read_register(chip, device_id);
  if (!id)
    return std::unexpected(id.error());
  if ((*id & 0x0fff) != 0x117)
    return std::unexpected(sb::device_error::wrong_id);
  return sb::write_register(chip, configuration, 0x0120);
}
// guide: end

struct chip final : sb::sim::i2c_target {}; // acknowledges, which is all that a scan asks

// A chip with registers of two bytes: the first byte written is a register's number.
struct thermometer final : sb::sim::i2c_target {
  std::array<std::uint8_t, 32> registers{};
  std::size_t at = 0;
  bool numbered = false;
  explicit thermometer(std::uint8_t id_high, std::uint8_t id_low) {
    registers[0x1e] = id_high;
    registers[0x1f] = id_low;
  }
  bool start(bool read) noexcept override {
    numbered = read;
    return true;
  }
  bool write(std::uint8_t byte) noexcept override {
    if (numbered)
      registers[at++ % 32] = byte;
    else
      at = std::size_t{2} * byte;
    numbered = true;
    return true;
  }
  std::uint8_t read() noexcept override { return registers[at++ % 32]; }
};

void show_start(const sb::result<void>& started) {
  std::printf("start: %s\n", started ? "ok" : describe(started.error()));
}

int main() {
  sb::sim::i2c_controller<4> bus;
  chip clock, memory;
  bus.attach(0x68, clock);
  bus.attach(0x57, memory);
  scan(bus);

  thermometer right(0x01, 0x17), wrong(0x01, 0x90);
  bus.attach(0x48, right);
  bus.attach(0x49, wrong);
  sb::i2c_device first(bus, 0x48), second(bus, 0x49), third(bus, 0x4a);
  show_start(start_thermometer(first));
  std::printf("it was told 0x%02x%02x\n", right.registers[2], right.registers[3]);
  show_start(start_thermometer(second));
  show_start(start_thermometer(third));

  bus.inject(
      {.transaction = bus.transactions(), .error = sb::device_error::arbitration, .count = 0});
  scan(bus);
}
