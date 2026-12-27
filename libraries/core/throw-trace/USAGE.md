# throw-trace: where was this exception thrown?

A log says `stod`, and nothing else. Some text was no number, but which one, and who
asked? With throw-trace linked in, one call prints the functions that led to an exception,
also to one that the standard library threw:

<!-- output: examples/throw_trace_example.out -->
```text
6.00 euros
std::invalid_argument: stod
  #0 0x... (libstdc++.so.6+0x...)
...
  #... add_up(...) at throw_trace_example.cpp:10
  #... main at throw_trace_example.cpp:17
...
  #... _start
```

A `...` in the outputs here is not printed. It stands for lines and numbers that differ
between systems. A function in a shared library is printed as its file and the place in
it.

An application of [vtr's web server](../../net/web/README.md) has this already when its
`vtr_app` line says `TRACES`: its error page then shows where the handler failed.

## What you get

Two lines in CMake, `vtr_require` and `vtr_throw_trace`, and no `throw` or `catch` of
yours changes:

<!-- example: examples/bakery/CMakeLists.txt#project -->
```cmake
cmake_minimum_required(VERSION 3.28)
project(bakery LANGUAGES CXX)

include(vtr/cmake/vtr.cmake) # vtr is a copy of the repository
vtr_require(throw-trace)

add_executable(bakery bakery.cpp)
vtr_throw_trace(bakery) # it knows where its exceptions were thrown
```

In a handler, `vtr::throw_trace::print(e)` writes the trace to standard error. It is the
same call on Linux, on Windows and in a program without an operating system, where it
writes to the board's console.

The trace has the functions that the compiler put into their callers, and each line's file
and number. `vtr_throw_trace` compiles the program with `-g`. On Linux it then writes the
names and lines behind the program's end, so they are there on a server that has no
debugger and no other file of yours. For that the build needs LLVM's tools, from the
package `llvm-20`, and says so if they are missing. On Windows the names stay in the
program's `.pdb` file: keep it beside the program. A Linux program that you `strip`, or a
Windows one without its file, still prints addresses, which `addr2line` or
`tools/symbolize/symbolize.py` can name at home.

It costs time only when something is thrown: on a Ryzen 9 5950X, throwing and catching
took 3.0 µs instead of 1.7, and 6.5 instead of 4.5 from 20 calls further down. On Linux
neither recording nor printing a trace takes memory from the heap, so both work for
`std::bad_alloc`.

**Look at the others first.** If the program ends, a core dump or a debugger shows the
whole stack, with the arguments. If it goes on, cpptrace and Boost.Stacktrace can say
where a caught exception was thrown, too; both hold more functions than the 16 here.

- cpptrace has a handler ready for exceptions that nobody catches. For one that you catch,
  you write its macros `CPPTRACE_TRY` and `CPPTRACE_CATCH` there.
- Boost.Stacktrace is a library to link, like this one.

Take this one for coroutines, for programs that run without an operating system, and where
the program is installed without its debug information.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## What then works

<!-- example: examples/throw_trace_example.cpp -->
```cpp
// A bakery adds up an order. One price is no number, and all that std::stod says is "stod".
#include <cstdio>
#include <string>
#include <vector>
#include <vtr/throw_trace/print.hpp>

double add_up(const std::vector<std::string>& prices) {
  double sum = 0;
  for (const std::string& price : prices)
    sum += std::stod(price);
  return sum;
}

int main() {
  try {
    std::printf("%.2f euros\n", add_up({"3.20", "2.80"}));
    std::printf("%.2f euros\n", add_up({"3.20", "free"}));
  } catch (const std::exception& e) {
    vtr::throw_trace::print(e);
  }
}
```

**When nobody catches it,** the program can print the trace before it ends. It still ends
as it did before, with the usual message and a core dump:

<!-- example: examples/throw_trace_uncaught.cpp -->
```cpp
// A program that says where it died, when nobody catches an exception.
#include <cstdio>
#include <string>
#include <vtr/throw_trace/print.hpp>

int port_from(const std::string& setting) { return std::stoi(setting) + 1; }

int main() {
  vtr::throw_trace::print_uncaught(); // from here on
  std::printf("port %d\n", port_from("eighty"));
}
```

<!-- output: examples/throw_trace_uncaught.out -->
```text
terminate, with this exception:
std::invalid_argument: stoi
  #0 0x... (libstdc++.so.6+0x...)
...
  #... port_from(...) at throw_trace_uncaught.cpp:6
  #... main at throw_trace_uncaught.cpp:10
...
  #... _start
terminate called after throwing an instance of 'std::invalid_argument'
  what():  stoi
Aborted
```

That covers an exception that leaves a `noexcept` function, a thread, or a task started
with `vtr::start_detached`. A terminate handler of your own, set before this call, still
runs.

**In a coroutine,** the functions that are running are the event loop's, since it is the
loop that goes on with a task. Who wanted the price is in the lines that start with
`task`; the first is the task that failed:

<!-- example: examples/throw_trace_awaited.cpp#tasks -->
```cpp
vtr::task<double> price_of(std::string item) {
  co_await later{}; // until the price list has answered
  co_return std::stod(item == "bread" ? "3.20" : "free");
}

vtr::task<double> bill() {
  const double bread = co_await price_of("bread");
  const double water = co_await price_of("water");
  co_return bread + water;
}

vtr::task<void> order_page() {
  try {
    const double sum = co_await bill();
    std::printf("%.2f euros\n", sum);
  } catch (const std::exception& e) {
    vtr::throw_trace::print(e);
  }
}
```

<!-- output: examples/throw_trace_awaited.out -->
```text
std::invalid_argument: stod
  #0 0x... (libstdc++.so.6+0x...)
...
  #... price_of(...) at throw_trace_awaited.cpp:22
...
  #... main at throw_trace_awaited.cpp:45
...
  task price_of(...)
  task bill() at throw_trace_awaited.cpp:27
  task order_page() at throw_trace_awaited.cpp:33
```

Each task after the first gives the line where it waits. Clang can make two awaits of the
same task in one function into one call, and then that task has no line: `bill()` here. A
`vtr::panic` in a task, or a `std::terminate` with no exception, prints the same task
lines. Only vtr's own task types are followed, not another library's. Without
`VTR_ASYNC_FRAMES` (on Windows and the 32-bit boards) these lines are there only once the
exception has left a coroutine, and a task's line is at most where its function starts.

**Into your log.** `print(e, line)` hands each line to `line`, a function of yours that
takes a `std::string_view`:
`print(e, [&](std::string_view line) { log << line << '\n'; })`. If that throws, the trace
ends there, and nothing else happens.

**Any exception.** `print(std::current_exception())` in a `catch (...)` prints a
`throw 42` too. An exception wrapped by `std::throw_with_nested` is printed with each of
its causes, under `caused by`, each with a trace of its own.

**When there is no trace,** the line `(no trace)` follows the exception:

- You caught a copy: `catch (std::invalid_argument e)`, without the `&`, or a copy that
  you kept for later. Catch by reference, and keep a `std::exception_ptr`, which has it.
- The exception was made with `std::make_exception_ptr` and never thrown.
- There was no memory left to record it. The line then says so.

A function that ends by returning what the next one returns can be gone before that one
throws, and is missing then. With `g++ -O2`, a name can end in `(.cold)`: that is a part
of the function which GCC has put aside because it seldom runs. A trace holds 16 functions
and 16 tasks, the innermost, and says when there were more.

A Linux program linked with `-static` or `-static-libstdc++` cannot use this library: it
does not link, or it stops at its first throw and says so. On Windows the [page of that
part](../../../hal/windows/throw-trace-windows/USAGE.md) says which settings it needs.
`find` in [`trace.hpp`](include/vtr/throw_trace/trace.hpp) gives you the addresses
themselves.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

One call prints the place with file and line, on three kinds of systems.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- "A hosted program that opts in and links libstdc++ statically" breaks 4: programs that
  are to run on many versions of Linux are often built like that. Wanted: a capture for
  it.