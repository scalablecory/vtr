# i2c: I2C chips read while the program does something else

Reading a sensor takes a hundred microseconds on the wire, and a memory chip is deaf for
milliseconds after each write. A program that waits for each of them does little else.
Here a transaction is a line with `co_await` in it. The task sleeps until the bus is done,
others run, and a queue gives the bus to one after the other.

If your program may stand still meanwhile, [serial-bus](../serial-bus/USAGE.md) is
simpler, and most chip drivers of this repository are written for it.

## A first program

Three rooms have a thermometer each, on one bus. The one in the cellar is broken off.

<!-- example: examples/i2c_rooms.cpp -->
```cpp
// Reads the temperature sensors of three rooms on one simulated I2C bus, all at once.
#include <array>
#include <cstdio>
#include <vtr/coro/detached.hpp>
#include <vtr/i2c/sim.hpp>

namespace i2c = vtr::i2c;

// Shows one room. The sensor, a TMP117, has its temperature in register 0, two bytes, in
// steps of 1/128 of a degree.
vtr::task<void> show_room(const char* room, i2c::device auto& sensor, vtr::lease buffer) {
  buffer.append(3)[0] = std::byte{0x00}; // the register, then room for what it holds
  const auto done = co_await sensor.transfer(std::move(buffer), i2c::message::write_read(1, 2));
  if (!done.status) {
    std::printf("%s: %s\n", room, describe(done.status.error()));
    co_return;
  }
  const auto bytes = done.buffer.bytes();
  const auto steps = static_cast<std::int16_t>(std::to_integer<unsigned>(bytes[1]) << 8 |
                                               std::to_integer<unsigned>(bytes[2]));
  if (steps == -32768) // what the chip has until it has measured once
    std::printf("%s: not yet\n", room);
  else
    std::printf("%s: %.2f C\n", room, steps / 128.0);
}

// The bench: what the simulated sensor does with each byte.
struct tmp117 final : i2c::sim::target {
  explicit tmp117(double celsius) : steps(static_cast<int>(celsius * 128)) {}
  int steps;
  int sent = 0;
  bool start(bool) noexcept override { return true; } // this address is mine
  bool write(std::uint8_t reg) noexcept override {
    sent = 0;
    return reg == 0; // the one register that this model has
  }
  std::uint8_t read(bool) noexcept override {
    return static_cast<std::uint8_t>(sent++ == 0 ? steps >> 8 : steps);
  }
};

int main() {
  std::array<std::array<std::byte, 3>, 3> storage; // outlives the bus that writes to it
  i2c::sim::controller<3> bus;                     // room for three chips
  tmp117 warm(21.5), cold(-18.25);
  bus.connect(i2c::address::seven(0x48), warm);
  bus.connect(i2c::address::seven(0x4a), cold);

  auto kitchen = bus.attach({.address = i2c::address::seven(0x48), .max_hz = 400'000});
  auto cellar = bus.attach({.address = i2c::address::seven(0x49), .max_hz = 400'000});
  auto freezer = bus.attach({.address = i2c::address::seven(0x4a), .max_hz = 400'000});
  if (!kitchen || !cellar || !freezer)
    return 1;

  vtr::start_detached(show_room("kitchen", *kitchen, vtr::lease::borrow(storage[0])));
  vtr::start_detached(show_room("cellar", *cellar, vtr::lease::borrow(storage[1])));
  vtr::start_detached(show_room("freezer", *freezer, vtr::lease::borrow(storage[2])));
  std::puts("asked; free to do something else");

  while (bus.in_flight() != 0)
    if (!bus.poll()) // resumes a task whose transaction has ended
      bus.advance_to(bus.next_due());
  std::printf("%lld us on the bus\n", static_cast<long long>(bus.now().ns / 1000));
}
```

<!-- output: examples/i2c_rooms.out -->
```text
asked; free to do something else
kitchen: 21.50 C
cellar: nobody answers at this address: check the wiring and the address pins
freezer: -18.25 C
267 us on the bus
```

A transaction moves one buffer. Here that is one byte to send, the register, and two to
receive, and `write_read(1, 2)` says so. The numbers must add up to what was appended, or
the transfer is refused with `invalid_argument`. `attach` gives a device: an address, and
the fastest clock that the chip can take. Link `vtr::i2c`.

The `vtr::lease` is the buffer's owner. It goes into the transfer and comes back in
`done.buffer`, because the bus writes to it while your task sleeps. **The memory behind it
must outlive the bus**, and the bus every task that uses it, so `storage` comes first in
`main`. In a larger program the buffers come from a [pool](../../core/pools/README.md).
The buffer comes back full: to use it again, call `done.buffer.clear()` first.

The loop in `main` ends when nothing is on the bus. That is enough here, where the tasks
wait for nothing else. One that also sleeps for a second needs an
[executor](../../io/executor/README.md), and a loop that ends when the task has.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Keep a number without power

An AT24C02 is a memory of 256 bytes. This counts how often a device was started:

<!-- example: examples/i2c_starts.hpp#count -->
```cpp
// Adds one to the number at 0x20 and returns it. `buffer` is empty, with room for 5 bytes.
vtr::task<i2c::result<std::uint32_t>> count_start(i2c::device auto& memory, vtr::lease buffer) {
  const auto number_in = [](const vtr::lease& held) {
    std::uint32_t number = 0;
    for (const std::byte b : held.bytes().subspan(1))
      number = number << 8 | std::to_integer<std::uint32_t>(b);
    return number;
  };
  const auto read = i2c::message::write_read(1, 4); // send the address, then read the number
  buffer.append(5)[0] = std::byte{0x20};

  auto done = co_await when_ready(memory, std::move(buffer), read);
  if (!done.status)
    co_return std::unexpected(done.status.error());
  std::uint32_t number = number_in(done.buffer);
  number = number == 0xffff'ffff ? 1 : number + 1; // a new chip is all ones

  const auto bytes = done.buffer.bytes();
  for (std::size_t i = 0; i < 4; ++i)
    bytes[1 + i] = static_cast<std::byte>(number >> (24 - 8 * i));
  done = co_await when_ready(memory, std::move(done.buffer), i2c::message::write(5));
  if (!done.status)
    co_return std::unexpected(done.status.error());

  done = co_await when_ready(memory, std::move(done.buffer), read); // did it keep it?
  if (!done.status)
    co_return std::unexpected(done.status.error());
  if (number_in(done.buffer) != number)
    co_return std::unexpected(i2c::error::fault);
  co_return number;
}
```

It reads the number back, since a chip whose write-protect pin is high takes the bytes and
forgets them. After a write the chip does not answer for some milliseconds, and
`when_ready` asks until it does:

<!-- example: examples/i2c_starts.hpp#ready -->
```cpp
// One transaction, tried again while the chip refuses its address. It does so while it
// stores what it was given, for 5 ms at most. A try takes eleven clocks or more, so these
// go on for 11 ms.
vtr::task<i2c::completion> when_ready(i2c::device auto& memory, vtr::lease buffer,
                                      i2c::message message) {
  for (std::uint32_t tries = memory.clock_hz() / 1000;; --tries) {
    auto done = co_await memory.transfer(std::move(buffer), message);
    if (done.status || done.status.error() != i2c::error::nack_address || tries == 0)
      co_return done;
    buffer = std::move(done.buffer);
  }
}
```

It needs no timer, because each question takes its time on the wire. Other tasks run
meanwhile, and other devices get the bus between two questions. A missing chip also
refuses its address, so it is reported 11 ms late.

Two limits. The chip writes within a page of 8 bytes, so a longer text needs a write for
each page. And a chip that loses power while it stores may keep half of a number, or a bad
wire may give a wrong one, which this function would count on from. Where that matters,
keep two of them, each with a check sum.

A coroutine's frame comes from the heap: one for each `when_ready`, for `count_start`, for
the task around it and for its start. The transfer itself allocates nothing.

## Put it on a board

`count_start` takes any device, so on a board only the bus is new. This is a Raspberry Pi
3 with no operating system:

<!-- example: examples/i2c_pi.cpp#board -->
```cpp
namespace pi = vtr::bcm2835;
namespace i2c = vtr::i2c;
using registers = vtr::regs::mmio_bus<>;

vtr::task<void> keep(vtr::task<i2c::result<std::uint32_t>> work,
                     std::optional<i2c::result<std::uint32_t>>& out_number) {
  out_number = co_await std::move(work);
}

// `core_hz` is the rate of the chip's core clock, from which the bus's is divided.
i2c::result<std::uint32_t> count_start_on_pi(std::uint32_t core_hz, vtr::lease buffer) {
  pi::gpio_bank<registers> pins(registers(0x3f20'0000));
  if (!pi::route(pins, pi::pin_groups::bsc1)) // GPIO 2 is SDA, GPIO 3 is SCL
    return std::unexpected(i2c::error::fault);

  pi::system_clock<registers> clock{registers(0x3f00'3000)};
  // The last field: this memory allows it, not every chip does, and QEMU needs it.
  pi::bsc bus(registers(0x3f80'4000), clock,
              {.core_hz = core_hz, .restart_may_become_stop_start = true});
  auto memory = bus.attach({.address = i2c::address::seven(0x50), .max_hz = 100'000});
  if (!memory)
    return std::unexpected(memory.error());

  std::optional<i2c::result<std::uint32_t>> number; // empty until the task has ended
  if (!vtr::start_detached(keep(starts::count_start(*memory, std::move(buffer)), number)))
    return std::unexpected(i2c::error::fault); // no memory for the task
  while (!number.has_value())
    bus.poll(); // often: twice in the time that a byte takes
  return *number;
}
```

QEMU has a model of this board and of the memory, and there it counts:

<!-- expected: ../../../platforms/aarch64-kernel/CMakeLists.txt#kernel_guides_raspi3b_qemu -->
```text
guides: i2c: start number 1
guides: i2c: start number 2
```

It has not run on a real Pi. The addresses are the Pi 3's, and [a
demo](../../../platforms/aarch64-kernel/demo/guides_pi_demo.cpp) maps them. What QEMU does
not show:

- **The clock's rate.** The demo reads `core_hz` from a device tree made for QEMU, and the
  Pi's own tree does not have it. Set `core_freq` and `core_freq_min` to one value in
  config.txt and ask the firmware
  ([`firmware::clock_rate`](../../../hal/bcm2835/README.md)). With too low a number the
  bus runs too fast.
- **A loop that comes late.** Between the register's address and the reading, this
  controller needs a `poll()` within one byte's time: 90 us at 100 kHz, 22 us at 400 kHz.
  Later, it ends the transaction (STOP) and would have to start a new one. An EEPROM does
  not mind, so the program above allows it with `restart_may_become_stop_start`. Another
  chip may have forgotten the register by then and send a wrong one, so without that field
  the transfer is `fault`. `bus.missed_restarts()` went up if this was the reason. Then
  send the transfer again, unless its write did more than name a register.
- **A busy chip and a bad wire.** QEMU's memory is ready at once. And this controller does
  not notice a data line that is held low: it reads zeros from it.

A loop that sleeps until the interrupt comes is in
[another demo](../../../platforms/aarch64-kernel/demo/bus_irq_demo.cpp). Controllers for
the Pi 5 are in [hal/rp1](../../../hal/rp1/README.md), and for other chips with the same
block in [hal/designware](../../../hal/designware/README.md). There is none for the buses
that Linux gives a program (`/dev/i2c-1`).

## When it goes wrong

`transfer` does not throw. `done.status` holds an `i2c::error`, and `done.transferred`
says how many bytes had moved, at least. `describe` has a text for each error to show, and
they mean:

- `nack_address`: nothing at this address, or a chip that is busy.
- `nack_data`: the chip refused a byte. It has taken those before it.
- `clock_stretch_timeout`: the chip held the clock for longer than the controller allows.
- `bus_stuck`: a line is low, and nine clocks did not free it. A chip that was interrupted
  while it sent does that, and a missing pull-up or a short does it for good.
- `arbitration_lost`: another controller has won the bus.
- `timeout`: the transaction did not end in time. With more than 16 bytes on the Pi, it
  can also be your loop that came too late.
- `fault`: the controller failed in another way. On the Pi, a loop that came too late
  between the two halves of a `write_read` is one, and `missed_restarts()` counts those.
- `no_buffer_space`: too many transactions are waiting; a controller takes 8 as it comes.
- `invalid_argument`: the message does not fit the buffer.
- `unsupported`: this controller cannot do it. On the Pi a read must be the last part.
  The simulated bus takes one anywhere, so a test does not find that.

`attach` has errors too: `invalid_argument` for an address outside 0x08 to 0x77, and
`unsupported` for a clock that the controller cannot make. Some data sheets print the
address shifted left by one, with the direction bit: their 0xa0 is 0x50 here.

Not every controller can tell all of them apart: the Pi's reports neither a stuck bus nor
a lost one. After a failed write, read back what matters.

## Testing your program

A chip on the simulated bus is a class with four functions. `start` is called for each
half of a `write_read`, `stop` once at the end. This is the memory, with the rules that a
driver can break: it is deaf while it stores, and a page ends after 8 bytes.

<!-- example: examples/i2c_starts.cpp#chip -->
```cpp
struct at24c02 final : i2c::sim::target {
  explicit at24c02(const bus_type& b) : bus(b) { memory.fill(0xff); }
  const bus_type& bus; // for the time
  std::array<std::uint8_t, 256> memory;
  std::uint8_t at = 0; // the next byte's address; after 255 comes 0
  int got = 0;         // bytes written to it in this transaction
  bool write_protected = false;
  vtr::time::instant ready{};

  bool start(bool read) noexcept override {
    if (!read)
      got = 0;
    return bus.now() >= ready; // false: the address is not acknowledged
  }
  bool write(std::uint8_t byte) noexcept override {
    if (got++ == 0) {
      at = byte;
    } else {
      if (!write_protected)
        memory[at] = byte;
      at = static_cast<std::uint8_t>((at & ~7) | ((at + 1) & 7)); // round in 8 bytes
    }
    return true;
  }
  std::uint8_t read(bool) noexcept override { return memory[at++]; }
  void stop() noexcept override {
    if (got > 1)
      ready = bus.now() + vtr::time::milliseconds(5);
    got = 0;
  }
};
```

Then the same `count_start` meets everything that can go wrong. `start()` runs it once and
prints what it returned:

<!-- example: examples/i2c_starts.cpp#faults -->
```cpp
start();
start();

bus.stick_bus(5); // SDA is held low, for five clocks more
start();
bus.stick_bus(100); // and now for good
start();
bus.unstick_bus();

bus.stretch(0, vtr::time::milliseconds(30)); // the chip stops the clock, once
start();
part.write_protected = true;
start();
part.write_protected = false;

const auto before = bus.now();
part.ready = vtr::time::instant::max(); // a chip that never gets ready
start();
std::printf("gave up after %lld ms\n",
            static_cast<long long>((bus.now() - before).ns / 1'000'000));
```

<!-- output: examples/i2c_starts.out -->
```text
start number 1
start number 2
start number 3
a line of the bus stays low: look for a short, a missing pull-up or a stuck device
a device held the clock line low for too long
the number was not kept
nobody answers at this address: check the wiring and the address pins
gave up after 11 ms
```

Time stands still in the simulator until the loop in `main` moves it on, so all of this
takes no real time, and it is the same in every run. The bus has a clock of its own. A
program that also uses an executor must tie the two together, or it hangs: [the adc
guide](../adc/USAGE.md) shows how, under "Testing your program".

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The interface has controllers for three families of chips, and one set of tests that each
of them passes. What a program writes around it is still too much: the buffer's layout,
the loop, the wait for a busy chip.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `buffer.append(3)[0] = std::byte{0x00}; // the register, then room for what it holds`
  breaks 1: the one register number and the count of bytes are said twice, in the buffer
  and in the message. Wanted: `co_await sensor.read_register<2>(0x00)`.
- `const auto steps = static_cast<std::int16_t>(std::to_integer<unsigned>(bytes[1]) << 8 |`
  breaks 1: a number from two bytes takes two lines. Wanted:
  `load_be<std::int16_t>(bytes)`.
- `std::array<std::array<std::byte, 3>, 3> storage; // outlives the bus that writes to it`
  breaks 5: nothing but the comment keeps the memory alive for as long as the bus needs
  it. Wanted: a small buffer inside the operation, for transfers of a few bytes.
- `while (bus.in_flight() != 0)` breaks 4: each program writes the loop that drives the
  bus, and here one that never sleeps. Wanted: `bus.run(show_room(kitchen))`.
- `if (done.status || done.status.error() != i2c::error::nack_address || tries == 0)`
  breaks 4: every driver of a memory writes this wait. Wanted:
  `i2c::when_ready(memory, 10ms)`.
- `vtr::task<void> keep(vtr::task<i2c::result<std::uint32_t>> work,` breaks 1: a result
  can leave a task only through a task that stores it. Wanted:
  `bus.run(count_start(memory))`.
- Held by the release check: `vtr/i2c/i2c.hpp device_config`.
