# i2c: I2C chips read while the program does something else

Reading a sensor takes a hundred microseconds on the wire, and a memory chip is deaf for
milliseconds after each write. A program that waits for each of them does little else.
Here a question to a chip is a line with `co_await` in it. The task sleeps until the bus is
done, others run, and a queue gives the bus to one after the other.

If your program may stand still meanwhile, [serial-bus](../serial-bus/USAGE.md) is
simpler, and most chip drivers of this repository are written for it.

## A first program

Three rooms have a thermometer each, on one bus. The one in the cellar is broken off.

<!-- example: examples/i2c_rooms.cpp -->
```cpp
// Reads the temperature sensors of three rooms on one simulated I2C bus, all at once.
#include <cstdio>
#include <vtr/core/bytes.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/i2c/chip.hpp>
#include <vtr/i2c/sim.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>

namespace i2c = vtr::i2c;

// Shows one room. The sensor, a TMP117, has its temperature in register 0, in steps of 1/128
// of a degree.
vtr::task<void> show_room(const char* room, i2c::chip auto& sensor) {
  const auto bytes = co_await i2c::read_register<2>(sensor, 0x00);
  if (!bytes) {
    std::printf("%s: %s\n", room, describe(bytes.error()));
    co_return;
  }
  const auto steps = vtr::from_be<std::int16_t>(*bytes);
  if (steps == -32768) // what the chip has until it has measured once
    std::printf("%s: not yet\n", room);
  else
    std::printf("%s: %.2f C\n", room, steps / 128.0);
}

vtr::task<void> show_all(auto& kitchen, auto& cellar, auto& freezer) {
  co_await vtr::when_all(show_room("kitchen", kitchen), show_room("cellar", cellar),
                         show_room("freezer", freezer));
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
  vtr::paged_buffer_pool<> buffers(16); // what travels on the wire; before the bus
  i2c::sim::controller<3> bus;          // room for three chips
  tmp117 warm(21.5), cold(-18.25);
  bus.connect(i2c::address::seven(0x48), warm);
  bus.connect(i2c::address::seven(0x4a), cold);

  auto kitchen = i2c::chip_at(bus, buffers, 0x48, 400'000);
  auto cellar = i2c::chip_at(bus, buffers, 0x49, 400'000);
  auto freezer = i2c::chip_at(bus, buffers, 0x4a, 400'000);
  if (!kitchen || !cellar || !freezer)
    return 1;

  vtr::exec::run(show_all(*kitchen, *cellar, *freezer), bus);
  std::printf("%lld us on the bus\n", static_cast<long long>(bus.now().ns / 1000));
}
```

<!-- output: examples/i2c_rooms.out -->
```text
kitchen: 21.50 C
cellar: nobody answers at this address: check the wiring and the address pins
freezer: -18.25 C
267 us on the bus
```

`chip_at` gives a chip: its address, and the fastest clock that it can take.
`read_register<2>` sends the register's number and reads two bytes, in one transaction.
`from_be` makes a number of them: this chip sends the high byte first, as most do. To
send, there is `write_register(chip, 0x01, bytes)`. `exec::run` runs a task to its end and
drives the bus meanwhile. Link `vtr::i2c`, `vtr::executor` and `vtr::pools`.

The bytes on the wire live in the pool's buffers, since the bus works on them while your
task sleeps. A call takes one, and it goes back when the transaction has ended. **The pool
must outlive the bus**, and the bus every chip on it, so they are declared in this order.
The register's number is one of a buffer's bytes: with buffers of 16, a call moves up to 15
more. One that asks for more is refused with `invalid_argument`.

A chip that wants something else, such as a register number of two bytes, is asked with
`chip.device().transfer(...)`. There you lay out the buffer yourself, and
[`i2c.hpp`](include/vtr/i2c/i2c.hpp) says how.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Keep a number without power

An AT24C02 is a memory of 256 bytes. This counts how often a device was started:

<!-- example: examples/i2c_starts.hpp#count -->
```cpp
// Adds one to the number at 0x20 and returns it.
vtr::task<i2c::result<std::uint32_t>> count_start(vtr::io::timer_service auto& time,
                                                  i2c::chip auto& memory) {
  // While the memory stores what it was given it refuses its address, for 5 ms at most.
  const auto limit = vtr::time::milliseconds(10);
  const auto read = [&] { return i2c::read_register<4>(memory, 0x20); };

  const auto before = co_await i2c::when_ready(time, limit, read);
  if (!before)
    co_return std::unexpected(before.error());
  auto number = vtr::from_be<std::uint32_t>(*before);
  number = number == 0xffff'ffff ? 1 : number + 1; // a new chip is all ones

  const auto stored = co_await i2c::when_ready(
      time, limit, [&] { return i2c::write_register(memory, 0x20, vtr::to_be(number)); });
  if (!stored)
    co_return std::unexpected(stored.error());

  const auto after = co_await i2c::when_ready(time, limit, read); // did it keep it?
  if (!after)
    co_return std::unexpected(after.error());
  if (vtr::from_be<std::uint32_t>(*after) != number)
    co_return std::unexpected(i2c::error::fault);
  co_return number;
}
```

It reads the number back, since a chip whose write-protect pin is high takes the bytes and
forgets them. After a write the chip does not answer for some milliseconds. `when_ready`
asks again each millisecond while the address is refused, for 10 ms here, and returns any
other answer at once. Other tasks run meanwhile, and other chips get the bus between two
questions. A missing chip also refuses its address, so it is reported 10 ms late.

Two limits. The chip writes within a page of 8 bytes, so a longer text needs a write for
each page. And a chip that loses power while it stores may keep half of a number, or a bad
wire may give a wrong one, which this function would count on from. Where that matters,
keep two of them, each with a check sum.

A coroutine's frame comes from the heap: one for `count_start`, and one for each
`when_ready`, which an optimizing Clang can put into its caller's. Reading and writing a
register have no frame, and take nothing but the pool's buffer.

## Put it on a board

`count_start` takes any chip, so on a board only the bus is new. This is a Raspberry Pi
3 with no operating system:

<!-- example: examples/i2c_pi.cpp#board -->
```cpp
namespace pi = vtr::bcm2835;
namespace i2c = vtr::i2c;
using registers = vtr::regs::mmio_bus<>;

i2c::result<std::uint32_t> count_on(auto& bus, vtr::exec::executor& time, auto& buffers) {
  auto memory = i2c::chip_at(bus, buffers, 0x50, 100'000);
  if (!memory)
    return std::unexpected(memory.error());
  return vtr::exec::run(time, starts::count_start(time, *memory), bus);
}

// `core_hz` is the rate of the chip's core clock, from which the bus's is divided.
i2c::result<std::uint32_t> count_start_on_pi(std::uint32_t core_hz, bool on_qemu) {
  pi::gpio_bank<registers> pins(registers(0x3f20'0000));
  if (!pi::route(pins, pi::pin_groups::bsc1)) // GPIO 2 is SDA, GPIO 3 is SCL
    return std::unexpected(i2c::error::fault);

  pi::system_clock<registers> clock{registers(0x3f00'3000)};
  vtr::exec::executor time{vtr::time::clock_ref(clock)};
  vtr::paged_buffer_pool<> buffers(16); // before the bus, which writes to them
  // The last field: this memory allows it, not every chip does, and QEMU needs it.
  const pi::bsc_config config{.core_hz = core_hz, .restart_may_become_stop_start = true};
  if (on_qemu) {
    pi::bsc bus(registers(0x3f80'4000), clock, config);
    return count_on(bus, time, buffers);
  }
  // A real bus looks at its two wires as well, so that a short is an error. QEMU has none.
  const pi::bus_lines wires(registers(0x3f20'0000), 2, 3);
  pi::bsc bus(registers(0x3f80'4000), clock, config, wires);
  return count_on(bus, time, buffers);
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
- **A loop that comes late.** Between the register's number and the reading, this
  controller needs a `poll()` within one byte's time: 90 us at 100 kHz, 22 us at 400 kHz.
  Later, it ends the transaction (STOP) and would have to start a new one. An EEPROM does
  not mind, so the program above allows it with `restart_may_become_stop_start`. Another
  chip may have forgotten the register by then and send a wrong one, so without that field
  the read is `late`. Then ask again: a read of a register can be repeated, unless reading
  it changes something in the chip.
- **A busy chip and a bad wire.** QEMU's memory is ready at once, and it has no wires.
  This controller does not notice by itself that its data line is held low: it reads zeros
  from it, and a thermometer shows 0 degrees. That is what `wires` is for. With them the
  line is looked at before each START and after each STOP, and one that stays low is
  `bus_stuck`. A short that comes and goes in the middle of a transaction is not seen.

A loop that sleeps until the interrupt comes is in
[another demo](../../../platforms/aarch64-kernel/demo/bus_irq_demo.cpp). Controllers for
the Pi 5 are in [hal/rp1](../../../hal/rp1/README.md), and for other chips with the same
block in [hal/designware](../../../hal/designware/README.md). There is none for the buses
that Linux gives a program (`/dev/i2c-1`).

**A Raspberry Pi Pico 2** has a driver that waits for its bus. `i2c::immediate
bus(driver);` makes a bus for your tasks out of it, and
[rp2350's guide](../../../hal/rp2350/USAGE.md#two-tasks-at-once) has a whole program. The
tasks stay as they are, but nothing else runs during a transaction: 0.12 ms for a register
of two bytes at 400 kHz. Against that time it is nothing that `read_register` takes a fifth
more instructions than the bare `transfer`.

## When it goes wrong

Reading and writing a register do not throw: the result holds an `i2c::error`. `describe`
has a text for each to show, and they mean:

- `nack_address`: nothing at this address, or a chip that is busy.
- `nack_data`: the chip refused a byte. It has taken those before it.
- `clock_stretch_timeout`: the chip held the clock for longer than the controller allows.
- `bus_stuck`: a line stays low. A chip that was interrupted while it sent does that, and a
  missing pull-up or a short does it for good. The Pi 5's controller has tried to free it
  with nine clocks; the Pi 3's only says it, and only when it was given the wires.
- `arbitration_lost`: another controller has won the bus, or a line is held low. A Pico 2
  says this for a short.
- `timeout`: the transaction did not end in time. With more than 16 bytes on the Pi, it
  can also be your loop that came too late.
- `late`: your loop came too late for the next step, as above.
- `timed_out`: a limit of your own, from [`io::within`](../../io/async-io/README.md), ended
  the wait for the bus. A transaction that has begun may go on to its end.
- `fault`: the controller failed in another way.
- `no_buffer_space`: the pool had no buffer, or too many transactions are waiting; a
  controller takes 8 as it comes.
- `invalid_argument`: more bytes than a buffer holds. Nothing was sent.
- `unsupported`: this controller cannot do it. On the Pi a read must be the last part.
  The simulated bus takes one anywhere, so a test does not find that.

`chip_at` has errors too: `invalid_argument` for an address outside 0x08 to 0x77, and
`unsupported` for a clock that the controller cannot make. Some data sheets print the
address shifted left by one, with the direction bit: their 0xa0 is 0x50 here.

Not every controller can tell all of them apart: the Pi 3's never says that another one
won the bus. After a failed write, read back what matters.

## Testing your program

A chip on the simulated bus is a class with four functions. `start` is called for each
half of a register's reading, `stop` once at the end. This is the memory, with the rules
that a driver can break: it is deaf while it stores, and a page ends after 8 bytes.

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

The time is a simulated one. `exec::run` moves it on, for the executor's timers and for
the bus alike, when it gets both the simulator's world and the bus:

<!-- example: examples/i2c_starts.cpp#bench -->
```cpp
vtr::sim::world world;
vtr::sim::virtual_clock clock(world);
vtr::exec::executor time{vtr::time::clock_ref(clock)};
vtr::paged_buffer_pool<> buffers(16);
bus_type bus;
at24c02 part(bus);
bus.connect(i2c::address::seven(0x50), part);
auto memory = i2c::chip_at(bus, buffers, 0x50, 100'000);
if (!memory)
  return 1;

const auto start = [&] {
  const auto number = vtr::exec::run(time, starts::count_start(time, *memory), world, bus);
  if (number)
    std::printf("start number %u\n", *number);
  else if (number.error() == i2c::error::fault) // what count_start says when it is not there
    std::puts("the number was not kept");
  else
    std::puts(describe(number.error()));
};
```

Then the same `count_start` meets much that can go wrong:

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

const auto before = world.now();
part.ready = vtr::time::instant::max(); // a chip that never gets ready
start();
std::printf("gave up after %lld ms\n",
            static_cast<long long>((world.now() - before).ns / 1'000'000));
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
gave up after 10 ms
```

This takes no real time, and it is the same in every run. `bus.fail_next(...)` makes the
next transaction `timeout`, `fault` or `late`.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

A register is one line, and the same task runs on a simulated bus and on a board. There
are controllers for three families of chips, and one set of tests that each of them passes.
What lies under the bus is still left to you to get right.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `vtr::paged_buffer_pool<> buffers(16); // before the bus, which writes to them` breaks
  5: only the comment keeps the order of two lines. Wanted: the wrong order refused by the
  compiler.
- `{.core_hz = core_hz, .restart_may_become_stop_start = true};` breaks 3: whether a chip
  minds a STOP is said for every chip on the bus at once. Wanted: the field in the chip's
  own configuration.
- Held by the release check: `vtr/i2c/i2c.hpp device_config`.
