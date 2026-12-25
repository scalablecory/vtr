# 0251: An arena says where its memory comes from

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-24)
- Date: 2026-12-24
- Phase: 12m (batch 1, `arena` and `pools`)
- Governs: `libraries/core/arena/`, `libraries/core/pools/`, `libraries/core/buffer/`,
  `hal/windows/rio/src/registered_pool.cpp`

## Context

The owner (2026-12-24), on the arena's guide:

> in the arena usage sample, it has an arena pulling from an arena. that doesn't make any
> sense to me as a realistic example. the arena would be pulling from potentially an
> object/buffer pool or gheap

The code does what the owner describes. `alloc::arena_memory` is no arena: it is a buffer
pool, or a heap behind two function pointers, with one spare page and the counts. Its name
hides that, and so does `alloc::arena party(memory)`. The guide shows a pool only in its
fourth program, behind a lambda that returns `nullptr`, and its first makes name badges.

The other frictions, from the two guides (12l) and their readers:

- **An empty pool is passed over in silence.** An arena over a pool of 2 pages gave 100 of
  100 pieces of 2000 bytes, 96 from the heap. To make the pool a limit takes a `take` that
  refuses.
- **A list that grows is linked by hand,** and comes out last first.
- **`make_array` says no in a way of its own:** `badges.data() == nullptr`, where `make`
  and `copy` take an `if (!x)`.
- **Late reads look right.** Text of an arena that has gone reads as the next one's.
- **`rewind` takes a mark of another, empty arena,** and drops all that this one holds.
- **`pools`:** a length, a cast and a `memcpy` for each text; no count of what is out; old
  bytes that look new; `fixed_buffer_pool<0, N>`, which divides by zero.

Bounds. The arena is on the path of every request: a program that uses nothing of this must
not grow by a byte or run an instruction more, `hello_web` first of all. `arena_memory` is
used in `http`, `http2`, `http3`, `web`, the web hosts and their twins, which another
session is changing: every call there compiles as it is. Decision 0114 stands (one concrete
arena of seven words, one pointer to what it draws from), and so do 0113 and 0124. In
`INTENT.md` an allocation succeeds until the machine runs out, and limits belong on the
work let in.

### What can feed an arena

Tried, not assumed (Clang 20; "What was tried", below):

| | Feeds an arena? | |
|---|---|---|
| a buffer pool, growing or fixed | yes | each buffer is a page. The arena keeps 48 bytes of it (32 on a 32-bit target), so buffers of 2 to 4 KiB suit, and one that also holds packets is right |
| a buffer pool of small buffers | hardly | of 64 bytes 16 are left, and 100 pieces of 32 bytes all came from the heap. Of 48, nothing is left |
| `vtr::gheap`, or the default heap | yes | pages of 4096 bytes, and a larger piece in a block of its own size |
| an object pool | not page by page | it gives constructed objects, each owned by a `pool_ptr`. But one object's bytes can be the arena's first room: a job with 1000 bytes in it, whose arena goes on to a buffer pool. An object of 48 bytes or fewer has room for nothing |

## Alternatives

**Where to say it.**

- *`alloc::arena notes(buffers)`.* The shortest. The arena has one pointer to its supply;
  a pool in its place needs a tag that the slow path tests, code in every image that links
  an arena. And it says nothing about what follows when the pool is empty.
- *A wider arena* that holds its supply: 152 bytes more for each request, stream and
  connection that has one, to save a line in a small program.
- *A class template over the source.* Decision 0114 ended that: every function that takes
  an arena would be a template again.
- *Chosen: `alloc::arena_from(...)`,* a function that returns an arena with its supply
  beside it, in a header of its own. It is an `alloc::arena&` wherever one is wanted.

**An empty pool.**

- *Pool only by default.* A growing pool would refuse a piece larger than a page while the
  machine has memory: against `INTENT.md`.
- *Heap next by default.* The owner's words of 2026-12-16 (`plan/rules.md`, "Per-request
  arenas") are near to it: "the arena should pull from the buffer pool when it can allocate
  pages of a specific length, otherwise it should allocate from the general-purpose heap
  allocator if it needs something even larger". They settle what happens to a piece larger
  than a page, and `then_heap` does just that. They do not speak of a pool that is empty,
  and there the default would be today's silence: whoever wrote `fixed_buffer_pool<4096, 2>`
  meant two.
- *By the pool's type,* fixed or growing. `buffer_pool&`, which most functions take, no
  longer knows, and nobody could guess it.
- *Chosen: no default.* The word stands at the line: `then_heap` or `only`. The bare call
  does not compile.

**The name.** `arena_source` and `arena_supply` begin as an arena does. `page_source` is
what decision 0113 calls the system's. `page_supply` says pages, and that they are
supplied.

**Late reads.** An always-on overwrite costs every request a `memset`. The existing
`VTR_DEBUG_CHECKS` is set by no preset, so nobody would see it, and it also changes the
executor. AddressSanitizer's own poisoning would need a call in the inline path to undo it.

## Decision

- **1. `page_supply`** is the name of what `arena_memory` was, the same struct with the same
  fields. `arena_memory` stays as an alias, without a warning.
- **2. `arena_from(source...)`** makes an arena and names its source where it is made.
  `pages_from(source...)` takes the same and makes a `page_supply` for many arenas, which
  keeps a spare page between them. The sources, in `vtr/arena/arena_from.hpp`:

  | | |
  |---|---|
  | `arena_from(buffers, alloc::then_heap)` | pages from the pool, and what it cannot give from the default heap |
  | `arena_from(buffers, heap)` | the same with a heap of yours |
  | `arena_from(buffers, alloc::only)` | the pool, and nothing else |
  | `arena_from(heap)` | any heap with decision 0040's two functions; `alloc::default_heap` is the default one |

  The type is `standalone_arena`, an `alloc::arena` of 26 words: for a job, not for each of
  a thousand streams, which share a `page_supply`.
- **3. An empty pool is answered by name:** `then_heap` or `only`. With `only`, a piece
  larger than a page is refused too. A `page_supply` filled in by hand keeps its meaning.
  Buffers under 64 bytes (48 on a 32-bit target), in which the arena's own bytes leave no
  room, are a mistake in the program and panic. When the pool refuses a page, the heap gives
  one of the same size, which serves the small pieces that follow and goes back to the
  heap; before, each piece was a heap block of its own. A piece larger than a page has a
  block of its own size.
- **4. `arena_vector<T>`,** in `vtr/arena/arena_vector.hpp`: elements side by side, in
  order. `push_back`, `append` (also text, for `char`) and `reserve` say `false` when there
  is no memory, and the list is as it was. It grows in place while it is the newest piece,
  else into one twice the size, or as near to that as there is memory for. T is trivially
  copyable, since an arena runs no destructor. After a rewind to a mark older than its last
  growth the list is gone, as any piece is: a list that must outlive rewinds has an arena
  of its own. After an `adopt` its elements stay readable, and it still grows from the arena
  that was emptied.
- **5. `if (!x)` says no for every call.** `make_array` returns an `arena_array<T>`: a
  `std::span<T>` whose test is whether there was memory. None asked for is a yes. It is a
  view and a borrowed range, and takes a part of itself (`r = r.first(2)`), so what compiled
  with a span still does, but for a deduction that names `std::span<T>` itself.
- **6. A Debug build overwrites what goes back** with `0xdd`: an arena's pages, runs and
  room at `release` and `rewind`, and a pool's buffers at their return. A buffer that is
  lent then has `0xdd` in the free list's words too. "Debug" is CMake's build type, by way
  of `VTR_DEBUG_FILL`, which `vtr::pools` passes on to whoever links it. It changes no
  layout, and other build types have no code for it.
- **7. A rewind to a mark that this arena does not have panics** where that can be seen for
  nothing. A mark of an arena with no block carries the arena's address where the block's
  number stands. What is seen:
  - *In every build:* a mark whose newest block this arena does not hold, by the block's
    address and by its number, which no two blocks of one `page_supply` share; and a mark
    without a block of an arena that stood at another address. So any mark of an arena that
    is still alive is seen.
  - *In a Debug build also* a mark of an arena that is gone, when this one has a supply of
    its own and got the same first buffer, or has the same room: the numbers are unique in
    the program there. In other builds that takes a counter for the whole program, which is
    an atomic and grows every image, so there it passes.
  - *Never* a mark within one page that an earlier rewind went back past, and one without a
    block of an arena that is gone and stood at this one's address.
- **8. `lease::append(text)`,** and the same for bytes, copies and returns where they went.
  Too long is a broken contract, as for `append(n)`: ask `tailroom()` first where a stranger
  chose the length. Of a literal, all but its last 0 is taken, zeros inside it too. An
  array of `char` that can be written to does not compile, here and in `arena_vector`: how
  much of it is text is not known, and reading to a 0 may read past it.
- **9. `buffer_pool::in_use()`** counts the buffers that are lent.
- **10. A buffer size of 0** does not compile in `fixed_buffer_pool`, and panics in
  `buffer_pool` and `paged_buffer_pool`.
- **11. `try_acquire` does not clear the free list's words** outside a Debug build. That is
  22 bytes at each inlined call (Clang), and three stores for each packet, and it would
  not make the buffer clean: the rest holds the last user's bytes. Whoever sends a buffer
  writes all of it; `append(text)` makes that the short way.
- **12. `object_pool` in random order is not cured here** ("What was tried").

### The target programs

They compile on GCC 14 and Clang 20 with `-Wall -Wextra -Wconversion`, and ran, against a
draft of the two headers. The lines marked `(8)` and `(9)` had today's calls in their
place.

The arena's first: a cafe's server.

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
  std::printf(" (buffers in use: %d)\n", static_cast<int>(buffers.in_use())); // (9)
  return true;
} // the list goes, and its page is back in the pool

int main() {
  paged_buffer_pool<> buffers(2048); // the server's: a buffer holds a packet, or a page
  for (const char* order : {"tea,cake,juice", "coffee,apple pie"})
    if (!answer(buffers, order))
      return 1;
  std::printf("buffers in use: %d\n", static_cast<int>(buffers.in_use())); // (9)
}
```

```text
3: cake juice tea (buffers in use: 1)
2: apple pie coffee (buffers in use: 1)
buffers in use: 0
```

The second: gheap, one supply for two arenas, and a broken line taken back.

```cpp
bool read_line(alloc::arena& texts, alloc::arena_vector<std::string_view>& guests,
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

int main() {
  gheap::general_heap heap;
  auto pages = alloc::pages_from(heap);
  alloc::arena texts(pages);
  alloc::arena list(pages); // an arena of its own: a rewind of the texts leaves it alone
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
}
```

```text
not understood: Chris,Dora,,Emil
Anna
Ben
Finn
```

A limit, in place of the lambda:

```cpp
static fixed_buffer_pool<4096, 2> pages;
auto notes = alloc::arena_from(pages, alloc::only);
int pieces = 0;
while (pieces < 100 && notes.allocate(1000) != nullptr)
  ++pieces; // 8, and then no more
```

The pools' first program changes in two places: `letter.append(text);` for the length, the
cast and the copy (8), and `envelopes.in_use()` (9).

The guides that make an arena follow where it helps their reader. `json`'s programs take
`alloc::arena_from(alloc::default_heap)` for `std::byte room[256]`, a size to guess.
`web-json`'s check does the same: its web server's arenas take their pages from the heap
(`platforms/web-host/common/include/vtr/web_host/arena_pages.hpp`), not from the pool of
its packets. `uri` keeps its rooms: there the room is the limit on what a stranger sent.
`coro` and `allocators` only name the arena, and get the new name.

## Consequences

- The line that makes an arena answers the owner's question, and an empty pool does what
  that line says.
- `page_supply` and `arena_memory` are one type under two names until the web libraries
  change theirs.
- A Debug build of any program that links `vtr::pools` or `vtr::arena` is slower by a
  `memset` for each buffer and arena. Tests that read a buffer after its return fail there;
  the presets `linux-gcc` and `linux-asan` are such builds, so the dependents' tests are
  part of this change's checks.
- An `arena_vector` that moves leaves its old piece behind until the release, so it holds up
  to four times its elements: 100,000 `int`s pushed one by one held 1 MiB for 400 kB of
  them. `reserve` avoids it.
- `only` over a pool that grows is no limit: the pool refuses nothing before the machine's
  memory ends.
- Revisit item 2 if programs come to make a `standalone_arena` for each of many live jobs.

## Evidence

### What was tried

2026-12-24, Ryzen 9 5950X, GCC 14 and Clang 20, `-O2`.

- **What feeds an arena:** the first 48 bytes of a block are the arena's. The bytes of one
  4096-byte pooled object gave 253 pieces of 16 bytes; those of a 48-byte one gave none.
  Buffers of 64 bytes: 100 pieces of 32 bytes, no page, 100 from the heap. Buffers of 128:
  50 pages.
- **As built,** against main before it: `hello_web`'s code is 16 bytes smaller on kvm-x86_64
  and unchanged on qemu-aarch64. `arena_bench` on linux-clang, in instructions: the inline
  allocation and `rewind` as before, a page taken and given back 247.1 (248.1 before), a run
  293.4 (292.4).
- **Item 7:** `rewind` grows from 202 to 213 bytes (Clang) and 264 to 280 (GCC), and an
  inlined `mark` by 1 (Clang) or none. The bytes came out of `release`'s general path.
- **A Debug build** (linux-gcc, `-Og`), in instructions: a page taken and given back 483 to
  4643, an 8 KiB run 463 to 8706, a pool's buffer 170 to 330.
- **Item 11:** `try_acquire` and the clearing, as its own function: 16 more bytes with GCC,
  22 with Clang.
- **Object pool, random order:** counted, the guess in the plan is right: 3.99 to 4.02 list
  moves for one object back and another taken, with 100,000 alive. But they are not the
  cause. A pool without its list of full slabs makes 2.0, and with 1000 alive takes as long
  as before (18 to 19 ns for 20 bytes, `new` 10); with 100,000 alive no difference showed
  through the noise. The machine was loaded (25 to 45), so only the counts are exact. The
  cure is another order of reuse, one free list for the whole pool, which changes when
  slabs go back and so decision 0113's item 7: a piece of work of its own.
