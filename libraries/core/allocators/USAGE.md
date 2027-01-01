# allocators: choose where a container takes its memory

A small board has 32 KiB of memory that is always fast, and some megabytes that are not.
The sounds that a drum machine plays now belong in the first, and there is no room for all
of them. In C++ the container does not choose: `std::vector` asks its allocator, and the
allocator that you get by default asks `malloc`. `vtr::allocators` has the places that
programs need most: a heap in a block of your own, a pool for what comes and goes, and
pages. They combine in a line, a place of your own is a type with two functions, and
containers, coroutines and vtr's own libraries take them all.

## A first program

Each sound goes to the fast memory while there is room, and to ordinary memory after that.

<!-- example: examples/allocators_example.cpp -->
```cpp
// A drum machine on a small board: each sound goes to the fast memory while there is room.
#include <cstdio>
#include <vector>
#include <vtr/allocators/first_of.hpp>
#include <vtr/allocators/heap.hpp>
#include <vtr/allocators/std_adapter.hpp>

namespace alloc = vtr::alloc;

std::byte fast_memory[32 * 1024]; // on the board, placed there by the linker
alloc::free_list_heap fast_heap(fast_memory);

using fast_first = alloc::first_of<alloc::global<fast_heap>, alloc::default_pool>;
using sound = std::vector<float, alloc::std_allocator<float, fast_first>>;

int main() {
  const sound kick(4'000), snare(3'000), cymbal(6'000);
  for (const sound* s : {&kick, &snare, &cymbal})
    std::printf("%zu samples: %s\n", s->size(), fast_heap.owns(s->data()) ? "fast" : "ordinary");
}
```

<!-- output: examples/allocators_example.out -->
```text
4000 samples: fast
3000 samples: fast
6000 samples: ordinary
```

`free_list_heap` turns a block of memory into a heap for one thread. `global` makes that
heap, a global variable, an allocator that the type names, so the vectors stay as small as
they were. `first_of` asks it first, and `default_pool` when it has no room.
`std_allocator` makes the pair one that every standard container takes. When a sound goes
away, its memory goes back to the place it came from, and the next sound may use it.

`owns` says which place served a block. `first_of` asks it at each free too: two
comparisons. The heap adds 32 bytes to each block and looks through its free blocks in
turn, so it is for tens of blocks, not for thousands. `fast_heap.stats()` says how much is
used. Define the heap above whatever uses it, in the same source file: a static container
elsewhere may ask it before it exists. Link `vtr::allocators`.

The standard has another way, `std::pmr`: a container there keeps a pointer to a
`memory_resource`, and each call is a virtual one. Take that if the choice is made while
the program runs. Here the choice is part of the type, and it works without an operating
system too.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Give strangers a limit

A server lets anyone send measurements, and each says first how many will come. All of
them together may have 64 KiB, and no more, whatever they say:

<!-- example: examples/allocators_upload.cpp#budget -->
```cpp
namespace alloc = vtr::alloc;

constinit alloc::limited<> upload_memory(64 * 1024); // of the pool
using upload =
    std::vector<std::uint32_t, alloc::std_allocator<std::uint32_t, alloc::global<upload_memory>>>;

// `count` is what the stranger says that he will send.
const char* begin(upload& measurements, std::size_t count) {
  try {
    measurements.resize(count);
    return "200 go on";
  } catch (const vtr::out_of_space&) { // above the limit
  } catch (const std::length_error&) { // more than a vector can ever hold
  }
  return "413 too large";
}

int main() {
  upload anna, mallory, ben;
  std::printf("anna, 5,000:              %s\n", begin(anna, 5'000));
  std::printf("mallory, 4,000,000,000:   %s\n", begin(mallory, 4'000'000'000));
  std::printf("ben, 10,000:              %s\n", begin(ben, 10'000));
  std::printf("left: %zu bytes\n", upload_memory.left());
}
```

<!-- output: examples/allocators_upload.out -->
```text
anna, 5,000:              200 go on
mallory, 4,000,000,000:   413 too large
ben, 10,000:              200 go on
left: 5536 bytes
```

`limited`, from `<vtr/allocators/limited.hpp>`, takes from the pool until 64 KiB are out,
on however many threads. Then it refuses: the container throws `vtr::out_of_space` and
stays as it was. For a count that no vector can hold the vector itself throws
`std::length_error` first, so catch both, where you can answer the stranger: from a
function that is `noexcept` they end the program. A limit is the only thing here that
refuses. When the computer has no memory left, the program ends
([below](#when-it-goes-wrong)).

Two things about counting. A vector that grows by `push_back` holds its old block until it
has the new one, so it is refused well before the limit: ask for the size at once, as here.
And the limit is on this container's own blocks. In a vector of `std::string` each text
goes to `malloc`, uncounted, unless the string has the allocator too.

A limit for each visitor beside the one for all is `limited` over the first,
`alloc::limited<alloc::global<upload_memory>> hers(16 * 1024);`. That is an object, so her
containers take `allocator_ref` of it, as in [the test below](#testing-your-program). It
has to outlive them. When one container is assigned to another, the other takes over its
allocator, and so its limit, too.

An allocator of your own is two functions, `void* allocate(std::size_t bytes, std::size_t
align)` and `void deallocate(void* block, std::size_t bytes, std::size_t align)`, which is
told what was asked for. Both are `noexcept`. `allocate` always returns a block: when it
has none it calls `vtr::out_of_memory("my memory", bytes)`, from
`<vtr/core/out_of_memory.hpp>`, which ends the program. One that may say no, by a limit,
returns `nullptr` and has the line `static constexpr bool can_refuse = true;`. Everything
on this page takes both kinds.

## Let a class of yours take its memory from anywhere

A class that makes its own nodes takes the allocator as a parameter:

<!-- example: examples/playlist.hpp#playlist -->
```cpp
template <vtr::alloc::allocator Memory = vtr::alloc::default_pool>
class playlist {
  static_assert(!vtr::alloc::can_refuse<Memory>, "a playlist has no answer for a full limit");

public:
  explicit playlist(Memory& memory) : memory_(memory) {}
  playlist(const playlist&) = delete;
  ~playlist() {
    while (song* first = first_) {
      first_ = first->next;
      vtr::alloc::destroy(memory_, first);
    }
  }

  void add(const char* title) {
    song* added = vtr::alloc::create<song>(memory_, title);
    *end_ = added;
    end_ = &added->next;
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
`<vtr/allocators/allocator.hpp>`. `create` returns `nullptr` only when the allocator has a
limit and it is reached; this class has no answer to that, so its first line lets no such
allocator in. `create` is `noexcept`: a constructor that throws ends the program. The
playlist keeps a reference to its allocator, which must live longer, and so must the
titles, which it does not copy. It can take its memory from the pool, or from the stack:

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

`stats()` counts for the thread that asks. Blocks of more than 32 KiB, or aligned to more
than 64 bytes, come from the pages, at least one each, and are counted apart, in `large`,
once the thread has taken a small block too. `carved` counts the blocks that had to be cut from new
memory: a test that compares it before and after shows that a program at work needs no
more. One that compares `allocations` finds the line that began to allocate. Compare, and
do not expect a number: with Microsoft's library each count here is one more, since its
`std::list` takes a block even when it is empty.

A block of the pool may be freed on another thread. One of a `free_list_heap` may not.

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
| `vtr::object_pool`, of `vtr::pools` | objects of one type that are used again at once, or counted. When any of many goes next, it takes [up to twice as long as `new`](../pools/USAGE.md#lend-out-objects) for objects of up to 200 bytes. In a queue that outgrows the processor's cache it is slower than `new` too |
| `single_instance_pool` | a coroutine called in a loop: one block, used again each time. A second block while the first is in use is the same memory, or frees it when it is larger, and nothing notices (`<vtr/allocators/single_instance.hpp>`) |
| `pages`, in `<vtr/allocators/pages.hpp>` | 4 KiB and more, on page boundaries; the size is rounded up to 1, 2, 4, 8 ... pages |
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

- **There is no memory.** The program ends, with a line that names what had none and how
  much it was asked for: `out of memory: page heap, 2097152 bytes`. That is so for
  `allocate`, for `create`, for a container on `std_allocator`, and for `from_pmr` when
  its resource throws, with and without an operating system. Linux usually promises more
  memory than it has, and then ends the program itself, without this line. What a stranger
  can make large gets a limit.
- **There is no memory for `new`,** or for a container of the standard library on its own
  allocator. C++ throws `std::bad_alloc`, which some `catch` may hide. Include
  `vtr/allocators/new_or_crash.hpp` in the one file that has your `main`, and the program
  ends there too, with `out of memory: operator new` and the bytes.
- **A type is refused with "constraints not satisfied".** Your two functions are not
  `noexcept`, or cannot be called with a size and an alignment. The concept is
  `vtr::alloc::allocator`, and `static_assert(vtr::alloc::allocator<my_memory>);` checks it
  where you wrote it. `first_of` asks more of the one it tries first: a third function,
  `bool owns(const void* block) const noexcept`. The pool has none, so it comes last.
- **An allocator that is an object was copied.** `std_allocator<int, my_memory>` holds a
  copy of it, with a limit or a count of its own. `std_allocator<int,
  allocator_ref<my_memory>>` holds a reference. Those of this library that count refuse to
  be copied.
- **The memory is too small for a heap.** `free_list_heap` ends the program when you give
  it less than 64 bytes, counted between multiples of 16. It also comes to pieces: after
  many blocks of mixed sizes a large one may find no room, though enough bytes are free.
- **A block goes back twice, or with another size.** The pool does not notice, and two
  owners later get the same memory. Test with AddressSanitizer: it reports the second
  time, and any use of a block that went back, unless the block has been handed out again
  in between. It does not see a wrong size. `std_allocator` and `create` pass the right
  size for you, so use them where you can, and `vtr::gheap` where a mistake must be
  noticed. `free_list_heap` ends the program at a second free, with
  `free_list_heap: invalid or double free`, unless the block has been handed out again in
  between.
- **An interrupt handler allocates.** None of these can be used there.

An `align` of 0 means that the caller has no wish. The pool and the heap then align by the
size, up to 64 bytes, so that a small block does not lie across two cache lines.

## Testing your program

Does the class give back all that it takes? `counting`, from
`<vtr/allocators/testing/counting.hpp>`, is the pool with a count:

<!-- example: examples/allocators_playlist_test.cpp#cases -->
```cpp
vtr::alloc::testing::counting<> memory;
{
  playlist evening(memory);
  for (const char* title : {"Blue in Green", "So What", "Naima"})
    evening.add(title);
  std::printf("three songs: %zu blocks out\n", memory.out());
}
std::printf("the playlist is gone: %zu out\n", memory.out());
```

<!-- output: examples/allocators_playlist_test.out -->
```text
three songs: 3 blocks out
the playlist is gone: 0 out
the stars: 40 bytes out
```

`taken()` and `bytes_out()` count too, and more blocks or bytes back than are out end the
test. It keeps no list, so a block that is lost and another that comes back twice look
right together. `counting<A>` counts over another allocator than the pool. Count your
blocks even if you test with AddressSanitizer: it reports no block that the pool handed
out and never got back.

This allocator is an object, so a container gets a reference to it. The last line of the
output above is from here:

<!-- example: examples/allocators_playlist_test.cpp#container -->
```cpp
using counting = vtr::alloc::testing::counting<>;
using counted = vtr::alloc::std_allocator<int, vtr::alloc::allocator_ref<counting>>;
counting another;
std::vector<int, counted> stars({5, 4, 5}, counted(another));
stars.reserve(10); // a larger block, and the old one goes back
std::printf("the stars: %zu bytes out\n", another.bytes_out());
```

## Where it stands

Grade: **shippable**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

Most of vtr that needs memory gets it through here, on Linux, on Windows and on boards
without an operating system. The pool is the part to be proud of. `free_list_heap` is a
simple heap, for the few large things of a small memory. If you have not measured, stay
with `malloc`: the pool is worth its line where a program allocates all day.
