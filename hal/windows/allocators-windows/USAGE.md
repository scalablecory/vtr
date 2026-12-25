# allocators-windows: memory from Windows for vtr's pools

Every vtr program on Windows has this already.
[`allocators`](../../../libraries/core/allocators/USAGE.md) and what builds on it, such as
the pools for buffers and coroutines, take their memory from here without being told. Link
it yourself only for a large region of your own, with an alignment that you choose. If a
multiple of 64 KiB will do, call `VirtualAlloc`, which gives that and zeroes the memory.
For more there is `VirtualAlloc2`, and this is a small wrapper around it.

## What you get

**Without a line of yours,** `vtr::allocators` links `vtr::system-pages`, which is made
here. It takes memory from Windows in chunks, and gives a chunk back when the pools no
longer need it. The addresses stay with the program, and so does one page of 4 KiB for
each such chunk.

**With `vtr::allocators-windows`,** you get `alloc::virtual_provider`: zeroed memory at a
multiple of any power of two. A refusal is a value and no exception. Take it for a pool or
an arena, and not for single objects. Each region is a call to Windows, takes at least
64 KiB of addresses, and cost 5 µs for 64 KiB on a Ryzen 9 5950X
([README](README.md#benchmarks)).

**Windows counts memory when you ask for it,** and not when you first touch it, as Linux
does. A gigabyte that you hardly use still counts against the limit of the whole machine,
and may be refused. Ask for what you need, when you need it.

[In your own program](../../../libraries/USAGE.md#in-your-own-program): how CMake gets
this library.

## What then works

<!-- example: examples/virtual_example.cpp -->
```cpp
// A megabyte from Windows, aligned for a device or for huge tables, and given back.
#include <cstdio>
#include <vtr/allocators_windows/virtual_provider.hpp>

int main() {
  vtr::alloc::virtual_provider windows;
  const auto got = windows.allocate(1 << 20, 1 << 21); // 1 MiB, at a multiple of 2 MiB
  if (!got) {
    std::puts("Windows has no more memory to promise");
    return 1;
  }
  (*got)[0] = std::byte{1};
  std::printf("%zu bytes of ours, in pages of %zu\n", windows.mapped_bytes(), windows.page_size());
  windows.deallocate(*got, 1 << 21);
  std::printf("%zu bytes of ours\n", windows.mapped_bytes());
}
```

<!-- output: examples/virtual_example.out -->
```text
1048576 bytes of ours, in pages of 4096
0 bytes of ours
```

`*got` is a `std::span<std::byte>`. `deallocate` takes the alignment again. You may also
give a region back in parts that start at a page. Giving back what you no longer have ends
the program.

A part that you will want again you can empty instead: `windows.decommit(part)` takes its
pages out of the process's memory, and you may write there again at any time, with no
answer to check. What was in it is lost, and it goes on counting against the limit.
[`gheap-windows`](../gheap-windows/USAGE.md), a heap for a whole program, is made that way.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The part that every program uses works unseen, and vtr's Windows tests run on it. The
other part leaves you to give each region back.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `windows.deallocate(*got, 1 << 21);` breaks 1: the caller gives back by hand, and
  repeats the alignment. Wanted: `const vtr::alloc::region memory(1 << 20, 1 << 21);`,
  which gives itself back.
- "Large pages, which need a privilege" breaks 4: a large heap on Windows cannot use pages
  of 2 MiB. Wanted: large pages, where the account may have them.
