# arena: take many small pieces of memory, give them back at once

A request comes in. You read names out of it, make a list, build an answer, and a moment
later none of that is needed any more. An arena is memory for exactly this: it borrows a
buffer from your pool or your heap, hands out one piece of it after the other, very fast,
and gives everything back in one go. There is nothing to free piece by piece, so there is
nothing to forget.

## A first program

<!-- example: examples/arena_example.cpp -->
```cpp
// A cafe's server: what it works out for one order goes into an arena, and the arena takes
// its pages from the pool that the server's packets come from.
#include <algorithm>
#include <cstdio>
#include <string_view>
#include <vtr/arena/arena_from.hpp>
#include <vtr/arena/arena_vector.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>

using namespace vtr;

// Answers an order such as "tea,cake,juice". false: there is no memory for it.
bool answer(buffer_pool& buffers, std::string_view order) {
  auto notes = alloc::arena_from(buffers, alloc::then_heap);
  alloc::arena_vector<std::string_view> dishes(notes);
  for (;;) {
    const std::size_t end = order.find(',');
    if (!dishes.push_back(order.substr(0, end)))
      return false;
    if (end == order.npos)
      break;
    order.remove_prefix(end + 1);
  }
  std::ranges::sort(dishes);

  std::printf("%d:", static_cast<int>(dishes.size()));
  for (const std::string_view dish : dishes)
    std::printf(" %.*s", static_cast<int>(dish.size()), dish.data());
  std::printf(" (buffers in use: %d)\n", static_cast<int>(buffers.in_use()));
  return true;
} // the list goes, and its buffer is back in the pool

int main() {
  paged_buffer_pool<> buffers(2048); // the server's: a buffer holds a packet, or notes
  for (const char* order : {"tea,cake,juice", "coffee,apple pie"})
    if (!answer(buffers, order))
      return 1;
  std::printf("buffers in use: %d\n", static_cast<int>(buffers.in_use()));
}
```

<!-- output: examples/arena_example.out -->
```text
3: cake juice tea (buffers in use: 1)
2: apple pie coffee (buffers in use: 1)
buffers in use: 0
```

The line that makes the arena says where its memory comes from: from `buffers`, a pool of
[`vtr::pools`](../pools/USAGE.md), and then from the heap. The arena takes nothing before
the first piece, and gives all of it back when it goes.

Link `vtr::arena`. The headers are `<vtr/arena/arena_from.hpp>` and
`<vtr/arena/arena_vector.hpp>`, and the namespace is `vtr::alloc`.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## When a piece is larger than a buffer

Then it comes from the heap, and the arena remembers that. Each block goes back to where it
came from, without a word from you:

| | with `alloc::then_heap` | with `alloc::only` |
|---|---|---|
| the piece fits into a buffer (its size less 48 bytes) | from the pool | from the pool |
| the piece is larger | from the heap, in a block of its own size | refused |
| the pool is empty | from the heap, in a block as large as a buffer, which then serves the next small pieces too | refused |
| who gives it back, and when | the arena: when it ends, at `release()`, and at a `rewind` to before the piece | the same |

An empty pool matters only when the arena needs another buffer: what still fits into the
one it has comes from there.

To see it, give the arena a heap that talks. Any type with these two functions will do in
the place of `then_heap`:

<!-- example: examples/arena_large.cpp#large -->
```cpp
// The default heap, but it tells what it does.
struct loud_heap {
  static void* allocate(std::size_t bytes, std::size_t align) noexcept {
    std::printf("the heap gives %zu bytes\n", bytes);
    return alloc::default_pool::allocate(bytes, align);
  }
  static void deallocate(void* block, std::size_t bytes, std::size_t align) noexcept {
    std::printf("the heap has %zu bytes back\n", bytes);
    alloc::default_pool::deallocate(block, bytes, align);
  }
};

int main() {
  paged_buffer_pool<> buffers(2048);
  {
    auto notes = alloc::arena_from(buffers, loud_heap{});
    for (const std::size_t bytes : {1000, 100'000, 500}) {
      if (notes.allocate(bytes) == nullptr)
        return 1; // the computer has no more memory
      std::printf("%zu bytes taken, buffers in use: %u\n", bytes, buffers.in_use());
    }
  } // everything goes back, each block to where it came from
  std::printf("buffers in use: %u\n", buffers.in_use());
}
```

<!-- output: examples/arena_large.out -->
```text
1000 bytes taken, buffers in use: 1
the heap gives 100048 bytes
100000 bytes taken, buffers in use: 1
500 bytes taken, buffers in use: 1
the heap has 100048 bytes back
buffers in use: 0
```

## What an arena can draw from

| | | |
|---|---|---|
| a buffer pool | `arena_from(buffers, alloc::then_heap)` | Best where a program has one anyway, as a server has for its packets. Each buffer is a page, and 48 bytes of it are the arena's own, so buffers of 2 to 4 KiB suit. From buffers of 64 bytes nearly everything would come from the heap, and with smaller ones the program ends |
| [`vtr::gheap`](../gheap/USAGE.md), or any heap of yours | `arena_from(heap)` | For everything else: pages of 4096 bytes, and a larger piece in a block of its own size |
| the default heap | `arena_from(alloc::default_heap)` | The same, where you have not chosen a heap |
| an object pool | no | It hands out finished objects, one at a time. But an object can hold the arena's first room: "Start on the stack", below, works with any bytes you own |

`arena_from(buffers, heap)` puts a heap of yours behind the pool, and
`arena_from(buffers, alloc::only)` nothing. **The pool must live longer than the arena,**
and so must a heap that is an object with data in it. So make them first.

That arena is about 200 bytes large, because it keeps its own accounts. For many arenas,
make the source once, with `pages_from` and the same arguments, and give it to each of
them. An arena made that way is seven pointers large, and over a heap, one page waits for
the next arena:

<!-- example: examples/arena_guests.cpp#rewind -->
```cpp
gheap::general_heap heap;
auto pages = alloc::pages_from(heap); // for as many arenas as you like
alloc::arena texts(pages);
alloc::arena list(pages); // of its own, so that no rewind of the texts takes it along
alloc::arena_vector<std::string_view> guests(list);

for (const char* line : {"Anna,Ben", "Chris,Dora,,Emil", "Finn"}) {
  const auto before = texts.mark();
  const std::size_t had = guests.size();
  if (!read_line(texts, guests, line)) {
    texts.rewind(before); // Chris and Dora were already in: out again
    guests.truncate(had);
    std::printf("not understood: %s\n", line);
  }
}
for (const std::string_view guest : guests)
  std::printf("%.*s\n", static_cast<int>(guest.size()), guest.data());
```

<!-- output: examples/arena_guests.out -->
```text
not understood: Chris,Dora,,Emil
Anna
Ben
Finn
```

It reads guests, line by line, and the second line turns out to be broken when half of it
is in. `mark` remembers where an arena was, and `rewind` drops all that came after. **Your
own lists do not rewind:** `guests` is cut back by hand. This is the function that reads a
line, and it takes an `alloc::arena&`, whatever the arena draws from:

<!-- example: examples/guest_list.hpp#read -->
```cpp
// Adds the names of a line such as "Anna,Ben" to the list, and keeps their text in `texts`.
// false: a name is empty, or there is no memory. Some names may then be in the list already.
inline bool read_line(vtr::alloc::arena& texts, vtr::alloc::arena_vector<std::string_view>& guests,
                      std::string_view line) {
  for (;;) {
    const std::size_t end = line.find(',');
    const auto name = texts.copy(line.substr(0, end));
    if (!name || name->empty() || !guests.push_back(*name))
      return false;
    if (end == line.npos)
      return true;
    line.remove_prefix(end + 1);
  }
}
```

An arena cannot be copied or moved, so pass it by reference.

## What an arena hands out

| | gives | there is no memory when |
|---|---|---|
| `make<T>(...)` | a `T*`, made from the arguments | `if (!it)` |
| `make_array<T>(n)` | a span of `T`, all zero or default | `if (!it)` |
| `copy(text)` | an `optional<string_view>`, to read | `if (!it)` |
| `allocate(bytes)` | a `void*` to raw bytes, right for any ordinary type | `if (!it)` |
| `arena_vector<T>`: `push_back`, `append`, `reserve` | a list that grows | `if (!list.push_back(x))`, and the list is as it was |

The first three together, for a cinema:

<!-- example: examples/arena_pieces.cpp#booking -->
```cpp
struct booking {
  std::string_view film;
  std::span<int> seats;
};

// Null: there is no memory. What was taken by then goes back with the rest.
booking* book(alloc::arena& notes, std::string_view film, int first_seat, std::size_t people) {
  const auto title = notes.copy(film); // the caller's text may change now
  const auto seats = notes.make_array<int>(people);
  if (!title || !seats)
    return nullptr;
  for (int& seat : seats)
    seat = first_seat++;
  return notes.make<booking>(*title, seats);
}
```

<!-- output: examples/arena_pieces.out -->
```text
Metropolis: 41 42 43
```

For text that you want to change, take a `make_array<char>`, or an `arena_vector<char>`,
whose `append` takes text: a literal, a `std::string`, a `string_view`. A `char` array that
you fill yourself does not compile there, because nobody knows how much of it is text; pass
a `string_view` of that much. `used()` counts the bytes handed out, and `held()` those that
the arena has taken for it.

A list grows where it is as long as it is the newest piece and the buffer has room. Else it
moves to a place twice as large, and the old one stays taken until the arena ends. A list
can so hold up to four times its size: 100,000 numbers pushed one by one held 1 MiB for
400 kB of them. Where you know how many will come, `reserve` avoids that.

An allocation takes [about 12 instructions](README.md#benchmarks) with Clang 20, and
giving all of them back one call. `std::pmr::monotonic_buffer_resource` is the standard's
arena. **Take that one if the standard's containers are all that you want in it,** such as
a `std::pmr::map`. This one is for programs that must not throw when memory runs out, have
no standard heap, draw from a pool, or want to take a part back. It takes the standard's
containers too: `alloc::arena_std_vector<std::string> names(arena);` from
`<vtr/arena/arena_allocator.hpp>` is a `std::vector` in the arena, for elements that have
a destructor. It must go before the arena's memory does, and throws `std::bad_alloc` when
there is none.

The newest piece can also grow where it is: `extend(piece, 100, 150)` makes 100 bytes at
the pointer `piece` into 150. It says `false` when something came after that piece, when
the buffer is full, and always when the piece did not fit into one to begin with; then
allocate a new one and copy. `arena_vector` does all of that for you.

## Start on the stack

Most jobs are small. Give the arena some room of your own, and it goes to the heap only
when that is full:

<!-- example: examples/arena_room.cpp#room -->
```cpp
auto pages = alloc::pages_from(alloc::default_heap);
alignas(16) std::array<std::byte, 1024> table; // on the stack
alloc::arena desk(table, &pages);

for (int letter = 1; letter <= 3; ++letter) {
  if (desk.allocate(400) == nullptr)
    return 1; // the computer has no more memory
  std::printf("%d bytes used of %d\n", static_cast<int>(desk.used()),
              static_cast<int>(desk.held()));
}
```

<!-- output: examples/arena_room.out -->
```text
400 bytes used of 1024
800 bytes used of 1024
1200 bytes used of 5120
```

Of the room, 48 bytes are the arena's own. The room and the pages must live longer than the
arena. Without `&pages`, the arena has the room and nothing else, and then says no.

## Limit what strangers can take

With a heap behind it, an arena grows until the computer has no more memory. So the limit
belongs on what you let in. The length of a request is not enough: `items=20000000` is 14
bytes, and an array of so many numbers takes 80 MB. **Each count that somebody sends needs
a limit of its own**, before the arena sees it:

<!-- example: examples/arena_order.cpp#count -->
```cpp
constexpr std::size_t most_lines = 100;

// Room for the lines of an order. `if (!lines)`: too many of them, or no memory.
alloc::arena_array<int> order_lines(alloc::arena& notes, std::size_t count) {
  if (count > most_lines)
    return {};
  return notes.make_array<int>(count);
}
```

Where all requests together must not use more than their share, give the arenas a pool of
that size, and nothing else:

<!-- example: examples/arena_order.cpp#pages -->
```cpp
static vtr::fixed_buffer_pool<4096, 2> pages;
auto notes = alloc::arena_from(pages, alloc::only);

int pieces = 0;
while (pieces < 100 && notes.allocate(1000) != nullptr)
  ++pieces;
std::printf("%d pieces of 1000 bytes, and then no more\n", pieces);
```

<!-- output: examples/arena_order.out -->
```text
an order of 3 lines: taken
an order of 20000000 lines: refused
8 pieces of 1000 bytes, and then no more
```

`only` makes the pool the limit, so the pool must have one. A `paged_buffer_pool` grows, and
with it the arena.

## When it goes wrong

**Somebody keeps a piece after its arena has gone.** That is the one great danger:

<!-- example: examples/arena_late.cpp#late -->
```cpp
paged_buffer_pool<> buffers(2048);
std::string_view winner;
{
  auto first_party = alloc::arena_from(buffers, alloc::then_heap);
  if (const auto name = first_party.copy("Anna"))
    winner = *name;
} // the name goes back here, and the next party gets the same buffer
auto second_party = alloc::arena_from(buffers, alloc::then_heap);
if (!second_party.copy("Otto"))
  return 1;
std::printf("the winner is %.*s\n", static_cast<int>(winner.size()), winner.data());
```

<!-- output: examples/arena_late.out -->
```text
the winner is Otto
```

Copy what must live longer into a `std::string`, or into an arena that lives longer. To
find such a mistake, make a Debug build (`-DCMAKE_BUILD_TYPE=Debug`): it overwrites all
that goes back with `0xdd`, a room of your own included, so a late read shows garbage until
somebody else writes there, as Otto did here. AddressSanitizer does not report it, because
the buffer is still in use.

- **You put a `std::string` or a `std::vector` in.** It does not compile: "an arena runs
  no destructor". Put a `string_view` of a `copy` there, or a span from `make_array`.
- **You rewind to a mark that the arena does not have**: of another arena, or from before a
  `release` or an earlier rewind. The program ends with `vtr panic: arena: rewind to a mark
  the arena does not have`. Two cases are not always noticed, and then pieces that you
  still use are handed out again. A mark of an arena that is gone, when the new one has the
  same buffer or the same room: only a Debug build is sure to see it. And a mark that an
  earlier rewind within the same buffer has dropped: nothing sees that.
- **You use a list after its pieces went back**: after a `release()`, or a rewind to before
  it last grew. Nothing reports it, and `clear()` does not help, because the list keeps its
  old place. Make a new list. To keep one through a rewind, give it an arena of its own, as
  above, or `reserve` before the mark.
- **You `adopt`.** `b.adopt(a)` hands all that `a` holds to `b`, when both draw from the
  same `pages_from`; two arenas from `arena_from` never do, and the program ends. A list
  that was in `a` stays readable, but still grows from `a`.
- **The room or the pages are gone before the arena.** The arena then reads and writes
  where something else may be. Only a pool that goes first ends the program.
- **An arena lives as long as the program.** It never gets smaller by itself. Release it
  after each round of work.
- **Two threads share an arena or its pages.** Nothing is locked, and nothing notices. Give
  each thread its own. On one thread, any number of arenas can use the same pages at the
  same time.

## Testing your program

What does your code do when there is no memory? `test_memory`, from
`<vtr/arena/testing/memory.hpp>`, stands in for the pages. Here it has room for 0 blocks,
then for 1, and so on, until the work gets done:

<!-- example: examples/arena_guests_test.cpp#test -->
```cpp
// Whether "Anna,Ben" is read when the memory has this many blocks and no more.
bool reads(alloc::testing::test_memory& memory, std::size_t blocks) {
  memory.max_live = blocks;
  alloc::arena notes(memory);
  alloc::arena_vector<std::string_view> guests(notes);
  return read_line(notes, guests, "Anna,Ben") && guests.size() == 2 && guests[0] == "Anna" &&
         guests[1] == "Ben";
}

int main() {
  alloc::testing::test_memory memory;
  int needed = 0;
  while (needed < 100 && !reads(memory, static_cast<std::size_t>(needed)))
    ++needed; // it said that there is no memory, and nothing else happened
  std::printf("read with %d blocks, refused with fewer; blocks left over: %d\n", needed,
              static_cast<int>(memory.live));
}
```

<!-- output: examples/arena_guests_test.out -->
```text
read with 3 blocks, refused with fewer; blocks left over: 0
```

Here each piece is a block of its own, so that each can fail; a real arena takes far fewer.
`live` counts those that have not gone back. When a block goes back it is overwritten and
freed, so AddressSanitizer finds a piece that is used too late. To refuse one allocation
and grant the next, set `fail_at` to its number: a list that is refused twice the room asks
for less, and may get by.

A function under test takes an `alloc::arena&`, or an `alloc::page_supply&`, which is the
type that `pages_from` makes and for which a `test_memory` can be passed.

## Where it stands

Grade: **shippable**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

vtr's web server keeps each request in one of these. Not there, and said above: the
standard's containers, and destructors.
