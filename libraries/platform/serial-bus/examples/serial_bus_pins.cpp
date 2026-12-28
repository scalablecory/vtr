// Asks a flash chip who it is, on an SPI bus made of four ordinary pins: for a board whose SPI
// block is taken, or has no driver.
#include <array>
#include <cstdint>
#include <cstdio>
#include <vtr/serial_bus/driver.hpp>
#include <vtr/serial_bus/pin_spi.hpp>
#include <vtr/serial_bus/sim.hpp>

namespace sb = vtr::serial_bus;

// guide: maker
void show_maker(sb::spi_endpoint auto& flash) {
  std::array<std::uint8_t, 3> id{};
  if (const auto done = flash.transfer(sb::bytes(0x9f), id); !done)
    std::puts(describe(done.error()));
  else if (id[0] == 0x00 || id[0] == 0xff) // what a line reads that nobody drives
    std::puts("no chip answers");
  else
    std::printf("maker %02x, part %02x%02x\n", id[0], id[1], id[2]);
}
// guide: end

// The bench: a chip on four wires that shifts a command in and, when it was 0x9f, its identity
// out. It answers ones to anything else, when the clock did not rest low, and when it is gone.
struct chip_on_wires {
  bool there = true;
  bool selected = false, high = false, rested_low = false, line = false;
  int clocks = 0;
  unsigned command = 0;
  bool answer() const {
    const bool known =
        there && selected && rested_low && command == 0x9f && clocks > 8 && clocks <= 32;
    return !known || (0x00ef'4018u >> (32 - clocks) & 1) != 0;
  }
};
struct clock_pin {
  chip_on_wires& chip;
  void write(bool level) noexcept {
    if (chip.selected && level && !chip.high && chip.clocks++ < 8)
      chip.command = chip.command << 1 | (chip.line ? 1u : 0u);
    chip.high = level;
  }
};
struct data_pin {
  chip_on_wires& chip;
  void write(bool level) noexcept { chip.line = level; }
};
struct answer_pin {
  chip_on_wires& chip;
  bool read() noexcept { return chip.answer(); }
};
struct select_pin {
  chip_on_wires& chip;
  void write(bool level) noexcept {
    chip = {.there = chip.there, .selected = !level, .high = chip.high, .rested_low = !chip.high};
  }
};

int main() {
  chip_on_wires chip;
  sb::sim::clock delay;
  clock_pin clock{chip};
  data_pin out{chip};
  answer_pin in{chip};
  select_pin select{chip};

  // guide: use
  sb::pin_spi bus(delay, clock, out, in, select);
  sb::spi_device flash(bus, {.chip_select = 0, .max_hz = 1'000'000});
  show_maker(flash);
  // guide: end

  chip.there = false;
  show_maker(flash);
}
