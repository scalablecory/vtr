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
```

<!-- output: examples/serial_bus_clock.out -->
```text
the clock does not answer
2026-12-24 17:05:42
2026-12-24 05:05:42 PM
the clock has to be set
```

`i2c_device` is one chip: a bus and an address, the 7-bit one. `write_read` is one
transaction, with the bytes that go out and the room for those that come back. The chip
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
// Reads one byte at each address. A chip that is there acknowledges the address first.
void scan(sb::i2c_controller auto& bus) {
  int found = 0;
  for (std::uint8_t address = 0x08; address <= 0x77; ++address) {
    std::array<std::uint8_t, 1> byte{};
    const auto answer = sb::i2c_device(bus, address).read(byte);
    if (answer) {
      std::printf("0x%02x answers\n", address);
      ++found;
    } else if (answer.error() != sb::bus_error::nak_address) {
      std::printf("0x%02x: %s\n", address, describe(answer.error()));
      if (answer.error() == sb::bus_error::arbitration)
        return; // and it would be so at every other address
    }
  }
  std::printf("%d found\n", found);
}
```

Two chips, and then the same bus with a line held low:

<!-- output: examples/serial_bus_scan.out -->
```text
0x57 answers
0x68 answers
2 found
0x57: another controller took the bus, or a line is held low: look for a short, a missing pull-up or a stuck device
```

`sb` is short for `vtr::serial_bus`. The addresses below `0x08` and above `0x77` are
reserved. A chip that is busy may refuse its address, and then the scan misses it.
Reading a byte can also have an effect, such as taking it out of a queue, so scan on the
bench and not in the product. Many scanners send an empty write instead. The RP2350's
controller cannot, and answers `fault`.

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

  sb::result<void> write(std::size_t address, std::span<const std::uint8_t> data) {
    if (address > size || data.size() > size - address)
      return std::unexpected(sb::device_error::out_of_range);
    while (!data.empty()) {
      // Past the end of a page the chip goes on at its start, so stop there.
      const std::size_t count = std::min(data.size(), page - address % page);
      std::array<std::uint8_t, 2 + page> out{byte(address >> 8), byte(address)};
      std::ranges::copy(data.first(count), out.begin() + 2);
      if (const auto sent = when_ready([&] { return bus_.write(std::span(out).first(2 + count)); });
          !sent)
        return sent;
      address += count;
      data = data.subspan(count);
    }
    return {};
  }

  sb::result<void> read(std::size_t address, std::span<std::uint8_t> data) {
    if (address > size || data.size() > size - address)
      return std::unexpected(sb::device_error::out_of_range);
    const std::array<std::uint8_t, 2> from{byte(address >> 8), byte(address)};
    return when_ready([&] { return bus_.write_read(from, data); });
  }

private:
  static std::uint8_t byte(std::size_t v) { return static_cast<std::uint8_t>(v); }

  // While it stores a page the chip refuses its address, for 10 ms at most (t_WR).
  sb::result<void> when_ready(auto transaction) {
    for (int ms = 0;; ++ms) {
      const sb::bus_result<void> done = transaction();
      if (done || done.error() != sb::bus_error::nak_address || ms == 10)
        return done.transform_error(sb::to_device_error);
      delay_.wait_us(1000);
    }
  }

  Bus& bus_;
  Delay& delay_;
};
```

What carries over to other chips:

- **One call is one transaction,** from START to STOP. The chip stores at the STOP, so
  the address and the data go out in one `write`, from one buffer.
- **The wait has an end,** and it comes from the data sheet. `delay` is anything with
  `void wait_us(std::uint32_t) noexcept` that waits at least that long. On a board it
  reads a timer.
- **A refusal is asked about again, and nothing else is.** Here `nak_address` means "not
  yet". A missing chip gives the same answer, and so is reported 10 ms later.

`sb::result` holds a `device_error`: the bus's own five errors, and what a chip or its
caller can do wrong, among them `out_of_range`, `not_ready`, `wrong_id` and
`verify_failed`. `to_device_error` turns the first kind into the second.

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

For another chip, a controller is a class with one function. This one needs no SPI block
at all, only four pins:

<!-- example: examples/serial_bus_pins.cpp#controller -->
```cpp
// Drives a bus by hand, in mode 0, for one chip. `Pins` is the board's: it sets three pins,
// reads one, and its `pause` lasts half a period of the clock that the chip can take.
template <class Pins>
class pin_spi {
public:
  explicit pin_spi(Pins& pins) : pins_(pins) {
    pins_.select(true); // high: no chip is meant
    pins_.clock(false);
  }

  sb::bus_result<void> transfer(const sb::spi_config& chip, std::span<const std::uint8_t> out,
                                std::span<std::uint8_t> in) noexcept {
    if (chip.mode != sb::spi_mode::mode0 || chip.chip_select != 0)
      return std::unexpected(sb::bus_error::fault); // what these pins cannot do
    pins_.select(false);
    for (const std::uint8_t byte : out)
      exchange(byte);
    for (std::uint8_t& byte : in)
      byte = exchange(0x00);
    pins_.pause();
    pins_.select(true);
    pins_.pause();
    return {};
  }

private:
  std::uint8_t exchange(std::uint8_t out) noexcept {
    unsigned in = 0;
    for (int bit = 7; bit >= 0; --bit) {
      pins_.data((out >> bit & 1) != 0);
      pins_.pause();
      pins_.clock(true); // each side reads its line now
      in = in << 1 | (pins_.answer() ? 1u : 0u);
      pins_.pause();
      pins_.clock(false);
    }
    return static_cast<std::uint8_t>(in);
  }
  Pins& pins_;
};
```

<!-- example: examples/serial_bus_pins.cpp#use -->
```cpp
pin_spi bus(pins);
sb::spi_device flash(bus, {.chip_select = 0, .mode = sb::spi_mode::mode0, .max_hz = 1'000'000});
const std::array<std::uint8_t, 1> who_are_you{0x9f};
std::array<std::uint8_t, 3> id{};
if (flash.transfer(who_are_you, id))
  std::printf("maker %02x, part %02x%02x\n", id[0], id[1], id[2]);
```

<!-- output: examples/serial_bus_pins.out -->
```text
maker ef, part 4018
```

It has met a simulated chip and no real one. `max_hz` means nothing to it: its `pause` is
what keeps to the chip's speed. An I2C controller is a class with
`write_read(std::uint8_t address, out, in) noexcept`, with the same two spans and the same
result. It owes its callers a limit on every wait, since a chip can hold the clock line.

## When it goes wrong

No call throws, and nothing warns you when you ignore a result. Each `bus_result` holds a
`bus_error` when the transfer failed. `describe` has a text for each of them to show, and
they mean:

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
    {.transaction = bus.transactions() + 6, .at_byte = 12, .error = sb::bus_error::timeout});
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
page shows. What most of them write again is missing here: a register read, a wait with a
limit.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `const std::array<std::uint8_t, 1> first_register{0x00};` breaks 1: a register number
  needs an array of its own. Wanted: `chip.read_registers(0x00, r)`.
- `return done.transform_error(sb::to_device_error);` breaks 1: every driver turns the
  bus's error into its own by hand. Wanted: `return done;`.
- `sb::result<void> write(std::size_t address, std::span<const std::uint8_t> data) {`
  breaks 2: a caller who drops the result hears nothing, as with the library's own calls.
  Wanted: a compiler warning, from a result that is `[[nodiscard]]`.
- `std::ranges::copy(data.first(count), out.begin() + 2);` breaks 4: a transaction takes
  one span, so an address in front of the data costs a copy. Wanted:
  `bus_.write(address_bytes, data)`.
- `for (int ms = 0;; ++ms) {` breaks 4: every driver writes its bounded wait by hand.
  Wanted: `sb::retry_for(delay_, 10ms, transaction)`.
- `const auto answer = sb::i2c_device(bus, address).read(byte);` breaks 4: a controller
  may refuse an empty write, and the concept does not say so. Wanted:
  `bus.probe(address)`.
- `return; // and it would be so at every other address` breaks 4: a program cannot ask a
  controller to free the bus. Wanted: `bus.recover()`.
- `if (const auto done = chip.transfer({}, in); !done) {` breaks 4: what arrives during
  the write is dropped. Wanted: a third form, `chip.exchange(out, in)`.
- `pins_.select(true);` breaks 4: a controller on pins is left for each board to write.
  Wanted: `sb::pin_spi bus(clock, out, in, select);`, on `gpio` pins.
- Held by the release check: `vtr/serial_bus/serial_bus.hpp spi_config`.
