# machine: what every device driver needs from its board

You bring up a board, or write a driver that is to run on more than one. Then you meet
three faults that are a pain to find with the hardware on the desk: a console that hangs
the whole system because nobody reads it, a buffer in which the device's data has not
arrived although the transfer succeeded, and one into which a device writes long after you
gave up on it. This library has the parts that prevent them, and the short list of things
that a board must offer for a driver to run on it. If you write an application, you will
not need it: the driver that you use brings it along.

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
#include <vtr/machine/console_on.hpp>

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

int main() {
  far_end wire;
  machine::console_on out(uart{&wire});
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
that works. `console_on` is the rest: `write(text)`, with `\n` sent as `\r\n`. It is for
one context at a time, so two cores need a lock around it.

A slow far end is not a dead one. The bound is for all the waiting in a text, and each
character that gets through earns a 64th of it back. So with 100 ms a port that takes a
character each 1.5 ms (6,400 baud) never runs out, however long the text. It also means
that a port which takes one now and then holds a text of 4,096 characters for up to 6.5 s.
A panic's text is worth one wait more, also on a port that has stalled: that is what
`last_words(text)` is for.

Link `vtr::machine`.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Give a device a buffer, and get it back

A device that reads and writes memory by itself (DMA) may count addresses its own way, may
reach only part of the memory, and on many Arm boards does not see what is in the
processor's cache. And it does not notice when you stop waiting for it. A driver keeps
its `transfers`, and those take care of the four. This is one for a disk:

<!-- example: examples/machine_dma.cpp#driver -->
```cpp
template <machine::dma_domain Memory, machine::device_order Order>
class disk_driver {
public:
  disk_driver(disk& device, Memory& memory) : disk_(device), transfers_(memory) {}
  ~disk_driver() { stop(); } // before the buffers go

  // Reads a sector into `buffer`, which stays the caller's if the disk cannot have it.
  std::expected<vtr::lease, const char*> read_sector(vtr::lease& buffer) {
    if (buffer.tailroom() < 512)
      return std::unexpected("no buffer, or too small");
    auto transfer = transfers_.device_writes(buffer);
    if (!transfer)
      return std::unexpected(describe(transfer.error()));
    transfer->give([&](vtr::dma_addr to) { disk_.read(to); });
    if (!disk_.done) // a real driver waits here, and only so long
      return std::unexpected("the disk does not answer");
    return transfer->received(512);
  }

  // The disk writes nothing after its reset: now the buffers that it had can go back.
  void stop() {
    disk_.reset();
    transfers_.device_stopped();
  }
  std::size_t held_back() const { return transfers_.held_back(); }

  // Writes the first sector of `buffer`. Null, or why not.
  const char* write_sector(vtr::lease buffer) {
    if (buffer.size() < 512)
      return "less than a sector";
    auto transfer = transfers_.device_reads(buffer);
    if (!transfer)
      return describe(transfer.error());
    transfer->give([&](vtr::dma_addr from) { disk_.write(from); });
    if (!disk_.done)
      return "the disk does not answer";
    transfer->finished(); // and the buffer goes back to its pool
    return nullptr;
  }

private:
  disk& disk_;
  machine::transfers<Memory, Order, 4> transfers_; // at most four at a time
};
```

**From `give` on the buffer is the device's, whatever you do.** You can return, an
exception can go through, a coroutine that waits there can be cancelled: the buffer does
not go back to its pool, where the next user would find the device writing into it. Two
sentences only bring it back, and you say them:

- **"It is done":** `received(count)` for a device that wrote, `finished()` for one that
  read.
- **"It has stopped":** `device_stopped()`, after a reset that ends all of the device's
  accesses to memory. The device's manual says which reset does. The processor's last
  write to a register may still be on its way, so read one of the device's registers
  first.

Nobody can check them for you. Say one too early, and the device writes into somebody
else's memory after all. That is why `stop()` stands beside `read_sector`: if you copy the
one, you need the other.

This is how it goes, with a disk that answers and one that does not:

<!-- example: examples/machine_dma.cpp#use -->
```cpp
// The disk reaches the first 4 KiB of the memory, and calls them 0xc0000000.
machine::linear_dma_domain<ram> memory({ram::start, disk_start, 4096});
vtr::buffer_pool pool(ram::bytes().first(2048), 512, 2);
disk_driver<decltype(memory), ram::order> driver(device, memory);

const auto read_into = [&](const char* what, vtr::lease buffer) {
  const auto sector = driver.read_sector(buffer);
  std::println("{}: {}", what, sector ? text(sector->bytes()) : sector.error());
};
read_into("a buffer", pool.try_acquire());
read_into("one at 3080", vtr::lease::borrow(ram::bytes().subspan(3080, 512)));
read_into("one at 4096", vtr::lease::borrow(ram::bytes().subspan(4096, 512)));

device.slow = true;
read_into("a slow disk", pool.try_acquire());
std::println("with the disk: {}; the pool has {} of 2", driver.held_back(), pool.available());

auto other = pool.try_acquire(); // somebody else's work goes on
std::memcpy(other.append(512).data(), "my notes", 8);
device.finish(); // too late, and into a buffer that nobody else has
std::println("the other buffer: {}", text(other.bytes()));

driver.stop();
std::println("after a reset: {}; the pool has {} of 2", driver.held_back(), pool.available());
if (driver.write_sector(std::move(other)) == nullptr)
  std::println("on the disk: {}", std::string_view(device.sector, 8));
```

<!-- output: examples/machine_dma.out -->
```text
a buffer: sector 7
one at 3080: the buffer shares a cache line with other data
one at 4096: the device cannot reach this memory
a slow disk: the disk does not answer
with the disk: 1; the pool has 1 of 2
the other buffer: my notes
after a reset: 0; the pool has 1 of 2
on the disk: my notes
```

`device_writes` and `device_reads` take the buffer out of your hands, or leave it there
and say why. `give` calls your function with the address for the device's register. The
device's data goes behind what the buffer already holds. If you know how much there is
room for, tell the device; if it claims more, `received` gives you an empty buffer and
not somebody else's bytes. You get one too if the device was stopped while you waited.

The number at the end of `transfers<Memory, Order, 4>` is how many buffers can be on their
way at a time. One that you gave up on keeps its place, so a device that never answers
runs into `exhausted` after four, instead of eating the pool. That is the moment to reset
it, if you have not before.

## Tell it about your board

`transfers` asks the board for two things. One is how its memory looks to the device, a
`dma_domain`. `linear_dma_domain` makes one of the board's `dma_memory`, four functions
that you see below, and of a window: the part of the memory that the device reaches and
what it calls it. On a board without coherent devices, `clean` and `invalidate` are cache
instructions, complete when the function returns. Let `invalidate` write changed lines
back before it drops them, as AArch64's `dc civac` does and this repository uses.

The other is the order of memory and registers, because a processor may let the register
that starts the device overtake the data. On a board take `vtr::barrier::dma_order`, from
the component [`barrier`](../../../hal/barrier/USAGE.md). There is no default, since a
forgotten one shows on no PC.

If you start a new board, let the compiler tell you what is missing:

<!-- example: examples/machine_board.cpp#board -->
```cpp
struct my_board {
  // Each address is mapped at itself, and the devices see the processor's cache.
  struct dma_memory {
    static constexpr bool coherent = true;
    static vtr::phys_addr phys_of(const void* p) noexcept {
      return vtr::phys_addr{reinterpret_cast<std::uintptr_t>(p)};
    }
    static void clean(std::span<const std::byte>) noexcept {}
    static void invalidate(std::span<const std::byte>) noexcept {}
  };
  using console = machine::console_on<standard_output>;
};
static_assert(machine::board_check<my_board, machine::has_dma, machine::has_console>);
```

Leave out the console, and it does not compile: "the board has no type `console`: where
its texts go". Name the parts that your drivers ask for: `has_dma`, `has_console`, and
`has_mmio`, which maps a device's registers. For a controller with message-signalled
interrupts there is one concept more, `interrupt_lines`; the README lists the boards that
have each.

### Map by hand

`transfers` is for one buffer at a time, handed over and got back. A ring of descriptors
that driver and device share all the time is mapped once, with `map_static(span)` of the
domain, and nothing is cleaned for it. A driver that relies on more says so with
`static_assert(Memory::coherent)`, as this repository's virtio and NVMe drivers do, and
then does not compile for a board that has less. There, a ring has to be in memory that is
mapped uncached, or be cleaned entry by entry; the library has no part for that.

For a ring's buffers, call the domain's `map(buffer, direction)` and `unmap` with the same
two:

| Direction | `map` | `unmap` |
|---|---|---|
| `to_device`: it reads | writes the cache back | nothing |
| `from_device`: it writes | drops the cache's lines | drops them again |
| `both` | the two of them | drops them |

Then what `transfers` did is yours to do: the two barriers, the question
`owns_dma_lines` before a device writes, which buffers are out, and what becomes of them
when you stop.

## When it goes wrong

- `shares_a_line`: the buffer begins or ends in the middle of a cache line, and somebody
  else's counter may be in the rest. One of the two writes could be lost, so a device that
  writes does not get it. Take buffers from a pool whose memory is aligned to 64 bytes, in
  sizes that are multiples of it. On a board whose devices see the cache nothing is asked.
- `unaddressable`: a byte of the buffer is outside the window. All of the buffer's room
  counts, not only the part that you mean to use. Copy through a buffer in reach, or give
  the driver's pool memory that is. An empty lease, from a pool that had none, says the
  same.
- `exhausted`: all places are taken, or the domain has no mapping left.
- `held_back()` that grows: your device does not answer, and you have not stopped it.
- The program panics when the pool ends: a buffer never came back. End the driver before
  the pool, and let its destructor stop the device first, as above.
- Memory that you only borrowed, with `lease::borrow`, has no owner to keep it from. It
  has to outlive the device's use, also after you have given up.

## Testing your program

Both programs above are tests as they stand. Your driver is a template over the domain
and the order, so on your PC it takes a model of the board and in the image the board
itself. `machine::testing::cached_memory<8192>` is such a model: memory that is there
twice, as the processor sees it through its cache and as the device sees it. If your
driver goes around `transfers` and forgets to unmap, it reads old bytes there each time,
where a real cache may have dropped the line by luck. A forgotten barrier it counts:
`out_of_order()` is 0 at the end of a test. What a processor really does with the order of
its loads and stores, no model on a PC shows.

If you want to know that each mapping is given back, take `testing::host_dma`, which
counts them.

## Where it stands

Grade: **shippable**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

It is ready for what it covers. The consoles of this repository's images are
`serial_line`s, on x86-64, Arm and RISC-V, and its DMA drivers take a `dma_domain`. Those
drivers have rings and their own record of what is out: none uses `transfers` yet, which
has run against models only.
