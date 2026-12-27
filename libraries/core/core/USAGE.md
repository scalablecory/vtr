# core: errors, bytes and lists for code without an allocator

A function that reads a file format gets bytes that somebody else wrote. It has to take
numbers out of them whose bytes lie in the file's order, and to say what is wrong when
they make no sense. `vtr::core` has both, and lists whose links lie in your own objects,
all as headers that need no operating system. The lists and the byte functions allocate
nothing; an error is thrown, and the runtime allocates for that.

This is for a parser, a driver or a library that is to run on a board as well as on a
server, or that keeps thousands of objects in order at no cost. A program that runs only
where the standard library does can do most of this with `std::memcpy` and
`std::byteswap`, `std::system_error` and `std::list`: that is no more to write where you
read one or two numbers, throw no codes of your own, and may allocate.

## A first program

The size of your pictures, without decoding them: a PNG file has it in bytes 16 to 23, the
highest byte of each number first.

<!-- example: examples/core_example.cpp -->
```cpp
// How large are these pictures? core_example cat.png dog.png
// Reads the width and the height from the start of each PNG file.
#include <array>
#include <cstdio>
#include <fstream>
#include <span>
#include <utility>
#include <vtr/core/endian.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/core/output.hpp>

std::pair<unsigned, unsigned> png_size(std::span<const std::byte> file) {
  if (file.size() < 24 || vtr::load_be32(file, 0) != 0x89504e47 || // 0x89 and "PNG"
      vtr::load_be32(file, 12) != 0x49484452)                      // "IHDR", where the size is
    vtr::raise<vtr::malformed_data>();
  return {vtr::load_be32(file, 16), vtr::load_be32(file, 20)};
}

int main(int argc, char** argv) {
  if (argc < 2)
    return std::puts("usage: core_example PICTURE.png..."), 1;
  int failed = 0;
  for (const char* name : std::span(argv, argc).subspan(1)) {
    std::ifstream file(name, std::ios::binary);
    std::array<char, 24> start;
    file.read(start.data(), start.size());
    if (file.gcount() == 0) {
      std::printf("%s: nothing to read\n", name);
      failed = 1;
      continue;
    }
    try {
      const auto [width, height] =
          png_size(std::as_bytes(std::span(start)).first(std::size_t(file.gcount())));
      std::printf("%s: %u x %u\n", name, width, height);
    } catch (const vtr::malformed_data& e) {
      std::printf("%s: %s\n", name, e.what());
      failed = 1;
    }
  }
  return vtr::end_of_output(failed);
}
```

<!-- output: examples/core_example.out -->
```text
$ ./core_example cat.png notes.txt half.png cta.png
cat.png: 4032 x 3024
notes.txt: malformed data
half.png: malformed data
cta.png: nothing to read
```

`half.png` is a picture of which only the first 20 bytes arrived, and there is no
`cta.png`.

`load_be32(file, 16)` reads four bytes from place 16, highest first, and place 16 need not
be aligned; `load_le32` reads them lowest first, and `store_be32(bytes, place, number)`
and `store_le32` write. There are 16-bit and 64-bit forms of each. All of them give
unsigned numbers: a format whose number can be negative needs a
`static_cast<std::int32_t>`. `raise` throws. Link `vtr::core`.

**The length check in the first line of `png_size` is yours to write.** A stranger's file
can be short, and that is an error to throw. When a place is not in the file, `load_be32`
does not throw: it stops the program, in release builds too, because the check was
forgotten. Without that, a short file would have shown somebody the memory behind it. The
older form, `load_be32(pointer)`, checks nothing, and is for a parser that has checked the
whole of what it reads.

**The last line is for `core_example *.png > sizes.txt` on a full disk.** `printf` puts
the lines into a buffer, and `return failed;` would report a success for a file that is
empty. `vtr::end_of_output(failed)` writes the buffer out and returns `failed` when all of
it arrived. When not, it says "the output cannot be written: No space left on device" and
returns 1, or a second number of yours: `end_of_output(same ? 0 : 1, 2)`, where 1 has a
meaning already. Any program that prints can end like this.

When the bytes are an array, take `vtr::from_be<std::uint32_t>(bytes)` or `from_le` of
`<vtr/core/bytes.hpp>`: there the compiler checks that they are as many as the number has,
and `vtr::to_be(n)` makes the array.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Say which thing was wrong

"Malformed data" is true of both files, but the half picture is worth fetching again. Give
your errors names of their own:

<!-- example: examples/png_size.hpp#codes -->
```cpp
namespace png {

enum class error : std::uint8_t { not_png = 1, cut_short };

// vtr::raise and is() find this by the type of the code.
constexpr auto errors_of(error) noexcept {
  return vtr::list_errors<error>(
      "png", {{error::not_png, "not a PNG file"}, {error::cut_short, "the file is cut short"}});
}

struct size {
  unsigned width, height;
};

inline size read_size(std::span<const std::byte> file) {
  if (file.size() >= 4 && vtr::load_be32(file, 0) != 0x89504e47)
    vtr::raise<vtr::malformed_data>(error::not_png);
  if (file.size() < 24)
    vtr::raise<vtr::malformed_data>(error::cut_short);
  return {vtr::load_be32(file, 16), vtr::load_be32(file, 20)};
}

} // namespace png
```

A code has 16 bits at most, so the `enum` needs its `: std::uint8_t`; a program that
throws one without does not compile, and says so. Nor does a code that you add to `error`
and forget in the list: the compiler's message names it. (It looks at the values up to
255.)

The caller catches the kind of failure, as before, and asks which one it is where that
matters:

<!-- example: examples/core_codes.cpp#show -->
```cpp
void show(const char* name, std::string_view file) {
  try {
    const auto [width, height] = png::read_size(std::as_bytes(std::span(file)));
    std::printf("%s: %u x %u\n", name, width, height);
  } catch (const vtr::malformed_data& e) {
    if (e.is(png::error::cut_short))
      std::printf("%s: %s, fetching it again\n", name, e.what());
    else
      std::printf("%s: %s, showing an icon\n", name, e.what());
  }
}
```

<!-- output: examples/core_codes.out -->
```text
cat.png: 4032 x 3024
notes.txt: not a PNG file, showing an icon
half.png: the file is cut short, fetching it again
```

There are eight kinds, and you choose the one that tells the caller what to do. Each
failure also has one of vtr's general codes, so a caller who has never heard of `png` can
still ask `e.is(vtr::errc::malformed)`. Six kinds have a usual one, which they get by
themselves:

| Throw | When | With `vtr::errc::` |
|---|---|---|
| `malformed_data` | stored data makes no sense | `malformed` |
| `protocol_failure` | the other side broke the protocol | `protocol_violation` |
| `authentication_failure` | a signature, certificate or name did not verify | `authentication` |
| `invalid_argument` | the caller passed something that is not accepted | `invalid_argument` |
| `out_of_space` | a volume or a table is full | `no_space` |
| `io_failure` | a device or the kernel failed | `io_failure` |
| `connection_failure` | the connection was refused or lost | you say: `connection_refused`, `connection_reset`, `timed_out` |
| `state_conflict` | the object cannot do that now | you say: `closed`, `exists`, `not_found`, `read_only` |

You say it with `vtr::raise<vtr::state_conflict>(vtr::errc::closed)`, or, for codes of
your own, with a function beside `errors_of`:
`constexpr vtr::errc to_errc(error e) noexcept`, which gives the general code of each.
Without either, those two kinds do not compile. Nothing checks that kind and code agree.

All of them derive from `vtr::failure`, and that from `std::exception`. One is 24 bytes
on 64-bit Linux and holds only fixed texts, so it cannot name the file: whoever catches it
says which file it was. `std::system_error` can carry such a text, and the standard
library throws it. If your program throws it already, and runs only on an operating
system, stay with `std::system_error`.

## Keep objects in order without allocating

A chat server sends away whoever has said nothing for a minute. If the sessions are always
in the order in which they were last heard, the ones to send away are at the front. The
links of that list lie in the sessions, from `<vtr/core/intrusive.hpp>`:

<!-- example: examples/core_sessions.cpp#session -->
```cpp
struct session : vtr::auto_unlink_hook {
  const char* name;
  int heard = 0; // when, in seconds

  explicit session(const char* n) : name(n) {}
};
```

<!-- example: examples/core_sessions.cpp#lobby -->
```cpp
class lobby {
public:
  void heard(session& s, int now) {
    if (s.linked())
      quietest_first_.erase(s);
    s.heard = now;
    quietest_first_.push_back(s);
  }
  void send_away_the_quiet(int now) {
    while (!quietest_first_.empty() && now - quietest_first_.front().heard >= 60)
      std::printf("%3d s: %s was quiet for a minute\n", now, quietest_first_.pop_front()->name);
  }
  void show(int now) const {
    std::printf("%3d s:", now);
    for (const session& s : quietest_first_)
      std::printf(" %s", s.name);
    std::printf("\n");
  }

private:
  vtr::intrusive_list<session> quietest_first_;
};
```

<!-- example: examples/core_sessions.cpp#evening -->
```cpp
lobby room;
session ada("Ada"), grace("Grace"), linus("Linus");
room.heard(ada, 0);
room.heard(grace, 10);
room.heard(linus, 20);
room.heard(ada, 45);
room.show(45);
{
  session guest("a guest");
  room.heard(guest, 50);
} // the guest hangs up, and is in no list any more
room.show(50);
room.send_away_the_quiet(75);
room.show(75);
```

<!-- output: examples/core_sessions.out -->
```text
 45 s: Grace Linus Ada
 50 s: Grace Linus Ada
 75 s: Grace was quiet for a minute
 75 s: Linus Ada
```

A session moves to the back of the list with a few pointer writes, wherever it was. Being
in a list costs it 16 bytes on a 64-bit machine and no allocation, so it cannot fail.
`auto_unlink_hook` takes the guest out of the list when it is destroyed. Objects that
never end while they are in a list can have `list_hook`, which has no destructor.
`pop_front` on an empty list gives `nullptr`.

A `for` loop may erase the element it is at, or destroy it, and goes on from the next one.
It must not take out any other: a next one that was erased stops the program, and one that
was destroyed is read all the same. To take out several, use `while (pop_front())`. And a
loop that puts each element back in, as `heard` does, never ends.

A copy of a session is in no list. Assigning to one changes its name and `heard`, and not
its place, so the list may be out of order afterwards.

The list owns nothing. The sessions live where you put them, must stay at one address, and
must be gone from the list before the list is, which is why `room` is declared first. A
`std::list`, a `std::deque` that grows at its ends or a `std::unique_ptr` keeps them in
place. A `std::vector` that grows does not: the sessions that it moved leave the list
without a word, and the new ones are in none. `size()` counts, so it takes longer the more
there are. There are no locks: a list and its elements belong to one thread at a time.
Where the list may as well own its elements, `std::list` or `std::deque` leaves you less
to get right.

For an order of your own, such as the largest first, `insert(at, s)` puts `s` before `at`,
which is in the list, and `back()` is the last one.

An object can be in two lists at once, with a hook type of its own for each. A clinic
calls its patients in the order they came, but the urgent ones first:

<!-- example: examples/core_two_lists.cpp#hooks -->
```cpp
struct waiting : vtr::list_hook {};
struct urgent : vtr::list_hook {};

struct patient : waiting, urgent {
  const char* name;
  explicit patient(const char* n) : name(n) {}
};
```

<!-- example: examples/core_two_lists.cpp#use -->
```cpp
patient ada("Ada"), grace("Grace"), linus("Linus");
vtr::intrusive_list<patient, waiting> everyone;
vtr::intrusive_list<patient, urgent> first;
everyone.push_back(ada);
everyone.push_back(grace);
everyone.push_back(linus);
first.push_back(linus);

while (!everyone.empty()) {
  patient& next = first.empty() ? everyone.front() : first.front();
  std::printf("%s, please%s\n", next.name, next.urgent::linked() ? " (urgent)" : "");
  everyone.erase(next);
  if (next.urgent::linked())
    first.erase(next);
}
```

<!-- output: examples/core_two_lists.out -->
```text
Linus, please (urgent)
Ada, please
Grace, please
```

For a plain first-in, first-out queue, `intrusive_queue` with `queue_hook` takes 8 bytes
in each object. It has `push`, `pop` and `empty`, and no loop and no hook that leaves by
itself: an object that ends early is taken out with `queue.remove(object)`, which walks
the queue. If objects come and go as they like, take a list.

## Hand a device the right address

A network card fetches packets from memory by itself. The number it uses for a place in
memory need not be the processor's, and mixing up the two is a bug that shows as corrupted
memory somewhere else. In `<vtr/core/address.hpp>` each kind of address is a type:

<!-- example: examples/core_dma.cpp#send -->
```cpp
struct network_card {
  vtr::address_window<vtr::phys_addr, vtr::dma_addr> memory; // what it can reach

  bool send(vtr::phys_addr packet, unsigned bytes) {
    const auto seen = memory.translate(packet, bytes);
    if (!seen)
      return false; // the caller copies the packet to where the card can read it
    start(*seen, bytes);
    return true;
  }

  // Stands in for the card's registers.
  void start(vtr::dma_addr packet, unsigned bytes) {
    std::printf("the card reads %u bytes at 0x%" PRIx64 "\n", bytes, packet.value);
  }
};
```

<!-- example: examples/core_dma.cpp#use -->
```cpp
network_card card{
    {.from = vtr::phys_addr{0}, .to = vtr::dma_addr{0xc000'0000}, .size = 1u << 30}};
for (const auto packet : {vtr::phys_addr{0x0123'4000}, vtr::phys_addr{0x3fff'ff00}})
  if (!card.send(packet, 1'500))
    std::printf("the packet at 0x%" PRIx64 " has to be copied first\n", packet.value);
```

<!-- output: examples/core_dma.out -->
```text
the card reads 1500 bytes at 0xc1234000
the packet at 0x3fffff00 has to be copied first
```

`start(packet, bytes)` with the untranslated address does not compile. The second packet
begins inside what the card can reach and ends outside it, so `translate` gives nothing.
On a machine where the numbers are the same, as on a PC without an IOMMU, a card that
reaches all memory takes `address_window<vtr::phys_addr, vtr::dma_addr>::identity()`, and
one with 32-bit addresses a window from 0 to 0 whose size is `1ull << 32`. `bus_addr` is
the third type, for the addresses that PCI devices are given.

## When it goes wrong

Two kinds of thing go wrong. **The world does something you must expect**, and you throw
one of the eight kinds. **The program itself is wrong**, and no caller can do anything
about it. Then stop, before it does damage:

- `VTR_ASSERT(balance >= 0)` prints `vtr panic: assertion failed: balance >= 0` with the
  file and the line, and ends the program with `abort()`. It is checked in release builds
  too. `VTR_DEBUG_ASSERT` is only checked when `VTR_DEBUG_CHECKS` is defined.
- `vtr::panic("no such track")` does the same without a condition. Without an operating
  system there is nowhere to print, so both call a function `vtr_panic_handler` that you
  or your board's support write.

The lists check themselves this way. `assertion failed: !h->linked()` means that an object
was put into a list while it was in one (`!h->queued()`: into a queue), `h->linked()` that
one was erased that is in no list, `at_->linked()` that a loop took out the next element,
and `!empty()` that there is no `front()`. `empty()` alone means that a list or a queue
was destroyed with objects in it. `at <= bytes.size() && ...` is a `load_be32` whose place
is not in the bytes. The line they print is one of vtr's headers; a debugger's stack shows
yours. An object with a plain `list_hook` or `queue_hook` that is destroyed inside a list
that lives on is not noticed.

## Testing your program

What throws is tested by catching. A reader of files gets the good file, and then the same
file cut off after each of its bytes, which finds the length you forgot to check:

<!-- example: examples/core_png_test.cpp#test -->
```cpp
const auto cat =
    std::as_bytes(std::span("\x89PNG\r\n\x1a\n\0\0\0\rIHDR\0\0\x0f\xc0\0\0\x0b\xd0"sv));

const auto [width, height] = png::read_size(cat);
std::printf("whole: %u x %u\n", width, height);

int cut_short = 0;
for (std::size_t length = 0; length < cat.size(); ++length) {
  const std::vector<std::byte> cut(cat.begin(), cat.begin() + static_cast<long>(length));
  try {
    png::read_size(cut);
  } catch (const vtr::malformed_data& e) {
    cut_short += e.is(png::error::cut_short);
  }
}
std::printf("cut short: %d of %zu\n", cut_short, cat.size());
```

<!-- output: examples/core_png_test.out -->
```text
whole: 4032 x 3024
cut short: 24 of 24
```

The sample ends with the last byte that `read_size` needs, so every cut one must fail. A
forgotten check stops this test with a panic, at the first length that is too short.
For code that reads through pointers, run it under AddressSanitizer, which stops at the
first byte read past the end. Each cut file is a vector of its own for that reason: behind
the end of a view lies the rest of the picture, and nobody would notice.

## Where it stands

Grade: **shippable**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The parts of vtr that throw throw these kinds, on Linux, on Windows and on boards without
an operating system. What it asks of you is care with lengths and with objects that end
while they are in a list.
