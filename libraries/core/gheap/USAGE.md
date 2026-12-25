# gheap: a heap that tells you when a block was misused

A note is deleted, and the autosave still writes to it. With `malloc` the program goes on,
and next week some other note is garbage, or the program crashes in a function that did
nothing wrong. This heap stops the program with a message that says what happened, in the
program you ship and not only in a debug build, and with one thread it is still faster
than glibc's `malloc`. It takes blocks of any size and frees them in any order, from any
thread. For what a request allocates and drops together, take an arena (`vtr::arena`)
instead; for many things of one size, a pool (`vtr::pools`).

## A first program

The notebook with the bug, on the heap that comes ready-made for Linux.

<!-- example: examples/gheap_example.cpp -->
```cpp
// A notebook with a bug: a note is deleted, and the autosave still writes to it.
#include <cstdio>
#include <cstring>
#include <vtr/gheap/linux.hpp>

using heap = vtr::gheap::general_heap; // one for the whole program: there is no object to pass

int main() {
  auto* const shopping = static_cast<char*>(heap::allocate(40));
  char* const autosaved = shopping; // the autosave remembers which note it works on
  std::strcpy(shopping, "milk, coffee");

  heap::deallocate(shopping);      // the user deletes the note
  std::strcpy(autosaved, "bread"); // the bug: the autosave has not heard of it

  auto* const call = static_cast<char*>(heap::allocate(40));
  std::printf("the next note: %s\n", std::strcpy(call, "call the plumber"));
  heap::deallocate(call);
}
```

<!-- output: examples/gheap_example.out -->
```text
vtr panic: gheap: a freed block was written to (page.hpp:...)
```

The heap looked at the freed note when it was about to hand it out again, and somebody had
written there. `malloc` would have handed it out. Link `vtr::gheap-linux`. On Windows
include `<vtr/gheap/windows.hpp>` and link
[`vtr::gheap-windows`](../../../hal/windows/gheap-windows/USAGE.md); the rest is the same.

`heap` has only static functions, so any part of the program uses the same one. In place
of `new` and `delete`, with `heap h;` there are `vtr::alloc::create<contact>(h, "Ann")`,
which returns `nullptr` when there is no memory, and `vtr::alloc::destroy(h, ann)`. A
standard container takes an adapter from `<vtr/allocators/std_adapter.hpp>`:
`std::vector<int, vtr::alloc::std_allocator<int, heap>>`.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Decide whether it is the right one

Nanoseconds for one allocation and its free, on an AMD Ryzen 9 5950X with Clang 20, the
checks on. The last rows are memory, for 1,024 MiB of blocks of mixed sizes.
[`gheap-linux`'s README](../../../hal/linux/gheap-linux/README.md#beside-other-allocators)
has the whole table and how it was measured.

| | this heap | glibc's malloc | mimalloc | tcmalloc |
|---|---|---|---|---|
| 64 bytes, one thread | 5.6 | 8.8 | 4.3 | 4.3 |
| 4 KiB, one thread | 17.3 | 778.9 | 18.8 | 6.1 |
| 100 KiB, one thread | 80.0 | 1948.9 | 44.1 | 6.6 |
| sizes mixed, one thread | 9.1 | 19.5 | 6.7 | 6.7 |
| four threads freeing each other's blocks | 66.4 | 66.0 | 62.1 | 17.9 |
| MiB resident with all blocks out | 1200 | 1136 | 1147 | 1142 |
| with a tenth left, after asking for the rest back | 930 | 838 | 1147 | 718 |
| with none left, 1.5 s later, without asking | 9 | 838 | 904 | 718 |

**glibc's column is without a setting that you can make yourself.** With
`GLIBC_TUNABLES=glibc.malloc.hugetlb=1` in the environment of the program (glibc 2.35 or
later), 4 KiB took `malloc` 19 ns, about as long as this heap. 100 KiB still took some
2,000. We have not measured the other rows with it.

- **Take this heap** where a mistake with memory must not go unnoticed, for things whose
  size or lifetime you cannot foresee: documents, what a user opens, what a plug-in asks
  for.
- **Take tcmalloc** where speed is all that counts: it is the fastest in every row of
  times, or as fast as the fastest.
- **Stay with `malloc`** when it is fast enough, and when most of your blocks go and some
  stay.
- To put this heap under a whole program's `malloc` without changing the program, there is
  `hal/linux/malloc-shim`.

An interrupt handler cannot use it.

When most blocks go and some stay, this heap keeps more memory than `malloc` does. Here is
a photo viewer that throws out nine pictures of ten, each a `std::vector` on this heap.
The memory it prints is `heap::footprint()`: the bytes that the heap has from the system
at this moment, for all threads, with its own tables.

<!-- example: examples/gheap_cache.cpp#cache -->
```cpp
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
```

<!-- output: examples/gheap_cache.out -->
```text
a long evening:       2000 pictures, 290 MiB, in 344 MiB of memory
nine of ten gone:      200 pictures,  29 MiB, in 127 MiB of memory
given back:            200 pictures,  29 MiB, in  50 MiB of memory
the viewer closes:       0 pictures,   0 MiB, in   0 MiB of memory
```

The same program with `std::allocator`, seen from outside (MiB resident, same machine):

| | full | nine of ten gone | given back |
|---|---|---|---|
| this heap | 347 | 129, by itself | 54, by `give_back()` |
| glibc's malloc | 296 | 83, by itself | 34, by `malloc_trim(0)` |

glibc gives a large block memory of its own, which goes back when it is freed: at first
one from 128 KiB up, and as such blocks are freed it moves that line. This heap packs
blocks into pieces of 2 MiB. A piece that is wholly free goes back by itself, about a
second later, as the program goes on allocating. Of a piece with blocks left, the pages of
64 KiB on which every block is freed can go back too. Each thread keeps as many of those
as it has in use, or 8 MiB if that is more, for its next allocations, and sends back the
rest as it frees. `give_back()` returns them all.

To keep a cache under a number of MiB, look at `footprint()` after an insertion. When it
is over, throw out a tenth of the cache, not one picture, and call `give_back()` once:
what is thrown out one by one leaves holes, and few whole pages. The heap can also give
back sooner all the time, above a number that you set
([`gheap-linux`](../../../hal/linux/gheap-linux/USAGE.md)); it refuses nothing by it.

**Small blocks that stay cost more,** since one of them keeps its whole page. When one in
a hundred of 200,000 blocks of 100 to 2,000 bytes stays, 2 MiB of the 228, this heap keeps
198 MiB, and 103 after `give_back()`; glibc keeps 15 after `malloc_trim(0)`.
[`gheap-linux`'s guide](../../../hal/linux/gheap-linux/USAGE.md#what-malloc-does) has the
program.

A program that empties and fills its cache again and again would pay for each page twice,
so the heap learns to keep what is soon wanted again. The first rounds cost time all the
same: twenty of them took a fifth to a quarter longer than with a heap that keeps
everything, two hundred a twelfth. And the heap acts only when you call it: a program that
has gone idle keeps what it has until the next `collect()` or `give_back()`.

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
give back; one that is blocked elsewhere for long should do it before it blocks. When a
thread has ended, any other thread's `give_back()` does it for its heap, until a new
thread takes that heap over as its own.

`give_back()` goes through all of a thread's heap. For a thread that is idle now and then
there is `heap::collect()`, a small step at a time: it takes back what others have freed,
and returns at most two of the 2 MiB pieces that have been wholly free for a second. Call
it each time the thread is idle, and go by its answer. `vtr::gheap::more::now` asks for
another call as soon as there is time, and does not come for ever. After `more::later` the
thread can sleep, but not for longer than a second, since something free is waiting out
its delay. After `more::none` it can sleep until there is work: nothing more will go back
until somebody allocates or frees.

## Give it memory of your own

Without an operating system you say what the heap is made of: where memory comes from, and
where the random key for the checks does. `heap_over`, from `<vtr/gheap/heap_over.hpp>`,
makes a heap of the two. The simplest memory is an array, through `pages_in` from
`<vtr/gheap/pages_in.hpp>`:

<!-- example: examples/gheap_system.cpp#heap -->
```cpp
// The memory that the heap may use, and where its key comes from. On a board that is its
// random number generator; here it is Linux's.
alignas(2 << 20) std::byte memory[400 << 20];
using heap = vtr::gheap::heap_over<vtr::gheap::pages_in<memory>, vtr::random::system_source>;
```

`heap` is then used as above. Here is the photo viewer's cache on it:

<!-- output: examples/gheap_system.out -->
```text
2,000 pictures:    344 MiB
nine of ten gone:  322 MiB
all gone:            0 MiB
```

**It keeps 322 of 344 MiB, where the ready heap kept 127.** A piece of 2 MiB goes back to
the array only when every block in it is freed, since there is nobody to hand out single
pages. The next pictures use what is free.

To choose the array's size, count in pieces of 2 MiB, one of them for the heap's own
tables. Smaller blocks share them; a block of about 1 MiB or more takes one or several
pieces whole, so 16 blocks of 1.1 MiB need 34 MiB. `footprint()` does not count what such
a block leaves unused. Write `alignas(2 << 20)`: without it up to 2 MiB are lost at the
array's ends, and an array that has no two whole pieces left ends the program at its first
allocation.

If something hands out memory already, write a type for it. The heap makes one object of
that type itself, once, so what the type needs to know is static:

- `std::expected<std::span<std::byte>, vtr::alloc::alloc_error> allocate(std::size_t bytes,
  std::size_t align) noexcept`;
- `void deallocate(std::span<std::byte> memory, std::size_t align) noexcept`;
- `static constexpr std::size_t page_size() noexcept`, and no constructor or destructor
  that has work to do.

It must join neighbours that come back, or the heap is refused memory that is free. (Our
own `alloc::span_provider` joins none.) Where single pages can go back while the ones
beside them stay, there are three functions more, and the type is a `paging_provider`
([`paging.hpp`](../allocators/include/vtr/allocators/paging.hpp)).

The key's source has `bool fill(std::span<std::byte>)`, false when it has nothing, which
ends the program ([`random`](../random/USAGE.md)). Take real entropy: with a key that is
always the same, somebody who can write to a freed block can forge what the checks look
for.

Where there is an operating system, stay with the ready heap. A `heap_over` works there
too, but it does not know three things that the ready one does. When the program forks
while another thread allocates, the child may wait for ever at its first allocation. A
thread that waits for the heap's lock spins, and does not let the one that holds it run.
And free memory does not wait a second for its next use before it goes back.

Link `vtr::gheap`. On a board with several processors, build with `VTR_ALLOC_MAX_CPUS` set
to how many: each then has a heap, and `vtr_cpu_index()`, which the board provides, says
which one is asking. Without it the heap is for one processor, and has no locks and no
atomic instructions. An image with a heap over vtr's pages makes 50,000 allocations of up
to 4 MiB on x86-64 and on Arm, checks the bytes of each, and says:

<!-- expected: ../../../platforms/x86_64-uefi/CMakeLists.txt#gheap_qemu -->
```text
gheap demo ok
```

## When it goes wrong

**The program made a mistake.** These are the common ones, and what each heap says before
it ends the program:

<!-- example: examples/gheap_misuse.cpp#mistakes -->
```cpp
if (mistake == "freed twice") {
  Heap::deallocate(text);
  Heap::deallocate(text);
} else if (mistake == "freed in the middle") {
  Heap::deallocate(text + 16);
} else if (mistake == "written to after its free") {
  Heap::deallocate(text);
  std::strcpy(text, "too late");
  static_cast<void>(Heap::allocate(100)); // gets the same block
} else if (mistake == "the same, 50 bytes in") {
  Heap::deallocate(text);
  std::strcpy(text + 50, "too late");
  static_cast<void>(Heap::allocate(100));
} else if (mistake == "written past its end") {
  std::strcpy(text + 126, "too long");
}
```

<!-- output: examples/gheap_misuse.out -->
```text
                            this heap                      malloc of glibc 2.39
freed twice                 double free                    double free
freed in the middle         not the start of a block       invalid pointer
written to after its free   a freed block was written to   nothing noticed
the same, 50 bytes in       nothing noticed                nothing noticed
written past its end        nothing noticed                nothing noticed
```

glibc (2.39 here) finds the wrong frees too. What it does not find is the write, and that
is the one that is hard to track down. This heap sees one in a freed block's first 16
bytes, where a stale object's first members are, and sees it when the block is handed out
again, so never if it is not. It does not see one further in, in a freed block of more
than 1 MiB, or past the end of a block, nor a second free that comes when the block
already has a new owner. These are checks for bugs, and no wall against an attacker. To
look for the rest, run your tests under AddressSanitizer with the default `malloc`.

**There is no memory.** `allocate` and `reallocate` return `nullptr`, and a block that
could not grow stays as it was. A container on `std_allocator` throws `std::bad_alloc`, as
the standard's do. But Linux usually promises more memory than it has, and then ends a
program that uses it: you may never see either. Decide how much to keep where you know
what it is for: how many pictures the cache holds, how many documents are open.
`vtr::alloc::limited` ([allocators](../allocators/USAGE.md#give-strangers-a-limit)) puts a
limit on what strangers send.

## Testing your program

Give the code under test its heap as a template parameter, and it runs on any. What is
still held at the end is a leak:

<!-- example: examples/gheap_note_test.cpp#program -->
```cpp
// The code under test: a note that grows as the user types.
template <class Heap>
struct note {
  char* text = nullptr;
  std::size_t length = 0;

  bool type(const char* more) {
    const std::size_t added = std::strlen(more);
    void* const room = Heap::reallocate(text, length + added + 1); // moves the text if it must
    if (room == nullptr)
      return false; // `text` is still good, so don't write `text = reallocate(text, ...)`
    text = static_cast<char*>(room);
    std::memcpy(text + length, more, added + 1);
    length += added;
    return true;
  }
  ~note() { Heap::deallocate(text); } // nullptr is fine
};
```

<!-- example: examples/gheap_note_test.cpp#test -->
```cpp
using heap = vtr::gheap::general_heap;
{
  note<heap> diary;
  for (int day = 0; day < 1000; ++day)
    if (!diary.type("dear diary\n"))
      return 1;
  std::printf("a thousand days: %zu characters\n", std::strlen(diary.text));
}
heap::give_back();
std::printf("not freed: %zu bytes\n", heap::stats().store.held);
```

<!-- output: examples/gheap_note_test.out -->
```text
a thousand days: 11000 characters
not freed: 0 bytes
no memory left: refused, and the text is whole
```

`held` is 0 when every block is back, the other threads have ended and `give_back()` was
called. Otherwise something leaks, but the number does not say how much: one lost note
holds a whole piece of 2 MiB. AddressSanitizer's leak check names the line, with the
default `malloc`. The last line is the same note on a heap that refuses:
[`gheap_note_test.cpp`](examples/gheap_note_test.cpp) shows how to make one, with
`vtr::simulation`.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

Ready for programs on Linux and Windows: on Linux, Python, `git` and `g++` run on it,
through `hal/linux/malloc-shim`, in that library's tests. Elsewhere you bring the memory,
in a line.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- "Small blocks that stay cost more" breaks 4: 2 MiB of blocks can keep 198. Wanted: a
  bound that sees the bytes in use, and not only the pages, and a `give_back()` that also
  returns the 4 KiB pages on which nothing is left.
