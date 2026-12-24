# regs: device registers that know what they allow

A data sheet says "bit 30, write 1 to clear", and a line of code three files away sets bit
1 with `|=` and clears it. This library lets you write the data sheet down once, as types.
From then on a write to a read-only register does not compile, changing one bit leaves the
error flags that you listed alone, and the driver runs on your PC before the board is
there.

## A first program

A serial port says hello. `send` is the driver, five statements over two registers; `main`
is the bench, a chip that has nothing but those two.

<!-- example: examples/regs_hello.cpp -->
```cpp
// Says hello on the serial port of a Raspberry Pi Pico 2, on a simulated one.
#include <cstdint>
#include <print>
#include <string_view>
#include <vtr/regs/regs.hpp>
#include <vtr/regs/sim.hpp>

using namespace vtr::regs;

// What a sender needs of the RP2350's UART: offsets, widths and bits from the data sheet.
struct data : reg<0x00, std::uint32_t, access::wo> {}; // a read would take a received byte
struct flags : reg<0x18, std::uint32_t, access::ro> {
  using fifo_full = field<flags, 5, 1, access::ro, bool>;
};

// The driver. False when the port takes no byte for a million looks: 6 ms or more at 150 MHz,
// and a byte takes 1 ms to leave at 9600 baud.
bool send(auto& uart, std::string_view text) {
  for (const unsigned char c : text) {
    for (int looks = 1; uart.template get<flags::fifo_full>(); ++looks)
      if (looks == 1'000'000)
        return false;
    uart.template write<data>(c);
  }
  return true;
}

// The bench: a chip with these two registers, whose data register prints what it is given.
int main() {
  sim_space<2> chip;
  chip.add<flags>();
  chip.add<data>(0, nullptr, [](void*, auto&, std::uint64_t byte) noexcept {
    std::print("{}", static_cast<char>(byte));
  });
  block uart(chip.bus());

  send(uart, "Hello from a Pico 2 that is still in the post.\n");

  chip.poke(flags::offset, flags::fifo_full::mask); // full, and nothing takes a byte out
  if (!send(uart, "Hello?\n"))
    std::println("the port is stuck");
}
```

<!-- output: examples/regs_hello.out -->
```text
Hello from a Pico 2 that is still in the post.
the port is stuck
```

A register is a type: its offset, its width and what may be done to it. A field is some of
its bits, with a type of its own, here `bool`. `block` does the reading and writing, and
only what each register allows: a `write<flags>` in this program is a compile error, and
so is a `read<data>`. (`.template` is what C++ asks for when `uart` is of any type; `main`
would write `uart.get<flags::fifo_full>()`.) Link `vtr::regs`.

On the bench, `sim_space<2>` has room for two registers. `add` declares one: its value at
the start, then what to call when the driver reads it and when it writes it. It returns
`false` when there is no room, or something at that offset already.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Change one bit, and lose nothing

Many registers mix bits that you own with flags that the device raises, and a flag is
cleared by writing 1 to it. Read the register, change your bit, write it back, and you
have cleared every flag that was up. List the flags in `fields`, and `set` and `modify`
write them as 0, which leaves them as they are.

<!-- example: examples/regs_control.cpp#register -->
```cpp
// The control register of a DMA channel in the RP2350. Writing 1 to an error flag clears it.
enum class size : std::uint8_t { byte, half, word };
struct control : reg<0x10, std::uint32_t, access::rw> {
  using enable = field<control, 0, 1, access::rw, bool>;
  using high_priority = field<control, 1, 1, access::rw, bool>;
  using data_size = field<control, 2, 2, access::rw, size>;
  using write_error = field<control, 29, 1, access::w1c, bool>;
  using read_error = field<control, 30, 1, access::w1c, bool>;
  using fields = field_list<write_error, read_error>; // the flags: written as 0 unless meant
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
chip.raise(control::offset, control::read_error::mask); // the channel hits a bad address
std::println("by hand:");
bus.write<std::uint32_t>(0x10, bus.read<std::uint32_t>(0x10) | 1u << 1);
report();

chip.raise(control::offset, control::read_error::mask);
std::println("set:");
channel.set<control::high_priority>(true);
report();

std::println("three at once:");
channel.modify<control>([](value<control>& c) {
  c.set<control::enable>(false);
  c.set<control::high_priority>(false);
  c.set<control::data_size>(size::word);
});
report();

std::println("clear, once it is dealt with:");
channel.clear<control::read_error>();
report();
```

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
```

`set` changes one field, `modify` as many as you like, `clear` takes one flag down and
leaves the others in `fields` up. In a register like this one each of them is one read and
one write, and nothing holds off an interrupt between the two: if a handler writes the
same register, that is yours to arrange. `write<control>(x)` writes `x` as it is, flags
included. A register that can only be written has nothing to keep: there `set` writes the
whole of it, the other fields as 0, so put several into one `value` and `write` that.

The access of a register or a field is what the data sheet's column says:

| Data sheet | Here | You can |
|---|---|---|
| RO, WO, RW | `ro`, `wo`, `rw` | read, write, or both |
| W1C | `w1c` | read it, and `clear` it |
| W1S | `w1s` | read it, and `trigger` it: writing 1 sets it |
| SC | `sc` | the same, and the device takes it down again |
| RC | `rc` | read the whole register once, since the read clears it: no `get` of one field |

One exception: `set` takes fields that are `rw`, also in a register that is `wo`, so
declare them that way there.

## Put it on the chip

The driver stays as it is. A bus with the device's address takes the place of the bench.

<!-- example: examples/regs_board.cpp#board -->
```cpp
// UART0 of an RP2350. The start-up code has set the clocks, the pins and the baud rate.
bool hello() {
  block uart(fixed_mmio_bus<0x4007'0000>{});
  return send(uart, "Hello from a Pico 2.\r\n");
}

// The same for an address that is known only when the program runs.
bool hello_at(std::uintptr_t address) {
  block uart(mmio_bus<>{address});
  return send(uart, "Hello from wherever I am.\r\n");
}
```

QEMU has no RP2350, so `hello` is compiled for a Cortex-M and not run. `hello_at` has been
booted: a test runs it in a 64-bit Arm image on QEMU, whose UART has these registers in
the same places.

With a fixed address the types leave nothing behind: a write of a constant is one store
instruction, and a `set` is a load, the masks and a store. A test reads the machine code
for that, from GCC 14 and Clang 20 at `-O2`, on x86-64.

The bus only loads and stores. The address has to be mapped as device memory. When the
device also uses your memory, a DMA engine for instance, two barriers are yours, from the
component `barrier`: `dma_wmb` between your last write to that memory and the register
that starts the device, and `dma_rmb` between the read that says it is done and your first
read of what it wrote.

## When it goes wrong

What a register does not allow stops the compiler. Clang says "no matching member function
for call to 'set'", and on the next lines the access that the field has and the one that
`set` wants.

What the compiler cannot know is whether you copied the data sheet right. Three slips stay
quiet:

- A flag that is not in `fields`. `set`, `modify`, `trigger` and the `clear` of another
  flag then write it back as read, which clears it.
- A flag that you `set` inside `modify`. There every field of the register can be set,
  the read-only ones and the flags too.
- A wrong offset or bit. On a chip that often reads as 0; a PCI device that is gone reads
  as all ones.

And hardware gets stuck. No call here waits, so each wait is a loop of yours, and it needs
a bound, as in `send`. A bound in looks is a bound in time only by way of the clock and
the bus. So make it several times what the device may take at its slowest, or, where the
board has a clock, ask that.

## Testing your program

The simulated chip keeps values and follows the access rules. What the device does by
itself is a function that you hang on a register: `on_read` gives the value a read sees,
`on_write` is told what was written. Both get the pointer that you gave to `add`, so one
register's event can `raise` a flag in another. Here they make a port that is slower than
the program:

<!-- example: examples/regs_model.cpp#model -->
```cpp
// A UART with a FIFO of 32 bytes, of which one goes out in the time of ten looks at the flags.
struct uart_model {
  sim_space<2> chip;
  std::string line; // what went into the FIFO
  int queued = 0, looks = 0, lost = 0;

  uart_model() {
    chip.add<data>(0, nullptr, &take, this);
    chip.add<flags>(0, &look, nullptr, this);
  }
  uart_model(const uart_model&) = delete; // the chip holds a pointer to it

private:
  static void take(void* self, sim_space<2>::slot&, std::uint64_t byte) noexcept {
    auto& port = *static_cast<uart_model*>(self);
    if (port.queued == 32) {
      ++port.lost;
      return;
    }
    ++port.queued;
    port.line += static_cast<char>(byte);
  }
  static std::uint64_t look(void* self, sim_space<2>::slot&) noexcept {
    auto& port = *static_cast<uart_model*>(self);
    if (++port.looks % 10 == 0 && port.queued > 0)
      --port.queued;
    return flags::fifo_full::encode(port.queued == 32);
  }
};
```

<!-- example: examples/regs_model.cpp#test -->
```cpp
uart_model port;
block uart(port.chip.bus());
const bool sent = send(uart, page);
std::println("{}: {} bytes arrived, {} lost, {} looks", sent ? "sent" : "stuck", port.line.size(),
             port.lost, port.looks);

uart_model hasty; // the same without a look at the flags
block unchecked(hasty.chip.bus());
for (const unsigned char c : page)
  unchecked.write<data>(c);
std::println("in haste: {} bytes arrived, {} lost", hasty.line.size(), hasty.lost);
```

An access that a chip would not take is counted, and the first is kept:

<!-- example: examples/regs_model.cpp#faults -->
```cpp
struct misplaced : reg<0x1c, std::uint32_t, access::ro> {}; // the flags are at 0x18
const std::uint32_t nothing = uart.read<misplaced>().raw();
uart.bus().write<std::uint32_t>(flags::offset, 0);
uart.bus().read<std::uint8_t>(data::offset);

const sim_fault first = port.chip.first_fault();
std::println("{} faults; the first at +{:02x}: {}, read as {:08x}", port.chip.faults(),
             first.offset, text_of(first.kind), nothing);
```

<!-- output: examples/regs_model.out -->
```text
sent: 200 bytes arrived, 0 lost, 1680 looks
in haste: 32 bytes arrived, 168 lost
3 faults; the first at +1c: no register there, read as ffffffff
```

End a driver's test with `faults() == 0`. From the test's side, `chip.peek(data::offset)`
and `poke` read and set the value that the chip keeps (`on_read` does not change that
one), and `raise` puts flags up. The simulated chip learns
its registers from the same types as the driver, so a slip in the data sheet's copy is in
both, and only a look at the data sheet or a real device finds it.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

It is ready to write drivers with: more than a dozen of this repository's hardware
components do, from a timer to a PCI Express network card. What it still asks of you is
typing, and care inside `modify`.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `using fifo_full = field<flags, 5, 1, access::ro, bool>;` breaks 1: the register and its
  access are said again for every field. Wanted: `using fifo_full = bit<5>;`, inside
  `flags`.
- `for (int looks = 1; uart.template get<flags::fifo_full>(); ++looks)` breaks 1: a driver
  for any bus is a template, and every call in it needs `.template`. Wanted:
  `uart.get(flags::fifo_full)`.
- `if (looks == 1'000'000)` breaks 4: every driver writes this loop, and the bound is easy
  to forget and to get wrong. Wanted: `uart.wait_until(flags::fifo_full, false, 5ms)`, on
  the board's clock.
- `using write_error = field<control, 29, 1, access::w1c, bool>;` breaks 4: a flag that
  the list below it leaves out is cleared by the first `set`. Wanted: the use of a flag
  that is not listed refused by the compiler.
- `static void take(void* self, sim_space<2>::slot&, std::uint64_t byte) noexcept {`
  breaks 1: a model's hooks go through `void*`. Wanted: a lambda that captures the model.
- `const char* text_of(fault_kind kind) {` breaks 2: the faults have names in the source
  and no text. Wanted: `describe(port.chip.first_fault())`.
- "`modify` can set every field of the register" breaks 4: the one place where a flag can
  still be cleared by accident. Wanted: `set` of a read-only field or a flag refused there
  too.
- "indexed register arrays" breaks 4: sixteen DMA channels are sixteen registers of the
  same shape, and the offset has to be worked out by hand. Wanted:
  `dma.set<control::enable>(channel, true)`.
- Held by the release check: `tests/asm_probe.cpp`.
