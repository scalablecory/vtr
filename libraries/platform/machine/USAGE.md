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
#include <array>
#include <charconv>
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
  std::string queued; // in the port, at most 16 bytes
  bool reading = true;
  std::string read;

  void pass_1us() {
    if (++now_us % 87 == 0 && reading && !queued.empty()) {
      read += queued.front();
      queued.erase(0, 1);
    }
  }
};

// The port: what your board's UART has to answer.
struct uart {
  far_end* wire;
  bool room() noexcept { return wire->queued.size() < 16; }
  void send(std::uint8_t byte) noexcept { wire->queued += static_cast<char>(byte); }
  std::uint64_t ticks() noexcept { return wire->now_us; }
  std::uint64_t stall_ticks() noexcept { return 100'000; } // 100 ms
  void pause() noexcept { wire->pass_1us(); }
};

class console {
public:
  explicit console(far_end& wire) : line_(uart{&wire}) {}
  void write(std::string_view text) {
    // Before each text: starts its wait, and says what was lost if the port takes text again.
    if (const std::uint64_t lost = line_.begin()) {
      std::array<char, 20> digits; // no heap: a console is written to where there is none
      const auto end = std::to_chars(digits.data(), digits.data() + digits.size(), lost).ptr;
      put("[");
      put(std::string_view(digits.data(), end));
      put(" characters lost]\n");
      line_.not_told(lost); // for next time, if the port has stalled on that very message
    }
    put(text);
  }
  // For a panic: waits for a stalled port once more.
  void last_words(std::string_view text) {
    line_.try_again();
    write(text);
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
  for (int us = 0; us < 5000; ++us)
    wire.pass_1us();
  timed("a line that is read", "vtr: 4 clients\n");

  while (!wire.queued.empty())
    wire.pass_1us();
  std::print("\nwhat the far end read:\n{}", wire.read);
}
```

<!-- output: examples/machine_console.out -->
```text
a line: 1.0 ms
the first line that nobody reads: 100.0 ms
the next: 0.0 ms
and the next: 0.0 ms
a line that is read: 1.8 ms

what the far end read:
vtr: network up, 192.0.2.7
[44 characters lost]
vtr: 4 clients
```

A loop that waits for room in the port would still be waiting. Here the first text that
nobody reads costs 100 ms, the ones after it one look at the port each, and when the far
end is back it hears how much it missed.

`uart` is what your board has to answer: is there room, send a byte, what time is it, how
long may a text wait, and what to do between two looks. Use a clock that goes on with
interrupts off: a console is written to there too, and with a clock that stands still the
wait has no end. And use a fine one, that counts microseconds: with a tick each
millisecond, the sums below come out as zero or so, and a long text is cut off on a port
that works. `console` is yours as well, and the same for each port: `begin()` before
each text, `put` for each character, which also turns `\n` into `\r\n`. It is for one
context at a time, so two cores need a lock around it.

A slow far end is not a dead one. The bound is for all the waiting in a text, and each
character that gets through earns a 64th of it back. So with 100 ms a port that takes a
character each 1.5 ms (6,400 baud) never runs out, however long the text. It also means
that a port which takes one now and then holds a text of 4,096 characters for up to 6.5 s.
A panic's text is worth one wait more, also on a port that has stalled: that is what
`last_words` is for.

Link `vtr::machine`.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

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
  if (buffer.size() != 0 || buffer.tailroom() < 512)
    return "not empty, or too small";
  if (!machine::owns_dma_lines<Memory>(buffer, 0, buffer.tailroom())) // all that map covers
    return "shares a cache line with other data";
  const auto direction = machine::dma_direction::from_device;
  const auto address = memory.map(buffer, direction);
  if (!address)
    return "out of the disk's reach";
  device.read(*address);
  memory.unmap(buffer, direction);
  buffer.commit(512);
  return nullptr;
}

// Writes the first sector of the buffer. The device changes nothing there, so it may share lines.
template <machine::dma_domain Memory>
bool write_sector(disk& device, Memory& memory, const vtr::lease& buffer) {
  if (buffer.size() < 512)
    return false;
  const auto address = memory.map(buffer, machine::dma_direction::to_device);
  if (!address)
    return false;
  device.write(*address);
  memory.unmap(buffer, machine::dma_direction::to_device);
  return true;
}
```

All of it comes from `vtr/machine/machine.hpp`, and the test for shared lines from
`vtr/machine/dma_lines.hpp`. A `vtr::lease` is a buffer with its owner's name on it, from
the library `buffer`: `bytes()` are the filled ones, `append(n)` gives you room to fill,
and `commit(n)` counts as filled what a device has written after them. The address from
`map` is that of the first filled byte, or of the first free one in an empty buffer. Its
`value` is the number for the device's register.

The direction says what a board without coherent devices has to do:

| Direction | `map` | `unmap` |
|---|---|---|
| `to_device`: it reads | writes the cache back | nothing |
| `from_device`: it writes | drops the cache's lines | drops them again |
| `both` | the two of them | drops them |

A mapping covers the bytes in the buffer and all the room after them, whatever the device
uses of it, and so must the question to `owns_dma_lines`. When a device is to add to a
buffer that holds something, give it the address plus `buffer.size()`, and let
`dma_read_direction(buffer)` pick the direction: what is there already must not be
dropped. Call `unmap` in each case; on a system that counts its mappings, it gives one
back.

What `map` and `unmap` do not do is keep the order. On any board, a coherent one too, a
driver needs `dma_wmb` of the component `barrier` between its last write to memory and the
register that starts the device, and `dma_rmb` between the read that says that the device
is done and the first read of its data. The simulated disk works at once, so it needs
neither.

The board says how its memory looks. `linear_dma_domain` makes a domain of that and of a
window, the part that the device reaches and what it calls it. On a real board, `phys_of`
knows the page tables, and `clean` and `invalidate` are cache instructions, complete when
the function returns. Let `invalidate` write changed lines back before it drops them, as
AArch64's `dc civac` does and this repository uses: then a driver that forgets to ask for
shared lines loses less. Here they copy between two arrays, so that a forgotten one shows
on your PC:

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

auto buffer = vtr::lease::borrow(std::span(board::cache).subspan(1024, 512));
std::ranges::fill(buffer.append(512), std::byte{'x'});
if (write_sector(device, memory, buffer))
  std::println("on the disk: {}", std::string_view(device.sector));
```

<!-- output: examples/machine_dma.out -->
```text
buffer at 1024: sector 7
buffer at 1032: shares a cache line with other data
buffer at 4096: out of the disk's reach
by hand at 2048: --------
on the disk: xxxxxxxx
```

The line at 2048 is the fault from the first paragraph. The disk has written its sector,
and the processor reads what its cache had before. The second line is the same fault in a
rarer form: when a line of the cache holds the end of your buffer and somebody else's
counter, one of the two writes can be lost. `owns_dma_lines` finds that before the
transfer, for lines of 64 bytes, as `machine::dma_line_bytes` says. A processor with
longer ones needs another answer.

On a board whose devices see the cache (`coherent` is true), the driver's text stays as it
is, and the maintenance and the test for shared lines are not compiled into it.

Memory that a driver shares with the device all the time, a ring of descriptors, is mapped
once with `map_static(span)`, and nothing is cleaned for it. A driver that relies on more
says so with `static_assert(Memory::coherent)`, as this repository's virtio and NVMe
drivers do, and then does not compile for a board like the one above. There, a ring has to
be in memory that is mapped uncached, or be cleaned entry by entry; the library has no
part for that.

## When it goes wrong

- `map` answers `dma_error::unaddressable` when any byte of the buffer is outside the
  window. (A domain that has a limited number of mappings can also say `exhausted`.) The
  mapping covers the whole room of the buffer, not only the part that you mean to use, so
  a large buffer at the end of the window is refused for a small read. Copy through a
  buffer in reach, or give the driver's pool memory that is.
- Between `map` and `unmap` the buffer is the device's. What you write there can be
  overwritten, and what you read can be old.
- A type that is no `dma_domain` stops the compiler at the driver that wants one. Put a
  `static_assert` beside your type, as the first program does for its console, and it
  stops there, with the operation that is missing.

## Testing your program

Both programs above are tests as they stand. Your driver is a template over the domain,
so on your PC it takes a model of the board and in the image the board itself. The model
of a cache is ten lines, and it shows a forgotten `map` on the way out and a forgotten
`unmap` on the way in each time, where a real cache may have dropped the line by luck.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

It is ready for what it covers: the consoles of this repository's images are
`serial_line`s, on x86-64, Arm and RISC-V, and its DMA drivers take a `dma_domain`. The
rest of it is concepts, `mmio_mapper` and `interrupt_lines`, for you to satisfy on a new
board; the README lists who has done so.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `for (const char c : text)` breaks 1: `serial_line` takes characters, so that each
  console writes the same `write` around it, the message of what was lost included.
  Wanted: `machine::console_on<uart>`.
- `memory.unmap(buffer, direction);` breaks 1: the driver has to come back with the same
  buffer and the same direction, on each way out. Wanted: a mapping that ends itself,
  `const auto mapped = memory.map(buffer);`.
- `if (!machine::owns_dma_lines<Memory>(buffer, 0, buffer.tailroom())) // all that map covers`
  breaks 4: a driver that forgets the question, or asks for too few bytes, compiles, and
  loses data now and then. Wanted: a `map` that refuses such a buffer.
- `device.read(*address);` breaks 4: around this line a real driver needs two barriers
  from another component, and nothing here reminds it. Wanted: a hand-over that has them,
  `memory.give(buffer, doorbell)`.
- `static void copy_lines(std::span<const std::byte> s, const auto& from, auto& to) noexcept {`
  breaks 4: the model of a cache is the best thing in the test, and everyone writes it.
  Wanted: `machine::testing::cached_memory<8192>`.
- "implements what its compositions use from this list" breaks 2: what a new board needs
  is a table in the README. Wanted: a type to start from, that names each part that is
  still missing.
