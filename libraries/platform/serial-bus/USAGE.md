# serial-bus: talk to a chip on I2C or SPI, and test it without one

You have a chip on a few wires and its data sheet, and there is no driver for it. Often
that driver is a page of code: send a register number, read some bytes, look at a bit.
This library is what that page stands on. The code takes "something I can transfer on",
so the same lines run on your board's controller and on a simulated bus on your PC, where
the chip can be unplugged, slow or broken whenever you like.

A transfer here blocks until its bytes have moved. For a program that has to do other
things meanwhile, look at [i2c](../i2c/README.md) and [spi](../spi/README.md), whose
transfers are awaited.

## A first program

The DS3231 is the clock on many hobby boards. Its data sheet says: write the number of a
register, then read, and the bytes come from there on.

<!-- example: examples/serial_bus_clock.cpp -->
```cpp
// Reads the time from a DS3231 clock chip, on a simulated I2C bus with the chip on it.
#include <array>
#include <cstdio>
#include <vtr/serial_bus/driver.hpp>
#include <vtr/serial_bus/sim.hpp>

// The program, written from the chip's data sheet. The registers from 0x00 on are seconds,
// minutes, hours, weekday, day, month and year, two decimal digits to a byte.
void show_time(vtr::serial_bus::i2c_endpoint auto& chip) {
  std::array<std::uint8_t, 16> r{};
  if (const auto done = vtr::serial_bus::read_registers(chip, 0x00, r); !done) {
    std::printf("no time: %s\n", describe(done.error()));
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
```

<!-- output: examples/serial_bus_clock.out -->
```text
no time: nobody answers at this address: check the wiring and the address pins
2026-12-24 17:05:42
2026-12-24 05:05:42 PM
the clock has to be set
```

`i2c_device` is one chip: a bus and an address, the 7-bit one. `read_registers` fills `r`
from register `0x00` on, in one transaction, and says why when it could not. The chip
answers in packed decimal, where 17:05 is `0x17 0x05`, so printing in hexadecimal prints
the time. Link `vtr::serial-bus`.

Half of the program is about answers that look right and are not. The bus only says
whether the bytes arrived. What they mean is in the data sheet, and so is the bit that
says that they mean nothing.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## See what is on the bus

New board, new wires: ask every address first.

<!-- example: examples/serial_bus_scan.cpp#scan -->
```cpp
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
```

Then ask one of them who it is. Most chips are a table of registers, each with a number.
Write down the rows that you need, with the type that each holds:

<!-- example: examples/serial_bus_scan.cpp#who -->
```cpp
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
```

Where a chip sends the low byte first, the type is
`sb::register_of<std::uint16_t, std::endian::little>`.

A bus with two chips on it, then a thermometer, another chip at its address, none, and at
last a scan with a line held low:

<!-- output: examples/serial_bus_scan.out -->
```text
0x57 answers
0x68 answers
2 found
start: ok
it was told 0x0120
start: another part answers here, or nothing is connected: check the wiring
start: nobody answers at this address: check the wiring and the address pins
0x48: another controller took the bus, or a line is held low: look for a short, a missing pull-up or a stuck device
```

`sb` is short for `vtr::serial_bus`. The addresses below `0x08` and above `0x77` are
reserved. A chip that is busy may refuse its address, and then the scan misses it. `probe`
reads one byte, because some controllers cannot send an address alone. That can have an
effect, such as taking the byte out of a queue, so scan on the bench and not in the
product.

## Write a driver

The AT24C32 keeps 4 KiB without power, often on the same board as the clock. A write has
two rules that a first attempt gets wrong. The bytes must not run past the end of a
32-byte page, or they land at its start. And after each page the chip is deaf until it has
stored it. This class minds both:

<!-- example: examples/serial_bus_eeprom.cpp#driver -->
```cpp
template <sb::i2c_endpoint Bus, sb::delay Delay>
class at24c32 {
public:
  static constexpr std::size_t size = 4096, page = 32;
  at24c32(Bus& bus, Delay& delay) : bus_(bus), delay_(delay) {}

  // After an error the pages before it are stored, and the one under way may hold a part of its
  // new bytes.
  [[nodiscard]] sb::result<void> write(std::size_t address, std::span<const std::uint8_t> data) {
    if (address > size || data.size() > size - address)
      return std::unexpected(sb::device_error::out_of_range);
    while (!data.empty()) {
      // Past the end of a page the chip goes on at its start, so stop there.
      const auto part = data.first(std::min(data.size(), page - address % page));
      const auto stored = sb::when_ready(delay_, storing, [&] {
        return sb::write<page>(bus_, sb::bytes(address >> 8, address), part);
      });
      if (!stored)
        return stored;
      address += part.size();
      data = data.subspan(part.size());
    }
    return {};
  }

  [[nodiscard]] sb::result<void> read(std::size_t address, std::span<std::uint8_t> data) {
    if (address > size || data.size() > size - address)
      return std::unexpected(sb::device_error::out_of_range);
    return sb::when_ready(delay_, storing,
                          [&] { return bus_.write_read(sb::bytes(address >> 8, address), data); });
  }

private:
  // While it stores a page the chip refuses its address, for this long at most (t_WR).
  static constexpr auto storing = vtr::time::milliseconds(10);

  Bus& bus_;
  Delay& delay_;
};
```

What carries over to other chips:

- **One call is one transaction,** from START to STOP. The chip stores at the STOP, so
  the address and the data go out in one `sb::write`. It copies both onto the stack, here
  34 bytes, and `<page>` is the most that it takes.
- **The wait has an end,** and it comes from the data sheet. `delay` is anything with
  `void wait_us(std::uint32_t) noexcept` that waits at least that long. On a board it
  reads a timer.
- **A refused address is tried again, and nothing else is.** For `when_ready` it means
  "not yet". A missing chip gives the same answer, and so you hear "nobody answers" 10 ms
  later. A write that failed half way is yours to judge: the class says what may be left.
- **Put `when_ready` around one write or one read,** as `write` does here. In `read` the
  chip may take the address and refuse the rest, and then gets the address twice, which
  does no harm. A command that starts something must go out once: write it by itself, and
  put `when_ready` around the read of its answer.

`sb::result` holds a `device_error`: the bus's own five errors, and what a chip or its
caller can do wrong, among them `out_of_range`, `not_ready`, `wrong_id`, `verify_failed`
and `restarted`, for a chip whose power was gone and its settings with it.

For a chip that says with a bit that it is ready, there is
`sb::wait_until(delay, limit, every, ask)`, whose `ask` returns a `sb::result<bool>`.
[The thermometer's driver](../../../hal/ti/include/vtr/ti/tmp117.hpp) waits that way.

## A chip on SPI

SPI has no addresses. Each chip has a select line, and `transfer` holds it low for one
call: the bytes to send go first, then those to receive.

<!-- example: examples/serial_bus_oven.cpp#bus -->
```cpp
sb::sim::spi_controller<2> bus; // two chip selects
max31855 part;
bus.attach(0, part);
sb::spi_device oven(bus, {.chip_select = 0, .mode = sb::spi_mode::mode0, .max_hz = 5'000'000});
```

<!-- example: examples/serial_bus_oven.cpp#oven -->
```cpp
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
```

180 degrees, just below zero, a loose probe, and a select line with nothing on it:

<!-- output: examples/serial_bus_oven.out -->
```text
180.00 C
-0.25 C
the thermocouple is not connected
no chip answers
```

**Nobody says no on SPI.** With no chip there a transfer succeeds, and the bytes are
whatever the idle line reads: all ones here, all zeros on a board that pulls it down. So
look for something that only your chip sends. Some have an identity to read. This one has
two bits that are always 0, and a real reading is never 0 in all 32 unless the oven and
the chip are both at 0 C.

Give `max_hz`, the chip's limit, in every configuration. Its default is 0, which the
RP2350's controller refuses. What arrives while you send is dropped: a chip that needs
both directions at once cannot be used through this library.

For a flash chip there is a driver already: [spi-nor](../../storage/spi-nor/README.md).

## Put it on a board

`bus` is then your board's controller. The RP2350 has one for I2C and one for SPI, in
[hal/rp2350](../../../hal/rp2350/README.md), and
[the thermometer's guide](../../../hal/ti/USAGE.md#put-it-on-a-board) shows the I2C one
with its pins and clocks. Both were tested against models of the registers. Neither has
run on the chip.

When the SPI block is taken, or its driver is not here yet, four ordinary pins do. This
asks a flash chip for its maker and part:

<!-- example: examples/serial_bus_pins.cpp#maker -->
```cpp
void show_maker(sb::spi_endpoint auto& flash) {
  std::array<std::uint8_t, 3> id{};
  if (const auto done = flash.transfer(sb::bytes(0x9f), id); !done)
    std::puts(describe(done.error()));
  else if (id[0] == 0x00 || id[0] == 0xff) // what a line reads that nobody drives
    std::puts("no chip answers");
  else
    std::printf("maker %02x, part %02x%02x\n", id[0], id[1], id[2]);
}
```

<!-- example: examples/serial_bus_pins.cpp#use -->
```cpp
sb::pin_spi bus(delay, clock, out, in, select);
sb::spi_device flash(bus, {.chip_select = 0, .max_hz = 1'000'000});
show_maker(flash);
```

With the chip there, and without it:

<!-- output: examples/serial_bus_pins.out -->
```text
maker ef, part 4018
no chip answers
```

`clock`, `out`, `in` and `select` are the board's pins, [gpio's](../gpio/README.md) or
anything with a `write(bool)` or a `read()`. More select pins make room for more chips.
`delay` counts in microseconds, so the clock runs at 500 kHz at most, and the program does
nothing else during a transfer. This controller has met a simulated chip and no real one.

For a block of your own, a controller is a class with one function: `transfer` for SPI,
`write_read(std::uint8_t address, out, in) noexcept` for I2C. It owes its callers a limit
on every wait, since a chip can hold the clock line.

## When it goes wrong

No call throws, and the compiler warns you when you ignore a result. A driver of your own
gets that warning with `[[nodiscard]]`, as the memory above has it. Each `bus_result`
holds a `bus_error` when the transfer failed. `describe` has a text for each of them to
show, and they mean:

- `nak_address`: nothing answers at this address, or a chip that is busy. Check the wires
  and the address; some data sheets print it shifted left by one, with the direction bit.
  In a `write_read` the bytes may have been taken and only the read refused.
- `nak_data`: the chip refused a byte. It has taken the ones before it.
- `arbitration`: another controller won the bus, or a line is held low. A chip that was
  interrupted while it sent a 0 holds the line, even through a restart of your program.
  It lets go after up to nine clocks. The RP2350's controller sends them itself.
- `timeout`: the controller waited for as long as it is willing to.
- `fault`: it cannot do what was asked, or it failed in another way.

After the last three you do not know how much of a write arrived.

## Testing your program

A chip on the simulated bus is a class that gets the bytes one at a time. Give it the
rules that your driver could break, not only the answers that it hopes for. This one
stays in its page and is deaf while it stores:

<!-- example: examples/serial_bus_eeprom.cpp#chip -->
```cpp
struct at24c32_model final : sb::sim::i2c_target {
  explicit at24c32_model(const sb::sim::clock& c) : clock(c) { memory.fill(0xff); }
  const sb::sim::clock& clock;
  std::array<std::uint8_t, 4096> memory;
  std::uint64_t busy_until = 0;
  std::size_t at = 0;  // the next byte's address
  std::size_t got = 0; // bytes written to it in this transaction

  bool start(bool read) noexcept override {
    if (!read)
      got = 0;
    return clock.now_us() >= busy_until; // false: the address is not acknowledged
  }
  bool write(std::uint8_t byte) noexcept override {
    if (got++ < 2) {
      at = (at << 8 | byte) % memory.size();
    } else {
      memory[at] = byte;
      at = at / 32 * 32 + (at + 1) % 32; // round and round in the page
    }
    return true;
  }
  std::uint8_t read() noexcept override {
    const std::uint8_t byte = memory[at];
    at = (at + 1) % memory.size();
    return byte;
  }
  void stop() noexcept override { // now it stores what it got
    if (got > 2)
      busy_until = clock.now_us() + 5000;
    got = 0;
  }
};
```

A `write_read` calls `start(false)`, the writes, `start(true)`, the reads, and `stop()`
once. An SPI chip has `select`, `exchange` and `deselect`, as above.

<!-- example: examples/serial_bus_eeprom.cpp#bench -->
```cpp
sb::sim::clock clock; // time stands still but for the waits, and is the delay too
sb::sim::i2c_controller<1> bus;
at24c32_model part(clock);
bus.attach(0x57, part);

sb::i2c_device wires(bus, 0x57);
at24c32 memory(wires, clock);
keep(memory, 20, "a text that goes on in the next page"); // 20 + 36 > 32
```

`keep` writes the text, reads it back and prints both results. Now break things.
`inject` makes one transaction fail, counted from the first on this controller:

<!-- example: examples/serial_bus_eeprom.cpp#faults -->
```cpp
// The wire comes off in the second page, after the two address bytes and ten more.
bus.inject(
    {.transaction = bus.transactions() + 6, .at_byte = 12, .error = sb::device_error::timeout});
keep(memory, 20, "A TEXT THAT GOES ON IN THE NEXT PAGE");

keep(memory, 4090, "too long");

part.busy_until = ~0ull; // and now it never gets ready
const std::uint64_t before = clock.now_us();
keep(memory, 20, "anything");
std::printf("gave up twice in %d ms\n", static_cast<int>((clock.now_us() - before) / 1000));
```

<!-- output: examples/serial_bus_eeprom.out -->
```text
write: ok
read:  a text that goes on in the next page
write: the transfer did not finish in time: on I2C, a device may hold the clock line
read:  A TEXT THAT GOES ON IN the next page
write: the device does not accept this value
read:  the device does not accept this value
write: nobody answers at this address: check the wiring and the address pins
read:  nobody answers at this address: check the wiring and the address pins
gave up twice in 20 ms
```

The fourth line is the one to think about: half of the text is new. Where that matters,
write a check sum with the text, or write into a second place first.

The waits took no real time, since only `wait_us` moves the simulated clock. And
what this shows is that your driver agrees with your reading of the data sheet. When the
driver and the model share a misreading, only the chip will say so.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

Drivers of four real chips in this repository are built on it, and tested the way this
page shows. A register read, a wait with a limit and an address in front of data are one
line each. What keeps it from the higher grade is a mistake that the compiler lets pass.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `sb::spi_device flash(bus, {.chip_select = 0, .max_hz = 1'000'000});` breaks 2: without
  `max_hz` it compiles, and is refused when it runs. Wanted: a compiler error.
- Held by the release check: `vtr/serial_bus/serial_bus.hpp spi_config`.
