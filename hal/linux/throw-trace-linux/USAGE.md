# throw-trace-linux: where an exception was thrown, on Linux

A log says `vector::_M_range_check`, and nothing else. Which of the hundred vectors was
it? With [`throw-trace`](../../../libraries/core/throw-trace/USAGE.md) each exception
remembers the functions that led to it, also when it comes from inside the C++ library. On
Linux, this component does the remembering. You do not link it yourself, for `throw-trace`
brings it.

**Look at the debugger first.** If you can run the failing case, `catch throw` in `gdb`
stops there and shows every variable. For a program that ends, `coredumpctl gdb` opens
what it left. `std::stacktrace` of C++23 knows only the place where you ask for it, which
in a `catch` is too late. Take this for a program that catches the exception and goes on,
where nobody watches.

## What you get

Write `vtr_require(throw-trace)`, and link `vtr::throw-trace-capture` to the program. You
change no `throw` and no `catch`. In a handler, `vtr::throw_trace::find(e)`, from
`<vtr/throw_trace/trace.hpp>`, gives the addresses of up to 16 functions, the innermost
first.

**Names come from one of two places:**

- `addr2line`, at home, as below. The server's program can be stripped; keep the one that
  still has its symbols.
- The program itself. `vtr_trace_names(TARGET server APP_SOURCES server.cpp)` in CMake
  writes the names of its functions behind its end, and [`throw-trace`'s
  guide](../../../libraries/core/throw-trace/USAGE.md) has the function that prints them.
  Do not strip that program: the names go, too.

A throw that is caught took NN µs with it on a Ryzen 9 5950X
([README](README.md#benchmarks)). Recording allocates nothing. The whole program has room
for the traces of 16 exceptions at a time; one more has none.

**The C++ library must be a shared one,** as it is unless you ask for
`-static-libstdc++`. With that the program does not link, or ends at its first throw.

[In your own program](../../../libraries/USAGE.md#in-your-own-program): how CMake gets
this library.

## What then works

<!-- example: examples/interpose_example.cpp#bakery -->
```cpp
// noinline: or the compiler makes one function of these, and the trace shows only that one.
[[gnu::noinline]] static double price_of(const std::vector<double>& prices, std::size_t cake) {
  return prices.at(cake);
}

[[gnu::noinline]] static double add_up(const std::vector<double>& prices) {
  return price_of(prices, 0) + price_of(prices, 7);
}

// Prints places in this program's file, for addr2line.
static void print_trace(const std::exception& e) {
  // Linux says where the program's segments are listed: right behind its first header.
  const std::size_t start = getauxval(AT_PHDR) - sizeof(ElfW(Ehdr));
  if (const auto trace = vtr::throw_trace::find(e))
    for (int i = 0; i < trace->count; ++i)
      std::printf("  0x%zx\n", trace->frames[i] - 1 - start); // the call is before its return
}

int main() {
  try {
    std::printf("%.2f euros\n", add_up({3.20, 2.80}));
  } catch (const std::exception& e) {
    std::printf("%s\n", e.what());
    print_trace(e);
  }
}
```

It prints places in its file, such as `0x22f7`, which mean the same in every run.
`addr2line -Cfpsi -e bakery 0x22f7` names them, with file and line. Without the C++
library's own functions, these are:

<!-- output: examples/interpose_example.out -->
```text
vector::_M_range_check: __n (which is 7) >= this->size() (which is 2)
  price_of
  add_up
  main
```

[The script](examples/interpose_example.py) that made this output asks `addr2line` for
each line, and leaves the lines' numbers out.

What `find` cannot trace is in [throw-trace's
guide](../../../libraries/core/throw-trace/USAGE.md).

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

It finds the place, and costs nothing until something is thrown. The last step, from
addresses to names, is yours.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `const std::size_t start = getauxval(AT_PHDR) - sizeof(ElfW(Ehdr));` breaks 1: between
  `find` and a line of text stand two terms of Linux's program files. Wanted:
  `vtr::throw_trace::print(e);`.
- "A statically linked C++ runtime (`-static-libstdc++`, `-static`)" breaks 3: programs
  that are to run on many versions of Linux are often built like that. Wanted: a capture
  for it.
