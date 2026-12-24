# throw-trace: where was this exception thrown?

Your program has read ten thousand prices, and its log says `stod`. That is all
`std::stod` tells about a text that is no number: not which text, and not who asked. By
the time you catch the exception, the functions that led to it are gone. With throw-trace
linked in, each exception remembers them, also one that the standard library throws. An
application of [vtr's web server](../../net/web/README.md) has it already when its
`vtr_app` line says `TRACES`: its error page then shows where the handler failed.

## What you get

You link one more library, and change no `throw`. A `catch` can then ask
`vtr::throw_trace::find(e)` for the addresses of the functions that were running, the
innermost first. For coroutines it also gets the tasks that were waiting for the one that
failed, which are not on the stack.

Three things to do in CMake, on Linux:

- Link `vtr::throw-trace-capture` to the program. If you forget it, `find` does not link.
- Call `vtr_trace_names(TARGET shop APP_SOURCES shop.cpp)`, with your own source files. It
  writes the functions' names into the program file after each build. `strip` takes them
  out again, and then the function below prints `(no trace)`.
- Copy [`print_trace.hpp`](examples/print_trace.hpp), which turns the addresses into
  those names and prints them to standard output. The next section shows it.

It costs time only when something is thrown: on a Ryzen 9 5950X, throwing and catching
took 2.9 µs instead of 1.7, and 6.4 instead of 4.5 from 20 calls further down. The program
grew by 4 KB of code and 5 KB of memory, without the names. Recording a trace allocates
nothing.

**Look at Boost.Stacktrace and cpptrace too.** Both can say where a caught exception was
thrown, with file and line, which this library cannot. They need debug information beside
the program for that. This one is for coroutines, and for programs that run without an
operating system.

## What then works

This is the whole program; its `print_trace` follows below:

<!-- example: examples/throw_trace_example.cpp -->
```cpp
// A bakery adds up an order. One price is no number, and all that std::stod says is "stod".
#include "print_trace.hpp"

#include <cmath>
#include <initializer_list>
#include <string>

// noinline: or the compiler makes one function of these, and the trace shows only that one.
[[gnu::noinline]] int cents(const std::string& price) {
  return static_cast<int>(std::lround(std::stod(price) * 100));
}

[[gnu::noinline]] int add_up(std::initializer_list<const char*> prices) {
  int sum = 0;
  for (const char* price : prices)
    sum += cents(price);
  return sum;
}

int main() {
  try {
    std::printf("%d cents\n", add_up({"3.20", "2.80"}));
    std::printf("%d cents\n", add_up({"3.20", "free"}));
  } catch (const std::exception& e) {
    std::printf("%s\n", e.what());
    print_trace(e);
  }
}
```

<!-- output: examples/throw_trace_example.out -->
```text
600 cents
stod
...
  cents(...)
  add_up(...)
  main
  _start
```

A `...` in these outputs is not printed. It stands for lines that differ between
compilers: here what is left of `std::stod` itself, further down the event loop's. A
function that the compiler has put into its caller is not in the list; its caller is.

**When nobody catches it,** the same works in the handler that C++ calls last. Without it,
this program would say `terminate called` and `stoi`:

<!-- example: examples/throw_trace_uncaught.cpp#handler -->
```cpp
[[noreturn]] void say_where() {
  if (const auto thrown = std::current_exception())
    try {
      std::rethrow_exception(thrown);
    } catch (const std::exception& e) {
      std::printf("nobody caught this: %s\n", e.what());
      print_trace(e);
    } catch (...) { // no std::exception, so there is nothing to print
    }
  std::fflush(stdout);
  std::_Exit(1);
}

int main() {
  std::set_terminate(say_where);
  std::printf("port %d\n", port_from("eighty"));
}
```

<!-- output: examples/throw_trace_uncaught.out -->
```text
nobody caught this: stoi
...
  port_from(...)
  main
  _start
```

**In a coroutine,** the functions that are running are the event loop's, since it is the
loop that goes on with a task. Who wanted the price is in the lines that start with
`task`:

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
    std::printf("%s\n", e.what());
    print_trace(e);
  }
}
```

<!-- output: examples/throw_trace_awaited.out -->
```text
stod
...
  price_of(...)
...
  main
  _start
  task price_of(...)
  task bill(...)
  task order_page(...)
  task vtr::detail::run_detached(...)
```

This is the function that prints it. `frames` are the functions, `awaiters` the tasks:

<!-- example: examples/print_trace.hpp#print -->
```cpp
// Where the program starts in memory. The linker knows it by this name.
extern "C" const char __ehdr_start[]; // NOLINT(*-reserved-identifier,*-identifier-naming)

inline void print_trace(const std::exception& e) {
  static const vtr::throw_trace::linux_runtime::appended_names self("/proc/self/exe");
  const auto trace = vtr::throw_trace::find(e);
  if (!trace || !self.table()) {
    std::puts("  (no trace)");
    return;
  }
  const auto print = [](const char* before, std::uintptr_t address) {
    const auto offset = address - reinterpret_cast<std::uintptr_t>(__ehdr_start);
    char text[128];
    std::uint32_t into = 0;
    if (offset > UINT32_MAX) // in a shared library, which has no names here
      return;
    const auto name = self.table()->function_at(static_cast<std::uint32_t>(offset), text, into);
    if (!name.empty())
      std::printf("  %s%.*s\n", before, static_cast<int>(name.size()), name.data());
  };
  for (int i = 0; i < trace->count; ++i)
    print("", trace->frames[i] - 1); // where a call returns to, so the call is before it
  for (int i = 0; i < trace->awaited; ++i)
    print("task ", trace->awaiters[i]);
}
```

**When there is no trace.** `find` says `std::nullopt` in these cases:

- It is the 17th exception alive in the whole program; the first 16 keep theirs. One that
  is caught and gone does not count. Many threads can reach that together: where 32
  threads did nothing but throw, 64,000 times in all, one exception in eight had no trace.
- The exception was made with `std::make_exception_ptr` and never thrown.

What is no `std::exception`, such as `throw 42`, cannot be asked at all. An exception
thrown in place of another shows its own place; `std::throw_with_nested` keeps both, and
`cause_of` in [`causes.hpp`](include/vtr/throw_trace/causes.hpp) finds the inner one. A
trace holds 16 functions and 16 tasks, the innermost.

On Windows and in a program without an operating system `find` is the same, and the names
come another way:
[throw-trace-windows](../../../hal/windows/throw-trace-windows/README.md) and the
[README](README.md) say how. A Linux program linked with `-static` or `-static-libstdc++`
cannot use it: it does not link, or it stops at its first throw and says so.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

Finding the place works, and hello-web's error page relies on it. What is missing is
the last step, a line of text without a function of your own.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `extern "C" const char __ehdr_start[];` breaks 1: a name of the linker's, a file of
  the system's and two kinds of address stand between `find` and a line of text. Wanted:
  `vtr::throw_trace::print(e);`.
- `if (offset > UINT32_MAX)` breaks 5: without this line, an address in a shared library
  can come out as the name of some other function. Wanted: a `name_table` that takes the
  address and knows where the program lies.
- `// noinline: or the compiler makes one function of these` breaks 4: an optimized
  program shows fewer functions than its source has, and no file or line. Wanted: both,
  where the program has its debug information.
- "Further throws have no trace" breaks 4: that is what the README says of the 17th. With
  many threads, or many exceptions held for later, the one you need may have none. Wanted:
  a number of places that one can choose.
- `} catch (...) { // no std::exception, so there is nothing to print` breaks 4: wanted a
  `find` for the exception that is being handled, whatever its type.
