# allocators: put each thing in the memory it belongs in

A small board has 32 KiB of memory that is always fast, and some megabytes that are not.
The sounds that a drum machine plays now belong in the first, and there is no room for all
of them. In C++ the container does not choose: `std::vector` asks its allocator, and the
allocator that you get by default asks `malloc`. With `vtr::allocators` a place for memory
is a small type of your own, two functions, and containers, coroutines and vtr's own
libraries take it. It also brings the places that programs need most: a pool for what
comes and goes, a heap in a block of your own, and pages.

## A first program

Each sound goes to the fast memory while there is room, and to ordinary memory after that.

<!-- example: examples/allocators_example.cpp -->
```cpp
// A drum machine on a small board. Sounds in the board's 32 KiB of fast memory play without
// a hitch, so each goes there while there is room, and to ordinary memory after that.
#include <cstddef>
#include <cstdio>
#include <vector>
#include <vtr/allocators/heap.hpp>
#include <vtr/allocators/std_adapter.hpp>

alignas(16) std::byte fast_memory[32 * 1024]; // on the board, placed there by the linker
vtr::alloc::free_list_heap fast_heap(fast_memory);

bool is_fast(const void* p) { return p >= fast_memory && p < fast_memory + sizeof fast_memory; }

struct fast_first {
  static void* allocate(std::size_t bytes, std::size_t align) noexcept {
    if (align <= 16)
      if (void* block = fast_heap.allocate(bytes, 16))
        return block;
    return vtr::alloc::default_pool::allocate(bytes, align);
  }
  static void deallocate(void* block, std::size_t bytes, std::size_t align) noexcept {
    if (is_fast(block))
      fast_heap.deallocate(block);
    else
      vtr::alloc::default_pool::deallocate(block, bytes, align);
  }
};

using sound = std::vector<float, vtr::alloc::std_allocator<float, fast_first>>;

void show(const char* name, const sound& s) {
  std::printf("%-6s %5zu samples, %s\n", name, s.size(), is_fast(s.data()) ? "fast" : "ordinary");
}

int main() {
  sound kick(4'000), snare(3'000), cymbal(6'000);
  show("kick", kick);
  show("snare", snare);
  show("cymbal", cymbal);

  kick = sound(); // no longer played
  const sound hat(2'000);
  show("hat", hat);

  const auto room = fast_heap.stats();
  std::printf("%zu of %zu bytes of fast memory in use\n", room.used, room.capacity);
}
```

<!-- output: examples/allocators_example.out -->
```text
kick    4000 samples, fast
snare   3000 samples, fast
cymbal  6000 samples, ordinary
hat     2000 samples, fast
20064 of 32768 bytes of fast memory in use
```

`fast_first` is the whole allocator. Its functions are `noexcept`, `allocate` returns
`nullptr` when it has nothing, and `deallocate` is told the size and the alignment that
were asked for. `std_allocator` makes it one that every standard container takes. The
functions are static and the type holds nothing, so all sounds share one fast memory and
the vectors stay as small as they were. An allocator that is an object works too, as in
the test below; a container then takes `allocator_ref` of it, a pointer.

`free_list_heap` turns a block of memory into a heap for one thread. It adds 32 bytes to
each block and aligns to 16, and ends the program when the memory you give it is smaller
than 64 bytes, counted between multiples of 16. Link `vtr::allocators`; a program that is
not built with this repository's CMake also needs `vtr_allocators_hosted_pages`, which
gets the pages from Linux.

The standard has another way, `std::pmr`: a container there keeps a pointer to a
`memory_resource`, and each call is a virtual one. Take that if the choice is made while
the program runs. Here the choice is part of the type, and it works without an operating
system too.

## Let a class of yours take its memory from anywhere

A class that makes its own nodes takes the allocator as a parameter:

<!-- example: examples/playlist.hpp#playlist -->
```cpp
template <vtr::alloc::allocator Memory = vtr::alloc::default_pool>
class playlist {
public:
  explicit playlist(Memory& memory) : memory_(memory) {}
  playlist(const playlist&) = delete;
  ~playlist() {
    while (song* first = first_) {
      first_ = first->next;
      vtr::alloc::destroy(memory_, first);
    }
  }

  // False when there is no memory for it; the playlist is then as it was.
  bool add(const char* title) {
    song* added = vtr::alloc::create<song>(memory_, title);
    if (!added)
      return false;
    *end_ = added;
    end_ = &added->next;
    return true;
  }
  void show() const {
    for (const song* s = first_; s; s = s->next)
      std::printf("  %s\n", s->title);
  }

private:
  struct song {
    const char* title;
    song* next = nullptr;
    explicit song(const char* t) : title(t) {}
  };
  Memory& memory_;
  song* first_ = nullptr;
  song** end_ = &first_;
};
```

`create` gets the memory for one object and constructs it there with the arguments that
follow, and `destroy` undoes both. They and the concept `allocator` come with
`<vtr/allocators/allocator.hpp>`. `create` returns `nullptr` when there is no memory, so
the class can say no and stay as it was. It is `noexcept`: a constructor that throws ends
the program. The playlist keeps a reference to its allocator, which must live longer, and
so must the titles, which it does not copy. It can take its memory from the pool, or from
the stack:

<!-- example: examples/allocators_playlist.cpp#use -->
```cpp
vtr::alloc::default_pool pool;
playlist evening(pool);
evening.add("Blue in Green");
evening.add("Naima");
std::puts("from the pool:");
evening.show();

std::byte room[1024];
std::pmr::monotonic_buffer_resource buffer(room, sizeof room);
vtr::alloc::from_pmr on_the_stack(&buffer);
playlist encore(on_the_stack);
encore.add("So What");
std::puts("on the stack:");
encore.show();
```

<!-- output: examples/allocators_playlist.out -->
```text
from the pool:
  Blue in Green
  Naima
on the stack:
  So What
```

Every `default_pool` object is the same pool. `from_pmr`, from
`<vtr/allocators/std_adapter.hpp>`, makes an allocator of any `std::pmr` resource, and
`memory_resource_adapter` goes the other way. This `buffer` asks `new` for more when
`room` is full.

## Give what comes and goes a pool

A print server's jobs arrive and leave all day. Their list needs one more word to come
from the pool, `default_pool`, which keeps the blocks that come back and hands them out
again:

<!-- example: examples/allocators_jobs.cpp -->
```cpp
// The jobs of a print server come and go all day, and any one can be cancelled. Their list
// takes its memory from the pool, which counts what it does.
#include <cstdio>
#include <list>
#include <vtr/allocators/std_adapter.hpp>

struct job {
  int number;
  char title[40];
};
using job_list = std::list<job, vtr::alloc::std_allocator<job>>;

void report(const char* when) {
  const auto pool = vtr::alloc::default_pool::stats();
  std::printf("%-9s %4llu jobs taken in, %3llu blocks of new memory\n", when,
              static_cast<unsigned long long>(pool.allocations),
              static_cast<unsigned long long>(pool.carved));
}

int main() {
  job_list waiting;
  int number = 0;
  while (number < 50)
    waiting.push_back({++number, "a letter"});
  report("morning");

  for (int hour = 0; hour < 8; ++hour)
    for (int i = 0; i < 100; ++i) {
      waiting.pop_front(); // printed
      waiting.push_back({++number, "a report"});
    }
  report("evening");
}
```

<!-- output: examples/allocators_jobs.out -->
```text
morning     50 jobs taken in,  50 blocks of new memory
evening    850 jobs taken in,  50 blocks of new memory
```

`stats()` counts for the thread that asks. Blocks of more than 32 KiB come from the pages
and are counted apart, in `large`. `carved` counts the blocks that had to be cut from new
memory: a test that compares it before and after shows that a program at work needs no
more. One that compares `allocations` finds the line that began to allocate.

A block may be freed on another thread.

### Which memory for what

What dies together goes in an arena, what is one size and used again and again in a pool,
and the rest in a heap. If you have not measured, the heap that you have is a good answer:
`malloc`.

| Take | For |
|---|---|
| `malloc`, through `std::allocator` | everything that you have no reason to move |
| `vtr::gheap` | the same, where a misused block must be noticed, or where there is no `malloc` |
| `default_pool` | small blocks that come and go; also what coroutines use |
| `vtr::alloc::arena`, of `vtr::arena` | all that one request needs, freed together. It has no `deallocate`, so containers do not take it |
| `vtr::object_pool`, of `vtr::pools` | objects of one type that are used again at once, or counted. When any of many goes next, it takes [up to twice as long as `new`](../pools/USAGE.md#lend-out-objects) for objects of up to 200 bytes |
| `single_instance_pool` | a coroutine called in a loop: one block, used again each time. A second block while the first is in use is the same memory, and nothing notices |
| `pages` | 4 KiB and more, on page boundaries; the size is rounded up to 1, 2, 4, 8 ... pages |
| `free_list_heap` | a block of memory of your own, for one thread |

The pool wins on what comes and goes, and is close to `malloc` on what is freed at once.
[`allocators_speed`](examples/allocators_speed.cpp) runs a queue, a million times one out
and one in, and a map, 100,000 random numbers put in and all freed at the end (Ryzen 9
5950X, Clang 20 with optimization, load 1.2):

| | pool | glibc's malloc |
|---|---|---|
| the queue | 5.3 ms | 12.5 ms |
| the map | 14 ms | 16 ms |

For a coroutine's frame the three heaps are close: 10.4 ns with the pool, 10.1 with
`malloc` and 9.3 with `gheap` on the same machine
([gheap-linux](../../../hal/linux/gheap-linux/README.md#beside-other-allocators)). An
allocation from the arena is about 12 instructions, and freeing is none
([arena](../arena/README.md#benchmarks), Clang 20).

**The pool gives memory back while you free, a little at a time.** It does so in pieces of
256 KiB, and what one `deallocate` does for it has a limit, however much you free and in
whatever order. A map of 1,600,000 random numbers takes 0.09 seconds to destroy, and 0.13
with `malloc` (GCC 14 with optimization, a machine at work). When all blocks are
back the pool keeps seven pieces at most, so 1.75 MiB for each thread.

**One block keeps its whole piece.** The 256 KiB go back only when every block in them
has. Of 100,000 blocks of 64 bytes, 25 that stayed, one in each, kept all 6 MiB.

## When it goes wrong

- **There is no memory.** `allocate` and `create` return `nullptr`. A standard container
  cannot take that for an answer, so `std_allocator` ends the program:
  `vtr panic: std_allocator: out of memory`. An allocator for containers should therefore
  have somewhere else to go, as `fast_first` has. `from_pmr` does not return `nullptr`
  either: when its resource throws `std::bad_alloc`, the program ends. So a stranger
  who sends a length ends your program if you pass it to `resize` unchecked, where
  `std::allocator` would throw.
- **A type is refused with "constraints not satisfied".** Your two functions are not
  `noexcept`, or cannot be called with a size and an alignment. The concept is
  `vtr::alloc::allocator`, and `static_assert(vtr::alloc::allocator<fast_first>);` checks
  it where you wrote it.
- **A block goes back twice, or with another size.** The pool does not notice, and two
  owners later get the same memory. AddressSanitizer finds it only for blocks of more than
  32 KiB. `std_allocator` and `create` pass the right size for you, so use them where you
  can, and `vtr::gheap` where a mistake must be noticed. `free_list_heap` ends the program
  at a second free, with `free_list_heap: invalid or double free`, unless the block has
  been handed out again in between.
- **An interrupt handler allocates.** None of these can be used there.

An `align` of 0 means that the caller has no wish. The pool then aligns by the size, up to
64 bytes, so that a small block does not lie across two cache lines. `free_list_heap` does
not know this wish and returns `nullptr`; ask it for 16, as `fast_first` does.

## Testing your program

Does the class give back all that it takes? Write the allocator that counts:

<!-- example: examples/allocators_playlist_test.cpp#counting -->
```cpp
// The pool, with a count of the blocks that are out, and an end to them if a test wants one.
struct counting_memory {
  int out = 0, most = 1'000'000;

  void* allocate(std::size_t bytes, std::size_t align) noexcept {
    if (out == most)
      return nullptr;
    void* block = vtr::alloc::default_pool::allocate(bytes, align);
    out += block != nullptr;
    return block;
  }
  void deallocate(void* block, std::size_t bytes, std::size_t align) noexcept {
    --out;
    vtr::alloc::default_pool::deallocate(block, bytes, align);
  }
};
```

<!-- example: examples/allocators_playlist_test.cpp#cases -->
```cpp
counting_memory memory;
{
  playlist evening(memory);
  for (const char* title : {"Blue in Green", "So What", "Naima"})
    evening.add(title);
  std::printf("three songs: %d blocks out\n", memory.out);
}
std::printf("the playlist is gone: %d out\n", memory.out);

memory.most = 2;
playlist small(memory);
for (const char* title : {"Blue in Green", "So What", "Naima"})
  std::printf("%s: %s\n", title, small.add(title) ? "added" : "no memory");
small.show();
```

<!-- output: examples/allocators_playlist_test.out -->
```text
three songs: 3 blocks out
the playlist is gone: 0 out
Blue in Green: added
So What: added
Naima: no memory
  Blue in Green
  So What
a vector of 3: 1 out
```

The end of memory is then a number that the test sets. Count your blocks even if you test
with AddressSanitizer: it reports no block that the pool handed out and never got back.

This allocator is an object, so a container gets a reference to it, which makes the
container one pointer larger:

<!-- example: examples/allocators_playlist_test.cpp#container -->
```cpp
counting_memory another;
using counted = vtr::alloc::std_allocator<int, vtr::alloc::allocator_ref<counting_memory>>;
const std::vector<int, counted> stars({5, 4, 5}, counted(another));
std::printf("a vector of %zu: %d out\n", stars.size(), another.out);
```

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

Most of vtr that needs memory gets it through here, on Linux and on boards without an
operating system. A place of your own is easy to write. It should often not be needed:
the heap in a block, the second choice and the counter are things that a library should
have ready.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `if (void* block = fast_heap.allocate(bytes, 16))` breaks 3: `free_list_heap` frees
  without a size, so it is no allocator of this family and needs a type around it. Wanted:
  `vtr::alloc::std_allocator<float, vtr::alloc::allocator_ref<free_list_heap>>`.
- `bool is_fast(const void* p) {` breaks 4: a heap cannot say whether a block is its own,
  and there is nothing for "here first, then there". Wanted:
  `vtr::alloc::first_of<fast, default_pool>`.
- `using job_list = std::list<job, vtr::alloc::std_allocator<job>>;` breaks 2: when memory
  runs out the program ends, where every other allocator of a standard container throws
  `std::bad_alloc`. Wanted: the same line, and the exception.
- `vtr::alloc::from_pmr on_the_stack(&buffer);` breaks 2: a resource that has no more
  throws, and that ends the program inside a `noexcept` function. Wanted: `nullptr`, as
  from every other allocator here.
- `struct counting_memory {` breaks 4: each test writes this again. Wanted:
  `vtr::alloc::testing::counting<> memory;`, with the refusals.
- "links the page source besides `vtr::allocators`" breaks 1: without that second target
  the linker asks for `take_system_chunks`, which does not say what is missing. Wanted:
  `vtr::allocators` brings it.
- Held by the release check: `tests/family_test.cpp`.
