# pools: buffers of one size, lent and given back

A program that sends and receives needs buffers all the time, one for each packet, and all
of the same size. A pool lends you one, and it comes back by itself when you are done with
it, wherever your program has carried it in the meantime. The pool knows how many are out,
and it tells you when there are no more instead of throwing.

## A first program

<!-- example: examples/pools_example.cpp -->
```cpp
// A post office lends an envelope for each letter, and gets it back when the letter is read.
#include <cstdio>
#include <deque>
#include <string_view>
#include <utility>
#include <vtr/pools/paged_buffer_pool.hpp>

int main() {
  vtr::paged_buffer_pool<> envelopes(200); // each holds up to 200 bytes
  std::deque<vtr::lease> mailbox;

  for (const std::string_view text : {"Dear Anna,", "Dear Ben,", "Dear Chris,"}) {
    vtr::lease letter = envelopes.try_acquire();
    if (!letter)
      return 1; // the computer has no more memory
    letter.append(text);
    mailbox.push_back(std::move(letter));
  }

  while (!mailbox.empty()) {
    const auto text = mailbox.front().bytes();
    std::printf("%d in use: %.*s\n", static_cast<int>(envelopes.in_use()),
                static_cast<int>(text.size()), reinterpret_cast<const char*>(text.data()));
    mailbox.pop_front(); // the envelope goes back
  }
}
```

<!-- output: examples/pools_example.out -->
```text
3 in use: Dear Anna,
2 in use: Dear Ben,
1 in use: Dear Chris,
```

`try_acquire` gives you a `vtr::lease`, which owns the envelope. It can be moved and not
copied, like a `std::unique_ptr`. `append` puts a text behind what is there already, and a
text that does not fit ends the program, so compare a stranger's with `tailroom()` first.

To write an address in front of a text that is already there, ask for the room when you
borrow: `letter = envelopes.try_acquire(12);`, and later `letter.prepend(12)` gives you
those 12 bytes. They are part of the 200, so 188 are left for the text. Asking for more
than the 200 ends the program. [`buffer`'s
guide](../buffer/USAGE.md) shows this and all else that a lease can do, such as sending
one text to many readers.

A `paged_buffer_pool` has no number to choose. It takes no memory until you ask, then
enough for several buffers at once, and gives a piece back when all its buffers are free,
but for one or two that it keeps for the next burst. `count()` says how many buffers it
has at the moment, lent out or not.

Link `vtr::pools`. The headers are `<vtr/pools/paged_buffer_pool.hpp>` for this one,
`<vtr/pools/buffer_pool.hpp>` for the next, and `<vtr/pools/object_pool.hpp>`.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Have a fixed number

On a board without an operating system, or where a job must never use more than its share,
say how many there are. The memory lies in the pool itself, so none is ever taken:

<!-- example: examples/pools_village.cpp#village -->
```cpp
static vtr::fixed_buffer_pool<200, 3> envelopes;
std::deque<vtr::lease> mailbox;

for (int letter = 1; letter <= 4; ++letter)
  std::printf("letter %d: %s\n", letter,
              write_letter(envelopes, mailbox, "Dear Anna,") ? "in the mailbox" : "no envelope");

mailbox.pop_front(); // Anna reads one
std::printf("again: %s\n",
            write_letter(envelopes, mailbox, "Dear Anna,") ? "in the mailbox" : "no envelope");
std::printf("refused so far: %d\n", static_cast<int>(envelopes.stats().acquire_failures));
```

<!-- output: examples/pools_village.out -->
```text
letter 1: in the mailbox
letter 2: in the mailbox
letter 3: in the mailbox
letter 4: no envelope
again: in the mailbox
refused so far: 1
```

It is `static` so that a large one does not lie on the stack. `write_letter` takes either
kind of pool, because each is a `vtr::buffer_pool`:

<!-- example: examples/post.hpp#write -->
```cpp
// Puts a letter into the mailbox. false: there is no envelope, or the text is too long.
inline bool write_letter(vtr::buffer_pool& envelopes, std::deque<vtr::lease>& mailbox,
                         std::string_view text) {
  if (text.size() > envelopes.buffer_size())
    return false;
  vtr::lease letter = envelopes.try_acquire();
  if (!letter)
    return false;
  letter.append(text);
  mailbox.push_back(std::move(letter));
  return true;
}
```

An empty pool is an answer and not an error, so nothing waits. Do not ask again in a loop:
try when a buffer may have come back.

An [arena](../arena/USAGE.md) can take its memory from the same pool, for many small things
of all sizes. When you make one you say what happens once the pool is empty:
`alloc::then_heap` goes on to the heap, and with `alloc::only` the limit holds for the arena
too.

## Lend out objects

Is a pool the right place for your objects? The numbers are further down.

- **Take an `object_pool`** when what comes back is lent again at once, where it is one
  and a half to five times as quick as `new`; when you want to know how many are alive; or
  when there is no standard heap, or no exception wanted when memory runs out.
- **Take [`vtr::gheap`](../gheap/USAGE.md)** when very many are alive and any of them may
  go next. With 100,000 alive it took 19 to 36 ns for objects of up to 200 bytes, where
  `new` took 19 to 55 and the pool 45 to 74. With 1000 alive the three are close for small
  objects: the pool took 9 to 14 ns, depending on the program around it, and `new` 9 to
  10. For 1500 bytes the pool was the quickest of the three there.
- **For a queue,** where the oldest goes first, as packets do, the pool is as quick as
  `new` or quicker until the queue gets too large for the processor's cache. For 1500
  bytes that was between 20,000 and 30,000 waiting, and with 100,000 the pool took a third
  longer than `new` to twice as long. `gheap` was quicker than both up to 50,000.
- **Take a `std::vector`** when you make them all and drop them all, or go through them
  often: they lie side by side, and each costs only its own size.

An `object_pool` makes your object in one of its places, and hands you a `pool_ptr`, which
works like a `std::unique_ptr`, with `->`, `*` and `reset()`:

<!-- example: examples/pools_fireworks.cpp#rockets -->
```cpp
struct rocket {
  int number;
  int height = 0;
  explicit rocket(int n) : number(n) {}
  ~rocket() { std::printf("rocket %d bursts at %d m\n", number, height); }
  rocket(const rocket&) = delete;
  rocket& operator=(const rocket&) = delete;
};

int main() {
  vtr::object_pool<rocket> rockets; // must be gone last, so it comes first
  std::vector<vtr::pool_ptr<rocket>> sky;

  for (int second = 1; second <= 4; ++second) {
    if (second <= 2)
      if (auto lit = rockets.acquire(second)) // an empty one: no more memory
        sky.push_back(std::move(lit));
    for (auto& r : sky)
      r->height += 50 * r->number;
    std::erase_if(sky, [](const auto& r) { return r->height >= 150; });
  }
  std::printf("in the air: %d\n", static_cast<int>(rockets.live()));
}
```

<!-- output: examples/pools_fireworks.out -->
```text
rocket 1 bursts at 150 m
rocket 2 bursts at 200 m
in the air: 0
```

To give one object back and take another took this many nanoseconds, for objects of 20
bytes and of 1500 (Ryzen 9 5950X with 32 MiB of L3 cache, GCC 14 at `-O2`, a quiet
machine; [all the numbers](../../../research/object-pool-order/results-2026-12-28.txt)):

| Alive | Which one goes back | `object_pool` | `new`, glibc | [`vtr::gheap`](../gheap/USAGE.md) |
|---|---|---|---|---|
| 1 | the same | 5 and 5 | 9 and 26 | 10 and 10 |
| 1000 | the oldest | 6 and 8 | 9 and 16 | 8 and 7 |
| 1000 | any | 13 and 13 | 10 and 19 | 9 and 18 |
| 100,000 | the oldest | 7 and 23 | 9 and 17 | 6 and 18 |
| 100,000 | any | 46 and 110 | 27 and 87 | 19 and 53 |

The pool grows as long as there is memory; to have at most ten rockets, look at `live()`.
Each place is a multiple of 64 bytes, so small objects waste most of theirs, and a
`pool_ptr` is three pointers large.

## When it goes wrong

**A buffer is never empty when you get it.** Nobody cleans it, so the next one to borrow it
can read what the last one wrote:

<!-- example: examples/pools_used.cpp#used -->
```cpp
static vtr::fixed_buffer_pool<200, 1> envelopes;
std::deque<vtr::lease> mailbox;
write_letter(envelopes, mailbox, "I love you, but do not tell anybody.");
mailbox.clear(); // read, and the envelope is back

vtr::lease next = envelopes.try_acquire();
const auto room = next.append(36); // room for 36 bytes, and nothing written yet
const bool empty = std::ranges::all_of(room, [](std::byte b) { return b == std::byte{0}; });
std::printf("the envelope is empty: %s\n", empty ? "yes" : "no");
```

<!-- output: examples/pools_used.out -->
```text
the envelope is empty: no
```

`append` with a number only makes room. Write all of it before you send it, or somebody
else's secret goes along. That is so even in a buffer that nobody used: its first bytes are
an address of the pool's own, which tells a stranger where your memory lies. A member that
an object's constructor leaves out shows old bytes in the same way.

To find such a mistake, make a Debug build (`-DCMAKE_BUILD_TYPE=Debug`). It overwrites each
buffer that comes back with `0xdd`, and the address too, so what you forgot to write is
garbage at once and not somebody's letter. The place of an object that is gone is
overwritten in the same way.

- **The pool is empty.** The lease is empty and `if (letter)` is false. If you do not
  look, `append` ends the program: `vtr panic: assertion failed: n <= tailroom()`.
- **The pool is gone before its buffers or objects.** The program ends with
  `vtr panic: assertion failed: stats_.live_bytes == 0`. C++ destroys what was made last
  first, so make the pool before all that borrows from it, as in each program here.
- **Two threads use one pool**, or a buffer is let go on another thread than it was
  borrowed on. Nothing is locked, and nothing notices. Give each thread a pool of its own,
  and send a buffer back to its thread through a ring of [`vtr::sync`](../sync/USAGE.md).
- **The pool stays large after a burst.** A piece of memory goes back only when all its
  buffers have. After 1000 buffers of 2048 bytes, a quarter of them still out, one in each
  piece, the pool still held all of its memory.
- **The buffers are large.** Those of up to 8192 bytes share their pieces of memory. A
  larger one has a piece for itself, whose size may be rounded up a good deal: one of 9000
  bytes took 16 KiB here.

## Testing your program

Give your code a very small pool, and it meets the empty one at once:

<!-- example: examples/pools_post_test.cpp#test -->
```cpp
int main() {
  static vtr::fixed_buffer_pool<10, 1> envelopes;
  std::deque<vtr::lease> mailbox;

  const bool too_long = write_letter(envelopes, mailbox, "Dear Anna, "); // 11 bytes
  const bool first = write_letter(envelopes, mailbox, "Dear Anna,");
  const bool second = write_letter(envelopes, mailbox, "Dear Ben,");
  const auto bytes = mailbox.front().bytes();
  const std::string text(reinterpret_cast<const char*>(bytes.data()), bytes.size());

  std::printf("too long: %s, first: %s, second: %s\n", too_long ? "taken" : "refused",
              first ? "taken" : "refused", second ? "taken" : "refused");
  mailbox.clear();
  std::printf("the text is right: %s, envelopes not back: %d\n",
              text == "Dear Anna," ? "yes" : "no", static_cast<int>(envelopes.in_use()));
}
```

<!-- output: examples/pools_post_test.out -->
```text
too long: refused, first: taken, second: refused
the text is right: yes, envelopes not back: 0
```

Look at `in_use()` at the end of each test: when it is not 0, a buffer is still kept
somewhere.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

Every packet in vtr's network stack lies in one of these buffers. The object pool is much
quicker than `new` when what comes back is lent again at once, and slower with very many
objects alive.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- "An object pool is slow with 100,000 objects alive." breaks 4: whoever hears of an
  object pool wants it for speed, however many there are. Wanted: one that is never slower
  than the general heap.
