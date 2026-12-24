# serial-bus: talk to a chip on I2C or SPI, and test it without one

You have a chip on a few wires and its data sheet, and nobody has written the driver.
Often that driver is a page of code: send a register number, read some bytes, look at a
bit. This library is what that page stands on. The code takes "something I can transfer
on", so the same lines run on your board's controller and on a simulated bus on your PC,
where the chip can be unplugged, slow or broken whenever you like.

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

// The program, written from the chip's data sheet. Seven registers from 0x00 on hold the
// time, two decimal digits to a byte: seconds, minutes, hours, weekday, day, month, year.
void show_time(vtr::serial_bus::i2c_endpoint auto& chip) {
  const std::array<std::uint8_t, 1> first_register{0x00};
  std::array<std::uint8_t, 7> t{};
  if (!chip.write_read(first_register, t)) {
    std::puts("the clock does not answer");
    return;
  }
  std::printf("20%02x-%02x-%02x %02x:%02x:%02x\n", t[6], t[5] & 0x1f, t[4], t[2], t[1], t[0]);
}

// The bench. A simulated chip says what it does with each byte: the one written chooses a
// register, and each one read comes from the next.
struct ds3231 final : vtr::serial_bus::sim::i2c_target {
  std::array<std::uint8_t, 7> registers{0x42, 0x05, 0x17, 0x04, 0x24, 0x12, 0x26};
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
}
```

<!-- output: examples/serial_bus_clock.out -->
```text
the clock does not answer
2026-12-24 17:05:42
```

`i2c_device` is one chip: a bus and an address, the 7-bit one. `write_read` is one
transaction, with the bytes that go out and the room for those that come back. The chip
answers in packed decimal, where 17:05 is `0x17 0x05`, so printing in hexadecimal prints
the time. Link `vtr::serial-bus`.

## See what is on the bus

New board, new wires: ask every address first. An empty write calls a chip and says
nothing to it.

<!-- example: examples/serial_bus_scan.cpp#scan -->
```cpp
// Calls each address and sends nothing. A chip that is there acknowledges its address.
void scan(sb::i2c_controller auto& bus) {
  int found = 0;
  for (std::uint8_t address = 0x08; address <= 0x77; ++address) {
    const auto answer = sb::i2c_device(bus, address).write({});
    if (answer) {
      std::printf("0x%02x answers\n", address);
      ++found;
    } else if (answer.error() != sb::bus_error::nak_address) {
      std::puts("the bus itself fails: look for a shorted line or a missing pull-up");
      return;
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
the bus itself fails: look for a shorted line or a missing pull-up
```

`sb` is short for `vtr::serial_bus`. The addresses below `0x08` and above `0x77` are
reserved. A few chips take an empty write for a command, so scan on the bench and not in
the product.

## Write a driver

Erasing a sector of a flash chip takes four commands and some patience. This is a W25Q,
on SPI, as a class that a program can keep:

<!-- example: examples/serial_bus_flash.cpp#driver -->
```cpp
// The part of a W25Q's driver that an erase needs.
template <sb::spi_endpoint Bus, sb::delay Delay>
class flash {
public:
  flash(Bus& bus, Delay& delay) : bus_(bus), delay_(delay) {}

  // Is a Winbond chip there? SPI has no acknowledge, so ask the chip who it is.
  sb::result<void> probe() {
    std::array<std::uint8_t, 3> id{};
    if (const auto sent = command({0x9f}, id); !sent)
      return sent;
    if (id[0] != 0xef)
      return std::unexpected(sb::device_error::wrong_id);
    return {};
  }

  // Erases the 4 KiB that hold `address`: 45 ms as a rule, 400 ms at most.
  sb::result<void> erase(std::uint32_t address) {
    if (const auto sent = command({0x06}); !sent) // allow the next command to write
      return sent;
    if (const auto sent = command({0x20, byte(address >> 16), byte(address >> 8), byte(address)});
        !sent)
      return sent;
    for (int ms = 0; ms <= 400; ++ms) {
      std::array<std::uint8_t, 1> status{};
      if (const auto sent = command({0x05}, status); !sent)
        return sent;
      if ((status[0] & 1) == 0) // no longer busy
        return {};
      delay_.wait_us(1000);
    }
    return std::unexpected(sb::device_error::not_ready);
  }

private:
  static std::uint8_t byte(std::uint32_t v) { return static_cast<std::uint8_t>(v); }
  // One command: the chip select goes low, `out` goes out, `in` comes back, and it goes high.
  sb::result<void> command(std::initializer_list<std::uint8_t> out,
                           std::span<std::uint8_t> in = {}) {
    return bus_.transfer(std::span(out.begin(), out.size()), in)
        .transform_error(sb::to_device_error);
  }
  Bus& bus_;
  Delay& delay_;
};
```

Three things in it carry over to most chips:

- **It asks who is there.** On I2C a missing chip refuses its address. SPI has no such
  answer: with nothing connected, a transfer succeeds and the bytes are mostly all ones.
- **Each `transfer` is one press of the chip select,** low before the first byte and high
  after the last. This chip starts to erase when the select goes high, so the command and
  its address go in one call.
- **It gives up.** The wait has the data sheet's limit in it. `delay` is anything with
  `wait_us(n) noexcept`, which waits at least that long.

`device_error` is a driver's vocabulary: the bus's own five errors, and what a chip can do
wrong, such as `wrong_id` and `not_ready`. `to_device_error` turns the first into the
second.

## Put it on a board

`bus` is then your board's controller. For the RP2350 there is one, and
[the thermometer's guide](../../../hal/ti/USAGE.md#put-it-on-a-board) shows it with its
pins and clocks. For another chip, a controller is a class with one function. This one
needs no SPI block at all, only four pins:

<!-- example: examples/serial_bus_pins.cpp#controller -->
```cpp
// Drives a bus by hand, in mode 0. `Pins` is the board's: it sets three pins and reads one.
template <class Pins>
class pin_spi {
public:
  explicit pin_spi(Pins& pins) : pins_(pins) {}

  sb::bus_result<void> transfer(const sb::spi_config& chip, std::span<const std::uint8_t> out,
                                std::span<std::uint8_t> in) noexcept {
    if (chip.mode != sb::spi_mode::mode0 || chip.chip_select != 0)
      return std::unexpected(sb::bus_error::fault); // what these pins cannot do
    pins_.select(false);                            // low: this chip is meant
    for (const std::uint8_t byte : out)
      exchange(byte);
    for (std::uint8_t& byte : in)
      byte = exchange(0x00);
    pins_.select(true);
    return {};
  }

private:
  std::uint8_t exchange(std::uint8_t out) noexcept {
    unsigned in = 0;
    for (int bit = 7; bit >= 0; --bit) {
      pins_.data((out >> bit & 1) != 0);
      pins_.clock(true); // both sides read their line now
      in = in << 1 | (pins_.answer() ? 1u : 0u);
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
mode 3 is refused
```

It has met a simulated chip and no real one, and it runs as fast as your pins switch: to
keep to a chip's `max_hz` it needs a pause at each edge. Give `max_hz` in any case. Its
default is 0, which the RP2350's controller refuses. An I2C controller is a class with
`write_read(address, out, in) noexcept`, of the same result type.

## When it goes wrong

No call throws. Each returns a `bus_result`, which holds a `bus_error` when it failed:

- `nak_address`: nothing answers at this address, or a chip that is busy. Check the wires
  and the address; some data sheets print it shifted left by one, with the direction bit.
- `nak_data`: the chip refused a byte. It has taken the ones before it.
- `arbitration`: another controller won the bus, or a line is stuck low. A chip that was
  interrupted while it sent can hold the line until it is clocked or loses its power.
- `timeout` and `fault`: the controller gave up, or could not do what was asked.

After any of them you do not know how much of a write arrived. Read back what matters.

## Testing your program

A chip on the simulated bus is a class that gets the bytes one at a time. This is as much
of the flash as its driver looks at. It takes its time on a simulated clock:

<!-- example: examples/serial_bus_flash.cpp#chip -->
```cpp
struct w25q final : sb::sim::spi_target {
  const sb::sim::clock& clock;
  std::uint64_t erase_us = 45'000; // how long an erase takes
  std::uint64_t busy_until = 0;
  std::vector<std::uint8_t> in; // the bytes since the chip select went low

  explicit w25q(const sb::sim::clock& c) : clock(c) {}
  void select(const sb::spi_config&) noexcept override { in.clear(); }
  std::uint8_t exchange(std::uint8_t byte) noexcept override {
    in.push_back(byte);
    if (in[0] == 0x9f && in.size() == 2)
      return 0xef; // the maker, right after the command
    return in[0] == 0x05 && clock.now_us() < busy_until ? 1 : 0;
  }
  void deselect() noexcept override { // an erase starts when the chip select goes high
    if (in.size() == 4 && in[0] == 0x20)
      busy_until = clock.now_us() + erase_us;
  }
};
```

The driver cannot tell the difference. Give it a good chip, one that is worn out, and none:

<!-- example: examples/serial_bus_flash.cpp#bench -->
```cpp
sb::sim::clock clock;           // also the delay: a wait moves it on
sb::sim::spi_controller<2> bus; // two chip selects
w25q part(clock);
bus.attach(0, part);

sb::spi_device wires(bus, {.chip_select = 0, .mode = sb::spi_mode::mode0, .max_hz = 50'000'000});
flash chip(wires, clock);
try_erase("healthy:", chip, clock);

part.erase_us = 10'000'000;
try_erase("worn out:", chip, clock);
part.erase_us = 45'000;

sb::spi_device no_wires(bus, {.chip_select = 1, .max_hz = 50'000'000});
flash absent(no_wires, clock);
try_erase("not there:", absent, clock);
```

Then break the bus. `inject` makes the transfer with a given number fail, counted from the
first one on this controller, so a loop can fail each of the driver's transfers in turn:

<!-- example: examples/serial_bus_flash.cpp#faults -->
```cpp
for (std::uint64_t nth = 0; nth < 4; ++nth) {
  clock.advance(1'000'000); // whatever ran before is over
  bus.inject({.transaction = bus.transactions() + nth, .error = sb::bus_error::timeout});
  char what[32];
  std::snprintf(what, sizeof what, "transfer %llu fails:", static_cast<unsigned long long>(nth));
  try_erase(what, chip, clock);
}
```

<!-- output: examples/serial_bus_flash.out -->
```text
healthy:             erased, after 45 ms
worn out:            still busy, after 401 ms
not there:           no W25Q there, after 0 ms
transfer 0 fails:    the bus failed, after 0 ms
transfer 1 fails:    the bus failed, after 0 ms
transfer 2 fails:    the bus failed, after 0 ms
transfer 3 fails:    the bus failed, after 0 ms
```

`try_erase` is a few lines of the example: it probes, erases, and prints the result and
the simulated time. The ten-second erase was over in no time at all.

What this shows is that your driver agrees with your reading of the data sheet. When both
come from the same misreading, only the chip will say so.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

Drivers of four real chips in this repository are built on it, and tested the way this
page shows. What every one of them writes again is missing here: a register read, a wait
with a limit, the text of an error.

- `const std::array<std::uint8_t, 1> first_register{0x00};` breaks 1: a register number
  needs an array of its own. Wanted: `chip.read_registers(0x00, t)`.
- `if (const auto sent = command({0x9f}, id); !sent)` breaks 1: each command is followed by
  a hand-over of its error, which hides the four commands. Wanted: `command({0x9f}, id);`,
  with an error that finds its own way out.
- `for (int ms = 0; ms <= 400; ++ms) {` breaks 4: every driver writes its bounded wait by
  hand. Wanted: `sb::wait_until(delay_, 400ms, [&] { return !busy(); })`.
- `return "the bus failed";` breaks 2: the errors have names in the source and no text.
  Wanted: `describe(done.error())`.
- `pins_.select(true);` breaks 4: a controller on pins is left for each board to write.
  Wanted: `sb::pin_spi bus(clock, out, in, select);`, on `gpio` pins.
- Held by the release check: `vtr/serial_bus/serial_bus.hpp spi_config`.
