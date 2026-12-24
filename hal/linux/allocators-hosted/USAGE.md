# allocators-hosted: memory from Linux for vtr's pools

Every vtr program on Linux has this already.
[`allocators`](../../../libraries/core/allocators/USAGE.md) and what builds on it, such as
the pools for buffers and coroutines, take their memory from here without being told. Link
it yourself only for a large region of your own that is aligned as you choose, uses large
pages, or gives its memory back while you keep the addresses. If it needs none of these,
call `mmap`. This is a small wrapper around it, which does the arithmetic of the alignment
and finds out whether Linux has large pages.

## What you get

**Without a line of yours,** `vtr::allocators` links `vtr::system-pages`, which is made
here. It takes memory from Linux in chunks, and gives a chunk's memory back when the pools
no longer need it. The addresses stay with the program, and so do 4 KiB of memory for each
such chunk.

**With `vtr::allocators-hosted`,** you get `alloc::mmap_provider`: zeroed memory whose
address is a multiple of the power of two that you ask for. A refusal is a value and no
exception. Take it for a pool or an arena, and not for single objects: each region is a
call to Linux, and each page of 4 KiB costs 1.4 µs when you first touch it
([README](README.md#benchmarks)).

- **`allocate_huge(bytes, align, page)`** asks for large pages of 2 MiB, which make random
  reads faster. It is a request, and Linux may use small ones.
- **`decommit`** gives the memory back, and the addresses stay yours. Touch them again,
  and they are zero.
- **`alloc::hugetlb_provider`** is the same, but takes large pages first that an
  administrator has set aside. We have not run it on a machine that has some.

**Linux counts memory when you touch it,** and not when you ask. So `allocate` rarely
fails. A program that then uses more than there is, or than its container may have, is
killed.

[In your own program](../../../libraries/USAGE.md#in-your-own-program): how CMake gets
this library.

## What then works

<!-- example: examples/mmap_example.cpp -->
```cpp
// A radio keeps the last minutes of sound in a large region. When it pauses, Linux gets the
// memory back, and the addresses stay.
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <unistd.h>
#include <vtr/allocators_hosted/mmap_provider.hpp>

// How much of the process is in memory now, in bytes.
long resident() {
  std::ifstream file("/proc/self/statm");
  long all = 0, pages = 0;
  file >> all >> pages;
  return pages * ::sysconf(_SC_PAGESIZE);
}

int main() {
  constexpr std::size_t bytes = 64 << 20;
  vtr::alloc::mmap_provider from_linux;
  const std::size_t page = std::max(from_linux.page_size(),
                                    from_linux.page_sizes().largest_up_to(2 << 20)); // the largest
  const auto sound = from_linux.allocate_huge(bytes, page, page);
  if (!sound) {
    std::puts("Linux has no room for us");
    return 1;
  }
  const long before = resident();
  std::memset(sound->memory.data(), 1, bytes);
  std::printf("playing: %ld MiB in memory\n", (resident() - before) >> 20);

  if (!from_linux.decommit(sound->memory))
    std::puts("Linux does not take it back");
  std::printf("paused:  %ld MiB in memory\n", (resident() - before) / (1 << 20));
  std::printf("and the first byte is %d\n", static_cast<int>(sound->memory[0]));

  from_linux.deallocate(sound->memory, page);
  std::printf("%zu bytes are still ours\n", from_linux.mapped_bytes());
}
```

<!-- output: examples/mmap_example.out -->
```text
playing: 64 MiB in memory
paused:  0 MiB in memory
and the first byte is 0
0 bytes are still ours
```

`sound->memory` is a `std::span<std::byte>`. `deallocate` takes the alignment again. Any
thread may use the memory, and one at a time calls the provider.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The part that every program uses works unseen, and all of vtr's Linux tests run on it. The
other part leaves you to choose a page and to give each region back.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `from_linux.deallocate(sound->memory, page);` breaks 1: the caller gives back by hand,
  and repeats the alignment. Wanted: `const vtr::alloc::region sound(64 << 20);`, which
  gives itself back.
- `const std::size_t page = std::max(from_linux.page_size(),` breaks 1: "the largest page
  up to 2 MiB" takes two calls and a `max`. Wanted: `allocate_huge(bytes)`, which chooses.
- Held by the release check: `tests/mmap_provider_test.cpp`.
