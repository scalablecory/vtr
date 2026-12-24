# throw-trace-linux: where an exception was thrown, on Linux

A log says `vector::_M_range_check`, and nothing else. Which of the hundred vectors was
it? With [`throw-trace`](../../../libraries/core/throw-trace/USAGE.md) each exception
remembers the functions that led to it, also when it comes from inside the C++ library.
This component is the part of `throw-trace` that does the remembering on Linux, and comes
with it.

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

A throw that is caught took 2.3 µs with it on a Ryzen 9 5950X
([README](README.md#benchmarks)). Recording allocates nothing, and any thread may throw.
The whole program has room for the traces of 16 exceptions that are alive at a time; one
more has none.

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

// Prints a line for each function: its file, and the place in it.
static void print_trace(const std::exception& e) {
  std::fflush(stdout); // the lines below pass printf's buffer
  if (const auto trace = vtr::throw_trace::find(e))
    for (int i = 0; i < trace->count; ++i) {
      void* const call = reinterpret_cast<void*>(trace->frames[i] - 1); // a frame is one further
      ::backtrace_symbols_fd(&call, 1, STDOUT_FILENO);
    }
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

`backtrace_symbols_fd` is glibc's, from `<execinfo.h>`. It prints a line such as
`./bakery(+0x2357)[0x55e4750d1357]` for each function, those of the C and C++ libraries
too. `+0x2357` is the place in the program's file, and the same in every run.
`addr2line -Cfpsi -e bakery 0x2357` names it, with file and line. For a program linked
with `-no-pie`, ask for the number in the brackets. These are the names of the program's
own functions:

<!-- output: examples/interpose_example.out -->
```text
vector::_M_range_check: __n (which is 7) >= this->size() (which is 2)
  price_of
  add_up
  main
```

[The script](examples/interpose_example.py) that made this output asks `addr2line` for
each line.

What `find` cannot trace is in [throw-trace's
guide](../../../libraries/core/throw-trace/USAGE.md).

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

It finds the place, and takes no time until something is thrown. The last step, from
places to names, is yours.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `void* const call = reinterpret_cast<void*>(trace->frames[i] - 1); // a frame is one further`
  breaks 1: between `find` and a line of text stand a cast and a subtraction. Wanted:
  `vtr::throw_trace::print(e);`.
- "A statically linked C++ runtime (`-static-libstdc++`, `-static`)" breaks 3: programs
  that are to run on many versions of Linux are often built like that. Wanted: a capture
  for it.
