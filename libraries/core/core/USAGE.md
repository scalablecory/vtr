# core: errors, bytes and lists for code without an allocator

A function that reads a file format gets bytes that somebody else wrote. It has to take
numbers out of them whose bytes lie in the file's order, and to say what is wrong when
they make no sense. `vtr::core` has both, and lists whose links lie in your own objects,
all as headers that need no operating system. The lists and the byte functions allocate
nothing; an error is thrown, and the runtime allocates for that. A program that runs
only where the standard library does can do most of this with `std::system_error` and
`std::list`; each section says when that is the better choice.

## A first program

A picture's size, without decoding the picture: a PNG file has it in bytes 16 to 23, the
highest byte of each number first.

<!-- example: examples/core_example.cpp -->
```cpp
// How large is this picture? Reads the width and the height from the start of a PNG file.
#include <cstdio>
#include <span>
#include <string_view>
#include <vtr/core/endian.hpp>
#include <vtr/core/failure.hpp>

struct picture_size {
  unsigned width, height;
};

picture_size png_size(std::span<const std::byte> file) {
  if (file.size() < 24 || vtr::load_be32(file.data()) != 0x89504e47) // 0x89 and "PNG"
    vtr::raise<vtr::malformed_data>(vtr::errc::malformed);
  return {vtr::load_be32(file.data() + 16), vtr::load_be32(file.data() + 20)};
}

void show(const char* name, std::string_view file) {
  try {
    const auto [width, height] = png_size(std::as_bytes(std::span(file)));
    std::printf("%s: %u x %u\n", name, width, height);
  } catch (const vtr::malformed_data& e) {
    std::printf("%s: %s\n", name, e.what());
  }
}

int main() {
  using namespace std::string_view_literals;
  show("cat.png", "\x89PNG\r\n\x1a\n\0\0\0\rIHDR\0\0\x0f\xc0\0\0\x0b\xd0\x08\2\0\0\0"sv);
  show("notes.txt", "Milk, eggs, and a birthday present for Ada."sv);
  show("half.png", "\x89PNG\r\n\x1a\n\0\0\0\rIHDR\0\0"sv);
}
```

<!-- output: examples/core_example.out -->
```text
cat.png: 4032 x 3024
notes.txt: malformed data
half.png: malformed data
```

`load_be32` reads four bytes, highest first, from any address, aligned or not; `load_le32`
reads them lowest first, and `store_be32(place, value)` and `store_le32` write. There are
16-bit forms of each, and 64-bit ones for the lowest-first order. None of them can check a
length, so check it first, as here. When the bytes are an array, take
`vtr::from_be<std::uint32_t>(bytes)` of `<vtr/core/bytes.hpp>`: there the compiler checks
that they are as many as the number has, for every size up to 64 bits, and `vtr::to_be(n)`
makes the array. `raise` throws. Link `vtr::core`.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Say which thing was wrong

"Malformed data" is true of both files, but the half picture is worth fetching again. Give
your errors names of their own:

<!-- example: examples/png_size.hpp#codes -->
```cpp
namespace png {

enum class error : std::uint8_t { not_png = 1, cut_short };

inline constexpr vtr::error_domain domain{
    "png", [](std::uint16_t code) noexcept {
      return code == static_cast<std::uint16_t>(error::not_png) ? "not a PNG file"
                                                                : "the file is cut short";
    }};

// vtr::raise and is() find these two by the type of the code.
constexpr const vtr::error_domain& domain_of(error) noexcept { return domain; }
constexpr vtr::errc to_errc(error) noexcept { return vtr::errc::malformed; }

struct size {
  unsigned width, height;
};

inline size read_size(std::span<const std::byte> file) {
  if (file.size() >= 4 && vtr::load_be32(file.data()) != 0x89504e47)
    vtr::raise<vtr::malformed_data>(error::not_png);
  if (file.size() < 24)
    vtr::raise<vtr::malformed_data>(error::cut_short);
  return {vtr::load_be32(file.data() + 16), vtr::load_be32(file.data() + 20)};
}

} // namespace png
```

In a header, `domain` must be `inline`, as here. Without it each source file has a domain
of its own, and `is()` says no to a code thrown in another file.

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

`to_errc` says which general code each of yours stands for, so a caller who has never
heard of `png` can still ask `e.is(vtr::errc::malformed)`. There are eight kinds, and you
choose the one that tells the caller what to do. The codes that usually go with each are
beside it; nothing checks that the two agree:

| Throw | When | With `vtr::errc::` |
|---|---|---|
| `malformed_data` | stored data makes no sense | `malformed` |
| `protocol_failure` | the other side broke the protocol | `protocol_violation` |
| `connection_failure` | the connection was refused or lost | `connection_refused`, `connection_reset`, `timed_out` |
| `authentication_failure` | a signature, certificate or name did not verify | `authentication` |
| `state_conflict` | the object cannot do that now | `closed`, `exists`, `not_found`, `read_only` |
| `invalid_argument` | the caller passed something that is not accepted | `invalid_argument`, `unsupported` |
| `out_of_space` | a volume or a table is full | `no_space` |
| `io_failure` | a device or the kernel failed | `io_failure` |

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
struct session : vtr::list_hook {
  const char* name;
  int heard = 0; // when, in seconds

  explicit session(const char* n) : name(n) {}
  session(const session&) = delete; // a copy would have the links of the original
  session& operator=(const session&) = delete;
  ~session() {
    if (linked())
      vtr::intrusive_list<session>::erase(*this);
  }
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
  void show(int now) {
    std::printf("%3d s:", now);
    quietest_first_.for_each([](session& s) { std::printf(" %s", s.name); });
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
in a list costs it 16 bytes on a 64-bit machine and no allocation, so it cannot fail. And
it can leave by itself: `erase` is static, so the guest's destructor takes it out without
knowing the lobby. `pop_front` on an empty list gives `nullptr`.

The list owns nothing. The sessions live where you put them, must stay at one address, and
must be gone from the list before the list is, which is why `room` is declared first.
`size()` counts, so it takes longer the more there are. There are no locks: a list and its
elements belong to one thread at a time. Where the list may as well own its elements,
`std::list` or `std::deque` leaves you less to get right.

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
in each object.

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
On a machine where the numbers are the same, as on a PC without an IOMMU, use
`address_window<vtr::phys_addr, vtr::dma_addr>::identity()`. `bus_addr` is the third type,
for the addresses that PCI devices are given.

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
was put into a list while it was in one, and `assertion failed: empty()` that a list was
destroyed with objects in it. The line they print is one of `intrusive.hpp`; a debugger's
stack shows yours. An object destroyed inside a list that lives on is not noticed: that is
what the destructor of `session` is for. Nor is an `intrusive_queue` that is destroyed
with objects in it: they go on saying that they are `queued()`.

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

Run such a test under AddressSanitizer, which stops at the first byte read past the end.
Each cut file is a vector of its own, and not a view of the whole one, for that reason:
behind the end of a view lies the rest of the picture, and nobody would notice.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The rest of vtr reports its errors through it, on Linux and on boards without an operating
system. What it asks of you is some writing out by hand, and care
with lengths and with what is still in a list.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `vtr::raise<vtr::malformed_data>(vtr::errc::malformed);` breaks 1: it says the same
  thing twice. Wanted: `vtr::raise<vtr::malformed_data>();`.
- `constexpr const vtr::error_domain& domain_of(error) noexcept { return domain; }` breaks
  1: two codes take a table, a cast and two functions with fixed names. Wanted: the names
  and texts of the codes, once.
- `return {vtr::load_be32(file.data() + 16), vtr::load_be32(file.data() + 20)};` breaks 5:
  the length was known and is thrown away, so a forgotten check reads past the end.
  Wanted: `vtr::load_be32(file, 16)`, which stops the program there.
- `session(const session&) = delete; // a copy would have the links of the original`
  breaks 5: a copied object believes that it is in the list, and an assigned one gets the
  other's links, so it takes two lines to refuse both. Wanted: no line, and hooks that are
  not copied.
- `vtr::intrusive_list<session>::erase(*this);` breaks 1: every object that may be
  destroyed while in a list needs this destructor. Wanted: a hook that leaves its list by
  itself.
- `quietest_first_.for_each([](session& s) { std::printf(" %s", s.name); });` breaks 1:
  there is no way to stop half way, and no `for`. Wanted:
  `for (const session& s : quietest_first_)`.
- "no 64-bit big-endian form" breaks 4: `from_be` has it for an array, but a number at a
  pointer is still put together from two halves. Wanted: `load_be64` and `store_be64`.
