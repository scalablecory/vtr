# gheap: memory of any size, given back when you are done

A photo viewer runs all evening. Its cache held 2,000 pictures at nine and holds 200 at
ten, and the task manager may still show its nine o'clock size, because the freed memory
is scattered between the pictures that stayed. This heap takes blocks of any size,
frees them in any order and from any thread, and gives that memory back when you say so.
It also stops the program at the mistake when a block is freed twice. If your blocks come
and go with a request, or you need a firm limit, take an arena (`vtr::arena`) or a pool
(`vtr::pools`) instead.

## A first program

The viewer's evening, on the heap that comes ready-made for Linux.

<!-- example: examples/gheap_example.cpp -->
```cpp
// A photo viewer's cache: pictures of every size come in, most are thrown out again in no
// particular order, and their memory goes back to the system.
#include <cstddef>
#include <cstdio>
#include <map>
#include <random>
#include <vector>
#include <vtr/allocators/std_adapter.hpp>
#include <vtr/gheap/linux.hpp>

using heap = vtr::gheap::general_heap; // one for the whole program: there is no object to pass
using picture = std::vector<std::byte, vtr::alloc::std_allocator<std::byte, heap>>;

void show(const char* when, const std::map<int, picture>& cache) {
  std::size_t bytes = 0;
  for (const auto& [number, one] : cache)
    bytes += one.size();
  const auto store = heap::stats().store;
  std::printf("%-21s %4zu pictures, %3zu MiB, in %3zu MiB of memory\n", when, cache.size(),
              bytes >> 20, (store.held - store.returned) >> 20);
}

int main() {
  std::minstd_rand random; // the same sizes each time
  std::map<int, picture> cache;
  for (int number = 0; number < 2000; ++number)
    cache.emplace(number, picture(1'000 + random() % 300'000)); // 1 to 300 kB
  show("a long evening:", cache);

  std::erase_if(cache, [](const auto& entry) { return entry.first % 10 != 0; });
  show("nine of ten gone:", cache);

  heap::give_back(); // before a long time of little use
  show("given back:", cache);

  cache.clear();
  heap::give_back();
  show("the viewer closes:", cache);
}
```

<!-- output: examples/gheap_example.out -->
```text
a long evening:       2000 pictures, 290 MiB, in 344 MiB of memory
nine of ten gone:      200 pictures,  29 MiB, in 322 MiB of memory
given back:            200 pictures,  29 MiB, in  50 MiB of memory
the viewer closes:       0 pictures,   0 MiB, in   0 MiB of memory
```

`heap` has only static functions, so any part of the program, and any container through
`std_allocator`, uses the same one. `stats()` counts for the whole program: `held` is what
came from the system, and `returned` what of it went back in pieces from between blocks.
Link `vtr::gheap-linux`, which brings the rest.

`give_back()` returned what lay free between the pictures, in pieces of 64 KiB; smaller
gaps stay for the next blocks. Until you call it, the heap keeps most of what is freed: it
has no thread of its own that would tidy up. It speaks for the thread that calls it. A
program with several needs [a word more](#free-on-another-thread).

## Decide whether it is the right one

A block is as large as you asked for, rounded up. This is what the rounding costs:

<!-- example: examples/gheap_sizes.cpp#sizes -->
```cpp
std::puts("  asked for   the block   aligned to 16 only");
for (const std::size_t bytes : {20, 100, 260, 1000, 5000, 40'000, 300'000, 3'000'000}) {
  void* const block = heap::allocate(bytes); // aligned for its size, to 64 bytes at most
  void* const plain = heap::allocate(bytes, 16);
  if (block == nullptr || plain == nullptr)
    return 1;
  std::printf("%11zu %11zu %11zu\n", bytes, heap::usable_size(block), heap::usable_size(plain));
  heap::deallocate(block);
  heap::deallocate(plain);
}
```

<!-- output: examples/gheap_sizes.out -->
```text
  asked for   the block   aligned to 16 only
         20          32          32
        100         128         112
        260         320         320
       1000        1024        1024
       5000        5120        5120
      40000       40960       40960
     300000      327680      327680
    3000000     3002368     3002368
```

Containers ask for the alignment of what they hold, 16 at least, which gives the last
column for most types. Beside the blocks, the heap keeps about 64 KiB of each 2 MiB for
itself, and the pages that are partly full.

In time, beside other allocators: nanoseconds for one allocation and its free, on an AMD
Ryzen 9 5950X with Clang 20. The whole table, with how it was measured, is in
[`gheap-linux`'s
README](../../../hal/linux/gheap-linux/README.md#beside-other-allocators).

| | this heap | glibc's malloc | mimalloc | tcmalloc |
|---|---|---|---|---|
| 64 bytes, one thread | 5.6 | 8.8 | 4.3 | 4.3 |
| 4 KiB, one thread | 17.3 | 778.9 | 18.8 | 6.1 |
| 100 KiB, one thread | 80.0 | 1948.9 | 44.1 | 6.6 |
| sizes mixed, one thread | 9.1 | 19.5 | 6.7 | 6.7 |
| four threads freeing each other's blocks | 66.4 | 66.0 | 62.1 | 17.9 |

- **Take it** for things whose size or lifetime you cannot foresee: documents, caches,
  what a user opens. Take it too when you want mistakes with blocks found in the released
  program; the times above are with the checks on.
- **Take an arena** for what a request allocates and drops together: an allocation moves a
  pointer, and one call frees it all.
- **Take a pool** for many blocks of one size, and where the number of them must be
  bounded.
- **Take tcmalloc** if threads free each other's blocks all day and nothing else matters.
- **Stay with malloc** when it is fast enough and you want neither the checks nor
  `give_back()`. To put this heap under a program's `malloc` without changing the program,
  there is `hal/linux/malloc-shim`.

An interrupt handler cannot use it.

## Free on another thread

A receiver thread allocates messages and the main thread frees them. That needs no care,
until you wonder where the memory is:

<!-- example: examples/gheap_threads.cpp#threads -->
```cpp
std::thread receiver([&] {
  for (int i = 0; i < 20'000; ++i)
    messages.push_back(heap::allocate(1000));
  received.count_down(); // over to the main thread, which frees them
  freed.wait();
  heap::give_back(); // this thread's heap, and what others freed to it
  show("the receiver gives back:");
});

received.wait();
show("20,000 messages received:");
for (void* const message : messages)
  heap::deallocate(message);
heap::give_back(); // the main thread's own heap: the messages are not in it
show("freed, the main thread gives back:");
freed.count_down();
receiver.join();
```

<!-- output: examples/gheap_threads.out -->
```text
20,000 messages received:           22 MiB from the system
freed, the main thread gives back:  22 MiB from the system
the receiver gives back:             0 MiB from the system
```

Each thread has a heap of its own, and a block goes back to the heap it came from, not to
the one of the thread that frees it. So the thread that allocates is the one that has to
give back. (`show` prints as in the first program.) When a thread ends, its heap waits for
the next new thread. Until one takes it, any thread's `give_back()` reaches it, with what
was freed to it later too. After that it is the new thread's to give back.

`give_back()` goes through all of a thread's heap, which takes longer the larger it is.
For a thread that is idle now and then there is `heap::collect()`, a small step at a time:
it takes back what others have freed, and returns whole stretches of 2 MiB that nobody has
used for a second, but not the free memory between blocks. It returns `true` while it
finds something to do: call it until it says `false`, and again the next time the thread
is idle.

## Give it memory of your own

Without an operating system you say what the heap is made of: where memory comes from, and
a random key for the checks.

<!-- example: examples/gheap_system.cpp#system -->
```cpp
struct board_system {
  // Where the memory comes from: vtr's page heap, whose memory is mapped in pages of 4 KiB
  // and 2 MiB.
  using provider = vtr::alloc::mapped_provider<vtr::alloc::pages_provider,
                                               vtr::alloc::page_size_set{4096, 2 << 20}>;
  static provider& memory() noexcept {
    static constinit vtr::alloc::pages_provider pages;
    static constinit provider mapped(pages);
    return mapped;
  }

  // The checks and the threading of this build: a heap for each thread, or for each CPU.
  using policy = vtr::gheap::heap_policy<>;

  // What the checks are keyed with. On a board, `source` is its random number generator.
  static policy::hardening::seed keys() noexcept {
    vtr::random::getrandom_source source;
    policy::hardening::seed drawn(0, 0);
    if (!vtr::random::make_key(source, drawn))
      vtr::panic("no entropy for the heap");
    return drawn;
  }
};
using heap = vtr::gheap::system_heap<board_system>;
```

<!-- output: examples/gheap_system.out -->
```text
two blocks out, 2048 KiB from the pages
both back, 0 KiB from the pages
```

This is the whole difference; `heap` is then used as above. Link `vtr::gheap`; the board's
own library brings the pages. On a board with several processors each has a heap, and on a
single one the heap has no locks and no atomic instructions. An image with such a system,
over the same two providers, makes 50,000 allocations of up to 4 MiB on x86-64 and on Arm,
checks the bytes of each, and says:

<!-- expected: ../../../platforms/x86_64-uefi/CMakeLists.txt#gheap_qemu -->
```text
gheap demo ok
```

`memory()` returns an object that lives as long as the program. Draw the key from real
entropy: with a constant one, somebody who can write to a freed block can forge what the
checks look for.

## When it goes wrong

**There is no memory.** `allocate` and `reallocate` return `nullptr` at once, and a block
that could not grow stays as it was ([the test below](#testing-your-program) shows how to
write that). A standard container has no way to pass that on: with
`std_allocator` the program ends, with the message `std_allocator: out of memory`.

**The program made a mistake.** Then it ends too, at the mistake and with a message that
names it, instead of days later somewhere else:

<!-- example: examples/gheap_misuse.cpp#mistakes -->
```cpp
if (mistake == "freed twice") {
  heap::deallocate(text);
  heap::deallocate(text);
} else if (mistake == "freed in the middle") {
  heap::deallocate(text + 16);
} else if (mistake == "freed with a wrong size") {
  heap::deallocate(text, 1000, vtr::alloc::natural);
} else if (mistake == "malloc's block freed here") {
  heap::deallocate(std::malloc(100));
} else if (mistake == "written to after its free") {
  heap::deallocate(text);
  std::strcpy(text, "too late");
  static_cast<void>(heap::allocate(100)); // gets the same block, and looks at it
} else if (mistake == "written past its end") {
  std::memset(text, 'x', heap::usable_size(text) + 8);
}
```

<!-- output: examples/gheap_misuse.out -->
```text
freed twice:               gheap: double free
freed in the middle:       gheap: not the start of a block
freed with a wrong size:   gheap: freed with another size than allocated
malloc's block freed here: gheap: not a block of this heap
written to after its free: gheap: a freed block was written to
written past its end:      nothing noticed
```

Writing to a freed block is found when the block is handed out again. Three things are not
found: writing past the end of a block, a second free that comes after the block has a new
owner, and a wrong size that rounds up to the same block. These are checks for bugs, and
no wall against an attacker. To look for the rest, run your tests under AddressSanitizer
with the default `malloc`.

## Testing your program

What does your program do when an allocation is refused? Give the code under test its heap
as a template parameter, and in the test one whose memory runs out on command. Link
`vtr::gheap`, `vtr::simulation` for `sim`, and `vtr_allocators_hosted_pages`, which gives
`pages_provider` its memory on Linux.

<!-- example: examples/gheap_refusal.cpp#program -->
```cpp
// The program: an editor whose text gets more room, or stays as it is when there is none.
template <class Heap>
struct editor {
  char* text = nullptr;
  bool make_room(std::size_t bytes) {
    void* const more = Heap::reallocate(text, bytes); // the text moves along if it has to
    if (more == nullptr)
      return false; // `text` is still good: don't assign the result to it unseen
    text = static_cast<char*>(more);
    return true;
  }
  ~editor() { Heap::deallocate(text); } // nullptr is fine
};
```

<!-- example: examples/gheap_refusal.cpp#system -->
```cpp
struct test_system {
  using mapped = vtr::alloc::mapped_provider<vtr::alloc::pages_provider,
                                             vtr::alloc::page_size_set{4096, 2 << 20}>;
  using provider = vtr::sim::faulty_provider<mapped>;
  static provider& memory() noexcept {
    static vtr::alloc::pages_provider pages;
    static mapped inner(pages);
    static vtr::sim::rng chance(1);
    static provider faulty(inner, chance);
    return faulty;
  }
  using policy = vtr::gheap::heap_policy<>;
  static policy::hardening::seed keys() noexcept { return {1, 2}; } // for a test only
};
using heap = vtr::gheap::system_heap<test_system>;
```

<!-- example: examples/gheap_refusal.cpp#test -->
```cpp
editor<heap> ed;
if (!ed.make_room(4'000))
  return 1;
std::strcpy(ed.text, "Dear reader");

test_system::memory().fail_after = 0; // from here on the system has nothing left
std::printf("room for 5 MB, no memory left: %s\n", answer(ed.make_room(5'000'000)));
std::printf("the text is still there: %s\n", ed.text);

test_system::memory().fail_after = -1;
std::printf("room for 5 MB, memory again: %s\n", answer(ed.make_room(5'000'000)));
std::printf("the text is still there: %s\n", ed.text);
```

<!-- output: examples/gheap_refusal.out -->
```text
room for 5 MB, no memory left: no
the text is still there: Dear reader
room for 5 MB, memory again: yes
the text is still there: Dear reader
```

For a leak, look at `heap::stats().store.held` at the end, when the other threads have
ended and after a `give_back()`: it is 0 when every block is back.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

Ready for programs on Linux: Python, `git` and `g++` run on it, through
`hal/linux/malloc-shim`, in that library's tests. Elsewhere you bring the memory, and
there is no setting that says "never more than this".

- `using picture = std::vector<std::byte, vtr::alloc::std_allocator<std::byte, heap>>;`
  breaks 2: when memory runs out, the container ends the program and throws nothing that
  could be caught. Wanted: the same line, and `catch (const std::bad_alloc&)`.
- `bytes >> 20, (store.held - store.returned) >> 20);` breaks 2: what the program holds
  now is a difference of two numbers, and `held` alone is too much while blocks are out.
  Wanted: `heap::stats().in_use`.
- `static provider& memory() noexcept {` breaks 3: a heap over memory of your own takes
  twenty lines, most of them the same for everyone. Wanted:
  `using heap = vtr::gheap::heap_over<my_pages, my_entropy>;`.
- "A ready-made heap anywhere but on Linux" breaks 4: a Windows program writes those lines
  first. Wanted: `vtr::gheap::general_heap` there too.
- "A limit on what the heap takes" breaks 4: a cache that grows by mistake takes what the
  machine has, unless you write a provider that refuses. Wanted: `heap::limit(512 << 20)`,
  after which `allocate` returns `nullptr`.
