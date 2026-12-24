# pools: things of one size, lent and given back

A program that sends and receives needs buffers all the time, one for each packet, and all
of the same size. A pool lends you one, and it comes back by itself when you are done with
it, wherever your program has carried it in the meantime. The pool knows how many are out,
and it tells you when there are no more instead of throwing.

## A first program

<!-- example: examples/pools_example.cpp -->
```cpp
// A post office lends an envelope for each letter, and gets it back when the letter is read.
#include <cstdint>
#include <cstdio>
#include <cstring>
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
    const auto length = static_cast<std::uint32_t>(text.size());
    std::memcpy(letter.append(length).data(), text.data(), length);
    mailbox.push_back(std::move(letter));
  }

  while (!mailbox.empty()) {
    const auto text = mailbox.front().bytes();
    std::printf("%d in use: %.*s\n", static_cast<int>(envelopes.count() - envelopes.available()),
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
copied, like a `std::unique_ptr`, and `append` makes room for more bytes in it.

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
  const auto length = static_cast<std::uint32_t>(text.size());
  std::memcpy(letter.append(length).data(), text.data(), length);
  mailbox.push_back(std::move(letter));
  return true;
}
```

An empty pool is an answer and not an error, so nothing waits. Do not ask again in a loop:
try when a buffer may have come back.

The limit holds for what borrows from the pool. An arena that takes its pages from one
goes on to the heap when the pool is empty;
[its guide](../arena/USAGE.md#limit-what-strangers-can-take) shows how to stop that.

## Lend out objects

Is a pool the right place for your objects? The numbers are further down.

- **Take an `object_pool`** when what comes back is lent again at once, where it is one
  and a half to five times as quick as `new`; when you want to know how many are alive; or
  when there is no standard heap, or no exception wanted when memory runs out.
- **Take `new` or [`vtr::gheap`](../gheap/USAGE.md)** when many are alive and any of them
  may go next. For objects of up to 200 bytes the pool takes up to twice as long there;
  for 1500 bytes it is about as quick as `new` with 1000 alive, and a quarter slower with
  100,000.
- **For a queue,** where the oldest goes first, as packets do, the pool is as quick as
  `new` or quicker until the queue gets too large for the processor's cache. For 1500
  bytes that was between 20,000 and 30,000 waiting, and with 100,000 the pool took half as
  long again as `new`. `gheap` was quicker than both up to 50,000.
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
machine; [all the numbers](../../../research/object-pool-order/results-2026-12-24.txt)):

| Alive | Which one goes back | `object_pool` | `new`, glibc | [`vtr::gheap`](../gheap/USAGE.md) |
|---|---|---|---|---|
| 1 | the same | 6 and 5 | 10 and 26 | 11 and 12 |
| 1000 | the oldest | 10 and 9 | 10 and 17 | 9 and 7 |
| 1000 | any | 19 and 17 | 10 and 19 | 10 and 18 |
| 100,000 | the oldest | 9 and 25 | 10 and 17 | 7 and 17 |
| 100,000 | any | 57 and 115 | 29 and 92 | 20 and 59 |

The pool grows as long as there is memory; to have at most ten rockets, look at `live()`.
Each place is a multiple of 64 bytes, so small objects waste most of theirs, and a
`pool_ptr` is three pointers large.

## When it goes wrong

**A buffer comes back as it was.** Nobody cleans it, so the next one to borrow it can read
what the last one wrote:

<!-- example: examples/pools_used.cpp#used -->
```cpp
static vtr::fixed_buffer_pool<200, 1> envelopes;
std::deque<vtr::lease> mailbox;
write_letter(envelopes, mailbox, "I love you, but do not tell anybody.");
mailbox.clear(); // read, and the envelope is back

vtr::lease next = envelopes.try_acquire();
const auto text = next.append(36); // room for 36 bytes, and nothing written yet
std::printf("the end of it: %.*s\n", 12, reinterpret_cast<const char*>(text.data() + 24));
```

<!-- output: examples/pools_used.out -->
```text
the end of it: ell anybody.
```

`append` only makes room. Write all of it before you send it, or somebody else's secret
goes along. That is so even in a buffer that nobody used: its first bytes are an address
of the pool's own, which tells a stranger where your memory lies. A member that an
object's constructor leaves out shows old bytes in the same way.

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
  std::printf("the text is right: %s, all envelopes are back: %s\n",
              text == "Dear Anna," ? "yes" : "no",
              envelopes.available() == envelopes.count() ? "yes" : "no");
}
```

<!-- output: examples/pools_post_test.out -->
```text
too long: refused, first: taken, second: refused
the text is right: yes, all envelopes are back: yes
```

Look at `available() == count()` at the end of each test: a buffer that is missing is
still kept somewhere.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

Every packet in vtr's network stack lies in one of these buffers. The object pool is
good at reuse in order, and not yet at random order.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `const auto length = static_cast<std::uint32_t>(text.size());` breaks 1: a lease takes
  no text, so length, cast and copy are written by hand. Wanted: `letter.append(text)`.
- `static_cast<int>(envelopes.count() - envelopes.available()),` breaks 1: how many are
  out has to be worked out. Wanted: `envelopes.in_use()`, as an object pool has `live()`.
- `const auto text = next.append(36); // room for 36 bytes, and nothing written yet`
  breaks 3: old bytes look like new ones. Wanted: a debug build that overwrites what comes
  back.
- "An object pool is slow in random order." breaks 4: whoever hears of an object pool
  wants it for speed, whatever comes back first. Wanted: one that is never slower than the
  general heap.
