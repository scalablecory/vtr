# malloc-shim: find a misused block in a program that you cannot rebuild

A program crashes once a week, and you suspect that it writes to memory that it has freed.
With this library in `LD_PRELOAD`, its `malloc` is
[`gheap`](../../../libraries/core/gheap/USAGE.md), which ends the program when it notices
such a write or a second `free`. You change nothing in the program.

**Look at the better tools first:**

- AddressSanitizer names the line of the bug, if you can rebuild the program.
- `valgrind` does so without a rebuild, if you can wait for a program that runs many times
  slower.
- glibc's own check, `MALLOC_CHECK_=3 LD_PRELOAD=libc_malloc_debug.so.0`, finds the bug
  below too, and also a write just past a block's end. But only one thread at a time gets
  memory from it: a `malloc` and its `free` took 20 ns with one thread, and 1.2 µs with 8.

This library is for a program with many threads that has to run at its usual speed.

## What you get

`tools/check.py build -p linux-clang vtr_malloc_shim_preload` makes
`build/linux-clang/vtr/malloc-shim/vtr_malloc_shim_preload.so`. It is for programs on
glibc that are linked to it as a shared library, as most are.

- **All of `malloc`'s functions,** and `new` and `delete` through them. Python, `git`,
  `sort`, `xz`, `perl` and `g++` run on it in our tests, and do what they did.
- **It is about as fast as glibc's:** a `malloc` of 64 bytes and its `free` took 9 ns with
  one thread, and glibc's 12. With 8 threads it was 10 to 15 ns, and glibc's 12 to 13
  ([README](README.md#benchmarks)).
  [`gheap-linux`](../gheap-linux/README.md#benchmarks) compares the heap with others.
- **It takes more memory** in a program with many threads: at least 2 MiB for each that
  allocates.
- **It ends a program that runs out of memory,** and says so. glibc's `malloc` returns a
  null pointer there.

**It does not find everything, and what it finds, it finds late.** It sees a write to the
first 16 bytes of a freed block, and only when it hands the block out again. It sees no
write further in or past a block's end, and no read. [`gheap`'s
guide](../../../libraries/core/gheap/USAGE.md#when-it-goes-wrong) has the list, beside
glibc's. To see where the program was, open the core dump: the last function of its own
asked for memory just then, and is seldom the one with the bug.

**You can link it, too:** `vtr::malloc-shim`, and in `<vtr/malloc_shim/malloc_shim.hpp>`
the two functions `owns(block)` and `stats()`. For a program that you build yourself we
would take [`gheap-linux`](../gheap-linux/USAGE.md), for the part of it that needs it.

[In your own program](../../../libraries/USAGE.md#in-your-own-program): how CMake gets
this library.

## What then works

<!-- example: examples/malloc_shim_example.cpp -->
```cpp
// A notebook with a bug: a note is deleted, and the autosave still writes to it. Nothing in it
// knows of vtr.
#include <cstdio>
#include <cstdlib>
#include <cstring>

char* new_note(const char* text) {
  char* const note = static_cast<char*>(std::malloc(100));
  if (note == nullptr)
    std::exit(1);
  return std::strcpy(note, text);
}

int main() {
  char* const shopping = new_note("bread, milk, coffee");
  // Hidden from the compiler, which sees the bug here, though not in a real program.
  char* volatile autosaved = shopping; // the autosave remembers which note it works on

  std::free(shopping);             // the user deletes the note
  std::strcpy(autosaved, "bread"); // the bug: the autosave has not heard of it
  char* const call = new_note("call the plumber");
  std::strcpy(autosaved, "milk"); // and once more

  std::printf("the next note: %s\n", call);
  std::free(call);
}
```

<!-- output: examples/malloc_shim_example.out -->
```text
$ ./notebook
the next note: milk
$ LD_PRELOAD=./vtr_malloc_shim_preload.so ./notebook
vtr panic: gheap: a freed block was written to (page.hpp:...)
```

On glibc the plumber is lost, and nobody hears of it. On the heap the program ends when
the new note is about to get the memory of the old one.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

We made it to test and to measure `gheap` with programs that nobody wrote for it, and that
is what it is used for. Run a program on it until you have found the bug, and not for
good.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `vtr panic: gheap: a freed block was written to (page.hpp:...)` breaks 2: the message
  names a line of the heap's, and not the block. Wanted: its size, and who freed it.
- "The C library's other calls about its heap (tuning, statistics)" breaks 4: `mallinfo2`
  speaks of a heap that nobody uses. Wanted: this heap's numbers.
