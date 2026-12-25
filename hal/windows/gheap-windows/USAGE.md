# gheap-windows: the heap that notices mistakes, on Windows

[`gheap`](../../../libraries/core/gheap/USAGE.md) ends a program that writes to a block it
has freed, or frees one twice, and says which it was. This is that heap, ready-made for a
Windows program. Take it for what must not go wrong unnoticed: documents, what a user
opens. If you have no such worry, `new` is fine.

## What you get

**One heap, `vtr::gheap::general_heap`.** Link `vtr::gheap-windows` and name it where you
want it. `new` and `malloc` stay as they were. It is no slower than `malloc`: in a first
look a block of 64 bytes, allocated and freed, took a fifth of the time, and one of 100
KiB a twentieth. The machine was not idle, so take no more than that from the
[numbers](README.md#benchmarks).

**Memory that leaves the process.** What is freed can go back to Windows while other
blocks stay, and `footprint()` says how much the heap has from Windows now.

**But Windows goes on counting it.** Task Manager's "Commit size" falls only when a whole
piece of 2 MiB is free. In our test one block in 200 stayed: 21 of 200 MiB were left in
memory, and 204 still counted against the commit limit, which is what the whole machine
may promise. A program that has to stay under a limit, a job object's for example, goes by
that number.

**A refusal and no surprise.** Windows promises only what it has. At the commit limit
`allocate` returns `nullptr` and a container throws `std::bad_alloc`; no write fails
later.

**A heap for each module.** A program and a DLL that both use `general_heap` have one
each. A block goes back to the heap of the module that allocated it: the other one says
that it is not a block of its own, and ends the program. So a plug-in frees what it
allocated, or is given a function that does.

[In your own program](../../../libraries/USAGE.md#in-your-own-program): how CMake gets
this library.

## What then works

<!-- example: examples/gheap_windows_burst.cpp -->
```cpp
// A server's bad evening: 100,000 visitors come, and all but one in a hundred leave again.
#include <cstdio>
#include <vector>
#include <vtr/gheap/windows.hpp>

using heap = vtr::gheap::general_heap; // one for the whole program: there is no object to pass

int main() {
  std::vector<void*> visitors;
  for (int i = 0; i < 100'000; ++i)
    if (void* const visitor = heap::allocate(2'000))
      visitors.push_back(visitor);
  std::printf("%zu visitors: %zu MiB\n", visitors.size(), heap::footprint() >> 20);

  std::vector<void*> regulars;
  for (std::size_t i = 0; i < visitors.size(); ++i)
    if (i % 100 == 0)
      regulars.push_back(visitors[i]);
    else
      heap::deallocate(visitors[i]);
  heap::give_back(); // before a quiet night
  std::printf("%zu visitors: %zu MiB\n", regulars.size(), heap::footprint() >> 20);

  for (void* const visitor : regulars)
    heap::deallocate(visitor);
  heap::give_back();
  std::printf("0 visitors: %zu MiB\n", heap::footprint() >> 20);
}
```

<!-- output: examples/gheap_windows_burst.out -->
```text
100000 visitors: 202 MiB
1000 visitors: 68 MiB
0 visitors: 0 MiB
```

The thousand that stay are 2 MiB, and lie all over the 202. Memory goes back in pages of
64 KiB on which nothing is left, and each of the thousand holds one.

`footprint()` falls when memory goes back, not at each free: by itself a second after a
piece of 2 MiB is free, while the program goes on allocating, or now, with `give_back()`.

Everything in `gheap`'s guide holds here too: containers on the heap, blocks freed on
another thread, what an idle thread should call, what the checks find and what they do
not.

Do not allocate or free from a DLL's `DllMain`, or in the destructor of a DLL's static
object. When a program ends, Windows ends its other threads first, and one of them may
have been inside the heap: the call then waits for ever. A DLL that has a heap
may even do so by itself, when the thread that ends the program gives its heap up. We have
not seen that, and have not tested the heap in a DLL.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

New, and tested on one machine with Windows 11. No program of any size runs on it yet, as
Python and `git` do on Linux's.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- "Large pages of 2 MiB" breaks 4: a large heap would be faster in them. Wanted: large
  pages, where the account may have them.
