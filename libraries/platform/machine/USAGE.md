# machine: the ground that drivers stand on

You bring up a board, or write a driver that is to run on more than one. Then you meet two
faults that are a pain to find with the hardware on the desk: a console that hangs the
whole system because nobody reads it, and a buffer in which the device's data has not
arrived although the transfer succeeded. This library has the parts that prevent both, and
the short list of things that a board must offer for a driver to run on it. If you write
an application, you will not need it: the driver that you use brings it along.

## A first program

This is a console on a serial port. In the middle of it somebody closes the terminal.

<!-- example: examples/machine_console.cpp -->
```cpp
// A console on a serial port, and what it costs when the far end stops reading. Port and far end
// are simulated, with a clock of their own.
#include <cstdint>
#include <print>
#include <string>
#include <string_view>
#include <vtr/machine/machine.hpp>
#include <vtr/machine/serial_line.hpp>

namespace machine = vtr::machine;

// The far end takes a byte out of the port each 87 us, as at 115200 baud, or takes none.
struct far_end {
  std::uint64_t now_us = 0;
  int queued = 0;
  bool reading = true;
  std::string text;
};

// The port: what your board's UART has to answer.
struct uart {
  far_end* wire;
  bool room() noexcept { return wire->queued < 16; }
  void send(std::uint8_t byte) noexcept {
    ++wire->queued;
    wire->text += static_cast<char>(byte);
  }
  std::uint64_t ticks() noexcept { return wire->now_us; }
  std::uint64_t stall_ticks() noexcept { return 100'000; } // 100 ms
  void pause() noexcept {                                  // time passes
    if (++wire->now_us % 87 == 0 && wire->reading && wire->queued > 0)
      --wire->queued;
  }
};

class console {
public:
  explicit console(far_end& wire) : line_(uart{&wire}) {}
  void write(std::string_view text) {
    if (const std::uint64_t lost = line_.begin()) { // the port takes text again
      put("[" + std::to_string(lost) + " characters lost]\n");
      line_.not_told(lost); // counts them again if that did not get through either
    }
    put(text);
  }

private:
  void put(std::string_view text) {
    for (const char c : text)
      line_.put(c);
  }
  machine::serial_line<uart> line_;
};
static_assert(machine::console<console>);

int main() {
  far_end wire;
  console out(wire);
  const auto timed = [&](std::string_view what, std::string_view text) {
    const std::uint64_t start = wire.now_us;
    out.write(text);
    std::println("{}: {:.1f} ms", what, static_cast<double>(wire.now_us - start) / 1000);
  };

  timed("a line", "vtr: network up, 192.0.2.7\n");
  wire.reading = false; // somebody closes the terminal
  timed("the first line that nobody reads", "vtr: 1 client\n");
  timed("the next", "vtr: 2 clients\n");
  timed("and the next", "vtr: 3 clients\n");
  wire.reading = true;
  wire.queued = 0;
  timed("a line that is read", "vtr: 4 clients\n");

  std::print("\nwhat arrived:\n{}", wire.text);
}
```

<!-- output: examples/machine_console.out -->
```text
a line: 1.0 ms
the first line that nobody reads: 100.0 ms
the next: 0.0 ms
and the next: 0.0 ms
a line that is read: 1.9 ms

what arrived:
vtr: network up, 192.0.2.7
[44 characters lost]
vtr: 4 clients
```

A loop that waits for room in the port would still be waiting. Here the first text that
nobody reads costs 100 ms, the ones after it one look at the port each, and when the far
end is back it hears how much it missed.

`uart` is all that you write for your board: is there room, send a byte, what time is it,
how long may a text wait, and what to do between two looks. The clock has to go on with
interrupts off. `serial_line` does the rest, and turns `\n` into `\r\n`. It is for one
context at a time, so two cores need a lock around it.

A slow far end is not a dead one. At 6,400 baud or more nothing is lost with a bound of
100 ms. One that takes a byte only now and then can hold a long text for seconds, so size
your texts with that in mind. Before a panic's last words, `try_again()` waits once more.

Link `vtr::machine`.

## Give a device a buffer that it can reach

A device that reads and writes memory by itself (DMA) may count addresses its own way, may
reach only part of the memory, and on many Arm boards does not see what is in the
processor's cache. A `dma_domain` is memory as one device sees it. The driver asks it for
each address, and says when the device is done:

<!-- example: examples/machine_dma.cpp#driver -->
```cpp
// Reads a sector into an empty buffer. Null, or why not.
template <machine::dma_domain Memory>
const char* read_sector(disk& device, Memory& memory, vtr::lease& buffer) {
  if (buffer.tailroom() < 512)
    return "too small";
  if (!machine::owns_dma_lines<Memory>(buffer, 0, 512))
    return "shares a cache line with other data";
  const auto direction = machine::dma_read_direction(buffer);
  const auto address = memory.map(buffer, direction);
  if (!address)
    return "out of the disk's reach";
  device.read(*address);
  memory.unmap(buffer, direction);
  buffer.commit(512);
  return nullptr;
}
```

A `vtr::lease` is a buffer with its owner's name on it, from the library `buffer`: some
bytes that are filled, and room after them (`tailroom`), which `commit` counts as filled.

The board says how its memory looks. `linear_dma_domain` makes a domain of that and of a
window, the part that the device reaches and what it calls it. On a real board, `phys_of`
knows the page tables, and `clean` and `invalidate` are cache instructions. Here they copy
between two arrays, so that a forgotten one shows on your PC:

<!-- example: examples/machine_dma.cpp#board -->
```cpp
// 8 KiB of memory at 0x80000000, twice: as the processor sees it through its cache, and as it
// is in the chips. Only clean and invalidate make the two agree, one line of 64 bytes at a time.
struct board {
  alignas(64) static inline std::array<std::byte, 8192> cache, chips;

  static constexpr bool coherent = false;
  static vtr::phys_addr phys_of(const void* p) noexcept {
    const auto offset = static_cast<const std::byte*>(p) - cache.data();
    return vtr::phys_addr{0x8000'0000 + static_cast<std::uint64_t>(offset)};
  }
  static void clean(std::span<const std::byte> s) noexcept { copy_lines(s, cache, chips); }
  static void invalidate(std::span<const std::byte> s) noexcept { copy_lines(s, chips, cache); }

private:
  static void copy_lines(std::span<const std::byte> s, const auto& from, auto& to) noexcept {
    const auto start = static_cast<std::size_t>(s.data() - cache.data());
    for (std::size_t at = start / 64 * 64; at < start + s.size(); at += 64)
      std::memcpy(&to[at], &from[at], 64);
  }
};
```

<!-- example: examples/machine_dma.cpp#use -->
```cpp
// The disk reaches the first 4 KiB of the memory, and calls them 0xc0000000.
machine::linear_dma_domain<board> memory(
    {vtr::phys_addr{0x8000'0000}, vtr::dma_addr{0xc000'0000}, 4096});

const auto try_at = [&](std::size_t offset) {
  auto buffer = vtr::lease::borrow(std::span(board::cache).subspan(offset, 512));
  const char* problem = read_sector(device, memory, buffer);
  std::println("buffer at {}: {}", offset, problem ? problem : text(buffer.bytes()));
};
try_at(1024);
try_at(1032);
try_at(4096);

// The driver that nobody should write: the right address, and no map and unmap.
device.read(vtr::dma_addr{0xc000'0000 + 2048});
std::println("by hand at 2048: {}", text(std::span(board::cache).subspan(2048)));
```

<!-- output: examples/machine_dma.out -->
```text
buffer at 1024: sector 7
buffer at 1032: shares a cache line with other data
buffer at 4096: out of the disk's reach
by hand at 2048: --------
```

The last line is the fault from the first paragraph. The disk has written its sector, and
the processor reads what its cache had before. The second line is the same fault in a
rarer form: when a line of the cache holds the end of your buffer and somebody else's
counter, one of the two writes can be lost. `owns_dma_lines` finds that before the
transfer.

On a board whose devices see the cache (`coherent` is true), the driver's text stays as it
is, and the maintenance and the test for shared lines are not compiled into it.

Memory that a driver shares with the device all the time, a ring of descriptors, is mapped
once with `map_static`, and nothing is cleaned for it. A driver that keeps its ring in
cached memory therefore says what it needs: `static_assert(Memory::coherent)`.

## When it goes wrong

- `map` answers `dma_error::unaddressable` when any byte of the buffer is outside the
  window. The mapping covers the whole room of the buffer, not only the part that you mean
  to use, so a large buffer at the end of the window is refused for a small read. Copy
  through a buffer in reach, or give the driver's pool memory that is.
- Between `map` and `unmap` the buffer is the device's. What you write there can be
  overwritten, and what you read can be old.
- A type that is no `dma_domain` or `console` stops the compiler at the driver that wants
  one. Put a `static_assert` beside your type, as the first program does, and it stops
  there, with the operation that is missing.

## Testing your program

Both programs above are tests as they stand. Your driver is a template over the domain,
so on your PC it takes a model of the board and in the image the board itself. The model
of a cache is ten lines, and it shows a forgotten `unmap` each time, where a real cache
may have dropped the line by luck.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

It is ready for what it covers: the consoles of this repository's images are
`serial_line`s, on x86-64, Arm and RISC-V, and its DMA drivers take a `dma_domain`. The
rest of it is concepts, `mmio_mapper` and `interrupt_lines`, for you to satisfy on a new
board; the README lists who has done so.

- `for (const char c : text)` breaks 1: `serial_line` takes characters, so that each
  console writes the same `write` around it, the message of what was lost included.
  Wanted: `machine::console_on<uart>`.
- `memory.unmap(buffer, direction);` breaks 1: the driver has to come back with the same
  buffer and the same direction, on each way out. Wanted: a mapping that ends itself,
  `const auto mapped = memory.map(buffer);`.
- `if (!machine::owns_dma_lines<Memory>(buffer, 0, 512))` breaks 4: a driver that forgets
  the question compiles, and loses bytes now and then. Wanted: a `map` that refuses such a
  buffer.
- `static void copy_lines(std::span<const std::byte> s, const auto& from, auto& to) noexcept {`
  breaks 4: the model of a cache is the best thing in the test, and everyone writes it.
  Wanted: `machine::testing::cached_memory<8192>`.
- "implements what its compositions use from this list" breaks 2: what a new board needs
  is a table in the README. Wanted: a type to start from, that names each part that is
  still missing.
