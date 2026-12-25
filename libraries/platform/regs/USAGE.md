# regs: device registers that know what they allow

A data sheet says "bit 30, write 1 to clear", and a line of code three files away sets bit
1 with `|=` and clears it. This library lets you write the data sheet down once, as types.
From then on a write to a read-only register does not compile, changing one bit leaves the
error flags alone, and the driver runs on your PC before the board is there.

## A first program

A serial port says hello. `send` is the driver, four statements over two registers; `main`
is the bench, a chip that has nothing but those two.

<!-- example: examples/regs_hello.cpp -->
```cpp
// Says hello on the serial port of a Raspberry Pi Pico 2, on a simulated one.
#include <chrono>
#include <cstdint>
#include <deque>
#include <print>
#include <string_view>
#include <vtr/regs/regs.hpp>
#include <vtr/regs/sim.hpp>
#include <vtr/regs/wait.hpp>

using namespace vtr::regs;
using namespace std::chrono_literals;

// What a sender needs of the RP2350's UART: offsets, widths and bits from the data sheet.
struct data : reg<0x00, std::uint32_t, access::wo> {}; // a read would take a received byte
struct flags : reg<0x18, std::uint32_t, access::ro> {
  static constexpr bit<5> fifo_full{};
};

// The driver. False when the port takes no byte for 5 ms: at 9600 baud one leaves in 1 ms.
bool send(auto& uart, std::string_view text, auto& clock) {
  for (const unsigned char c : text) {
    if (!wait_until(uart, flags::fifo_full, false, 5ms, clock))
      return false;
    uart.write(data{}, c);
  }
  return true;
}

// The bench: a chip with these two registers, and the bytes that wait in it, 32 at most. One
// leaves while the driver looks at the flags, if there is a cable.
int main() {
  std::deque<char> fifo;
  bool cable = true;
  sim_space<2> chip;
  chip.add(data{}, on_write([&](std::uint32_t c) { fifo.push_back(static_cast<char>(c)); }));
  chip.add(flags{}, on_read([&] {
             if (cable && !fifo.empty()) {
               std::print("{}", fifo.front());
               fifo.pop_front();
             }
             return flags::fifo_full(fifo.size() == 32);
           }));
  block uart(chip.bus());
  std::chrono::steady_clock clock;

  send(uart, "Hello from a Pico 2 that is still in the post.\n", clock);
  while (!fifo.empty()) // the last bytes
    (void)uart.get(flags::fifo_full);

  cable = false;
  if (!send(uart, "Is there anybody at the other end of this cable?\n", clock))
    std::println("the port is stuck");
}
```

<!-- output: examples/regs_hello.out -->
```text
Hello from a Pico 2 that is still in the post.
the port is stuck
```

A register is a type: its offset, its width and what may be done to it. A field is some of
its bits: `bit<5>` is a `bool`, `bits<2, 2>` is two bits from bit 2 on. `block` does the
reading and writing, and only what each register allows: a `write(flags{}, 1)` in this
program is a compile error, and so is a `read(data{})`. Link `vtr::regs`.

`wait_until` looks at a field until it is as you want it, or until the time is up. The
clock is anything with a `now()`: here the one of the standard library, on a board the
board's.

On the bench, `sim_space<2>` has room for two registers. `add` declares one, with what the
device does when the driver reads it or writes it. It returns `false` when there is no
room, or something at that offset already.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Change one bit, and lose nothing

Many registers mix bits that you own with flags that the device raises, and a flag is
cleared by writing 1 to it. Read the register, change your bit, write it back, and you
have cleared every flag that was up. So say in the register's type which bits are such
flags. `set` and `modify` write them as 0, which leaves them as they are.

<!-- example: examples/regs_control.cpp#register -->
```cpp
// The control register of a DMA channel in the RP2350. Bits 29 and 30 are error flags: writing
// 1 to one clears it.
enum class size : std::uint8_t { byte, half, word };
struct control : reg<0x10, std::uint32_t, access::rw, w1c<29, 30>> {
  static constexpr bit<0> enable{};
  static constexpr bit<1> high_priority{};
  static constexpr bits<2, 2, size> data_size{};
  static constexpr bit<29> write_error{};
  static constexpr bit<30> read_error{};
};
```

To see what happens, put a `traced_bus` between the block and the device. It hands each
access to a function of yours: a write before it is done, a read after, when its value is
known. (So a read that hangs the machine is the one after the last line of the trace.)

<!-- example: examples/regs_control.cpp#trace -->
```cpp
// Prints each access; the bus passes it on.
auto print = [](bool write, std::uint32_t offset, unsigned, std::uint64_t value) {
  std::println("  {} +{:02x}: {:08x}", write ? "write" : "read ", offset, value);
};
traced_bus bus(chip.bus(), print);
block channel(bus);
```

Now a read error comes up, and the channel gets a higher priority: once by hand, once with
`set`. `report` looks at the flag with `chip.peek`, which is no access of the driver's.

<!-- example: examples/regs_control.cpp#change -->
```cpp
chip.raise(control::offset, control::read_error.mask); // the channel hits a bad address
std::println("by hand:");
bus.write<std::uint32_t>(0x10, bus.read<std::uint32_t>(0x10) | 1u << 1);
report();

chip.raise(control::offset, control::read_error.mask);
std::println("set:");
channel.set(control::high_priority, true);
report();

std::println("three at once:");
channel.set(control::enable(false), control::high_priority(false),
            control::data_size(size::word));
report();

std::println("clear, once it is dealt with:");
channel.clear(control::read_error);
report();
```

`set` changes one field or several, in one read and one write; `clear` takes one flag down
and leaves the others up. When the new value depends on the old one, `modify<control>`
hands you the register's contents and writes back what you made of them. Nothing holds off
an interrupt between the read and the write: if a handler writes the same register, that
is yours to arrange. `write(control{}, x)` writes `x` as it is, flags included. A register
that can only be written has nothing to keep: there `set` writes the whole of it, the
fields that you do not name as 0.

What the data sheet's column says is the access of a register, or of some of its bits:

| Data sheet | Here | You can |
|---|---|---|
| RO, WO, RW | `ro`, `wo`, `rw` | read, write, or both |
| W1C | `w1c` | read it, and `clear` it |
| W1S | `w1s` | read it, and `trigger` it: writing 1 sets it |
| SC | `sc` | the same, and the device takes it down again |
| RC | `rc` | read the whole register once, since the read clears it: no `get` of one field |

## One of sixteen

A DMA controller has the same registers for each channel, some bytes further on. Write
them down once, with offsets from the start of a channel, and say where the channels are.
`at` gives you one of them, a block like any other.

<!-- example: examples/regs_control.cpp#channels -->
```cpp
using channels = array<0x00, 0x40, 16>; // sixteen of them, 0x40 bytes apart
std::println("channel 3:");
at(channel, channels{}, 3).set(control::enable, true);
```

It is the last part of the same program, which prints:

<!-- output: examples/regs_control.out -->
```text
by hand:
  read  +10: 40000001
  write +10: 40000003
  the read error is gone
set:
  read  +10: 40000003
  write +10: 00000003
  the read error is kept
three at once:
  read  +10: 40000003
  write +10: 00000008
  the read error is kept
clear, once it is dealt with:
  read  +10: 40000008
  write +10: 40000008
  the read error is gone
channel 3:
  read  +d0: 00000000
  write +d0: 00000001
```

A channel that does not exist is a panic, not a write to whatever comes after the last.

## Put it on the chip

The driver stays as it is. A bus with the device's address takes the place of the bench,
and the chip's timer that of the PC's clock.

<!-- example: examples/regs_board.cpp#board -->
```cpp
// The RP2350's TIMER0 counts microseconds. An hour and twelve minutes fit into 32 bits, and the
// difference of two readings is right when it starts again from 0.
struct count : reg<0x28, std::uint32_t, access::ro> {};
struct board_clock {
  block<fixed_mmio_bus<0x400b'0000>> timer;
  std::uint32_t now() noexcept { return timer.read(count{}).raw(); }
};

// UART0 of an RP2350. The start-up code has set the clocks, the pins and the baud rate.
bool hello() {
  block uart(fixed_mmio_bus<0x4007'0000>{});
  board_clock clock;
  return send(uart, "Hello from a Pico 2.\r\n", 5000u, clock);
}
```

Early in a program there may be no clock yet. Then count the looks, and allow many more
than the device can need:

<!-- example: examples/regs_board.cpp#anywhere -->
```cpp
// The time that nobody told us: it counts the looks.
struct looks {
  unsigned seen = 0;
  unsigned now() noexcept { return seen++; }
};

// A UART whose address is known only when the program runs, on a board whose clock is not. A
// million looks take many times longer than a byte.
bool hello_at(std::uintptr_t address) {
  block uart(mmio_bus<>{address});
  looks clock;
  return send(uart, "Hello from wherever I am.\r\n", 1'000'000u, clock);
}
```

QEMU has no RP2350, so `hello` is compiled for a Cortex-M and not run. `hello_at` has been
booted: a test runs it in a 64-bit Arm image on QEMU, whose UART has these registers in
the same places.

With a fixed address the types leave nothing behind: a write of a constant is one store
instruction, and a `set`, of one field or of two, is a load, the masks and a store. A test
reads the machine code for that, from GCC 14 and Clang 20 at `-O2`, on x86-64.

The bus only loads and stores. The address has to be mapped as device memory. When the
device also uses your memory, a DMA engine for instance, two barriers are yours, from the
component `barrier`: `dma_wmb` between your last write to that memory and the register
that starts the device, and `dma_rmb` between the read that says it is done and your first
read of what it wrote.

`wait_until` gives nothing else a turn while it waits. That is right for the microseconds
that a FIFO takes. A driver that waits for a disk wants an interrupt or a timer.

## When it goes wrong

What a register does not allow stops the compiler. Clang says "no matching member function
for call to 'set'", and on the next lines the access that the field has and the one that
`set` wants. A field that covers a flag and its neighbour is refused too, as are fields of
two registers in one `set`.

What the compiler cannot know is whether you copied the data sheet right. Two slips stay
quiet:

- A flag that you did not declare as one. The next `set` in its register writes it back as
  read, which clears it.
- A wrong offset or bit. On a chip that often reads as 0; a PCI device that is gone reads
  as all ones.

And hardware gets stuck. `wait_until` returns `false` then, and the compiler warns when
you do not look at it.

You may meet a second way to write a register, with `using enable = field<control, 0, 1,
access::rw, bool>;`, a list `using fields = field_list<...>` of its flags, and calls like
`channel.set<control::enable>(true)`. It is the older one, and most drivers in this
repository use it. Both do the same. Use one of them in a register, not both.

## Testing your program

The simulated chip keeps values and follows the access rules. What the device does by
itself is a function that you hang on a register: `on_read` gives the value that a read
sees, `on_write` is told what was written. Here they make a port that is slower than the
program:

<!-- example: examples/regs_model.cpp#model -->
```cpp
// A UART with a FIFO of 32 bytes, of which one goes out in the time of ten looks at the flags.
// It has its own time, so the test takes none.
struct uart_model {
  sim_space<2> chip;
  std::string line; // what went into the FIFO
  int queued = 0, looks = 0, lost = 0;
  unsigned now() noexcept { return static_cast<unsigned>(looks) * 100; } // microseconds

  uart_model() {
    chip.add(data{}, on_write([this](std::uint32_t byte) {
               if (queued == 32) {
                 ++lost;
                 return;
               }
               ++queued;
               line += static_cast<char>(byte);
             }));
    chip.add(flags{}, on_read([this] {
               if (++looks % 10 == 0 && queued > 0)
                 --queued;
               return flags::fifo_full(queued == 32);
             }));
  }
  uart_model(const uart_model&) = delete; // the chip holds a pointer to it
};
```

<!-- example: examples/regs_model.cpp#test -->
```cpp
uart_model port;
block uart(port.chip.bus());
const bool sent = send(uart, page, port);
std::println("{}: {} bytes arrived, {} lost, {} looks", sent ? "sent" : "stuck", port.line.size(),
             port.lost, port.looks);

uart_model hasty; // the same without a look at the flags
block unchecked(hasty.chip.bus());
for (const unsigned char c : page)
  unchecked.write(data{}, c);
std::println("in haste: {} bytes arrived, {} lost", hasty.line.size(), hasty.lost);
```

The port is its own clock, so `send(uart, page, port)` waits for as long as the model
says, and the test for no time at all.

An access that a chip would not take is counted, and the first is kept:

<!-- example: examples/regs_model.cpp#faults -->
```cpp
struct misplaced : reg<0x1c, std::uint32_t, access::ro> {}; // the flags are at 0x18
const std::uint32_t nothing = uart.read(misplaced{}).raw();
uart.bus().write<std::uint32_t>(flags::offset, 0);
uart.bus().read<std::uint8_t>(data::offset);

const sim_fault first = port.chip.first_fault();
std::println("{} faults; the first at +{:02x}: {}, read as {:08x}", port.chip.faults(),
             first.offset, describe(first.kind), nothing);
```

<!-- output: examples/regs_model.out -->
```text
sent: 200 bytes arrived, 0 lost, 1680 looks
in haste: 32 bytes arrived, 168 lost
3 faults; the first at +1c: there is no register at this offset, read as ffffffff
```

End a driver's test with `faults() == 0`. From the test's side, `chip.peek(data::offset)`
and `poke` read and set the value that the chip keeps (`on_read` does not change that
one), and `raise` puts flags up. The simulated chip learns its registers from the same
types as the driver, so a slip in the data sheet's copy is in both, and only a look at the
data sheet or a real device finds it.

A hook is copied into the chip, so it is small: a lambda that captures one or two things,
by reference or as `this`.

## Where it stands

Grade: **shippable**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

It is ready to write drivers with: more than a dozen of this repository's hardware
components do, from a timer to a PCI Express network card.

In `static constexpr bit<5> fifo_full{};` the words `static constexpr` and the braces say
nothing about the register. C++ wants them for a member that is a value, and a macro that
hides them would cost more than it saves.

- Held by the release check: `tests/asm_probe.cpp`.
