# throw-trace: where was this exception thrown?

A program ends with `terminate called after throwing an instance of
'std::invalid_argument'` and `what():  stoi`, or its log says `stod` and nothing else.
Some text was no number, but which one, and who asked? With throw-trace linked in, each
exception remembers the functions that led to it, also one that the standard library
throws:

<!-- output: examples/throw_trace_uncaught.out -->
```text
...
  port_from(...)
  main
...
  _start
terminate called after throwing an instance of 'std::invalid_argument'
  what():  stoi
```

A `...` in the outputs here is not printed. It stands for lines that differ between
systems, such as `(libstdc++.so.6+0xa9276)`: a function in a shared library is printed as
its file and the place in it.

An application of [vtr's web server](../../net/web/README.md) has this already when its
`vtr_app` line says `TRACES`: its error page then shows where the handler failed.

## What you get

You link one more library, and change no `throw` and no `catch`. A handler can then ask
`vtr::throw_trace::find(e)` for the addresses of the functions that were running, the
innermost first. For vtr's coroutines it also gets the tasks that were waiting for the one
that failed, which are not on the stack.

Three things to do in CMake, on Linux:

- Link `vtr::throw-trace-capture` to the program. If you forget it, `find` does not link.
- Call `vtr_trace_names(TARGET shop APP_SOURCES shop.cpp)`, with your own source files. It
  compiles the program with `-g` and writes the functions' names into its file after each
  build. For that it needs `/usr/bin/llvm-cxxfilt-20` and `/usr/bin/llvm-symbolizer-20`,
  from the package `llvm-20`. Do not link with `-s`, or this step fails.
- Copy [`print_trace.hpp`](examples/print_trace.hpp), which turns the addresses into
  those names. It is shown below.

`strip` takes the names out of the finished program. A trace then has lines such as
`(shop+0x342d)`, and `addr2line -Cfe shop 0x342d` (without `-no-pie`) gives the function,
the file and the line, from a copy that you kept.

It costs time only when something is thrown: on a Ryzen 9 5950X, throwing and catching
took 3.0 µs instead of 1.7, and 6.5 instead of 4.5 from 20 calls further down. The program
grew by 3 KB of code and 5 KB of memory, without the names. Recording a trace allocates
nothing, and a throw waits for no other thread.

**Look at the others first.** If the program ends, a core dump or a debugger shows the
whole stack, with the arguments. If it goes on, cpptrace and Boost.Stacktrace can say
where a caught exception was thrown, with file and line, which this library cannot; both
hold more functions than its 16, and need debug information.

- cpptrace has a handler ready for exceptions that nobody catches. For one that you catch,
  you write its macros `CPPTRACE_TRY` and `CPPTRACE_CATCH` there.
- Boost.Stacktrace is a library to link, like this one. It takes whatever exception is
  being handled, a `throw 42` too.

Take this one for coroutines, for programs that run without an operating system, and where
the installed program has no debug information.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## What then works

This is a whole program; its `print_trace` follows below:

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
...
  _start
```

Not every function that ran is in the list. The compiler can put one into its caller; the
caller is there. And a function that ends by returning what the next one returns can be
gone before that one throws, `noinline` or not. With `g++ -O2`, a name can end in
`(.cold)` or `(.actor.cold)`: that is the part of the function which GCC has put aside
because it seldom runs.

**When nobody catches it,** the handler that C++ calls last can print the trace. This one
then calls the usual handler, so you still get its message and a core dump:

<!-- example: examples/throw_trace_uncaught.cpp#handler -->
```cpp
std::terminate_handler usual; // prints the type and what(), and ends with abort()

[[noreturn]] void say_where() {
  if (std::current_exception()) // none where a std::thread was not joined, for example
    try {
      throw;
    } catch (const std::exception& e) {
      print_trace(e, stderr);
    } catch (...) { // no std::exception: it has no trace that one can ask for
    }
  usual();
  std::abort();
}

int main() {
  usual = std::set_terminate(say_where);
  std::printf("port %d\n", port_from("eighty"));
}
```

Its output is the one at the top. For `throw 42`, or a `std::thread` that was not joined,
the message comes without a trace.

An exception that leaves a task started with `vtr::start_detached` does not get there. The
program ends with `vtr panic: exception escaped the detached task` and no trace, so catch
at the top of such a task, as `order_page` does here.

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
...
  _start
  task price_of(...)
  task bill(...)
  task order_page(...)
  task vtr::detail::run_detached(...)
```

These lines are there once the exception has left a coroutine. Caught in the one that
threw it, it has none. Only vtr's own task types are followed, not another library's.

This is the function that prints it. `frames` are the functions, `awaiters` the tasks:

<!-- example: examples/print_trace.hpp#print -->
```cpp
// The names, opened before main: later there may be no file descriptor left for it.
inline const vtr::throw_trace::linux_runtime::appended_names own_names("/proc/self/exe");

// Prints the function at `address`. One without a name here, as in a shared library, is
// printed as its file and the place in it.
inline void print_function(std::FILE* to, const char* before, std::uintptr_t address) {
  // Linux says where the program's segments are listed: right behind its first header.
  const std::uintptr_t start = getauxval(AT_PHDR) - sizeof(ElfW(Ehdr));
  char text[128];
  std::uint32_t into = 0;
  std::string_view name;
  if (own_names.table() && address - start <= UINT32_MAX)
    name = own_names.table()->function_at(static_cast<std::uint32_t>(address - start), text, into);
  Dl_info in{};
  if (!name.empty()) {
    std::fprintf(to, "  %s%.*s\n", before, static_cast<int>(name.size()), name.data());
  } else if (dladdr(reinterpret_cast<const void*>(address), &in) != 0) {
    const char* slash = std::strrchr(in.dli_fname, '/');
    std::fprintf(to, "  %s(%s+0x%zx)\n", before, slash != nullptr ? slash + 1 : in.dli_fname,
                 address - reinterpret_cast<std::uintptr_t>(in.dli_fbase));
  }
}

inline void print_trace(const std::exception& e, std::FILE* to = stdout) {
  const auto trace = vtr::throw_trace::find(e);
  if (!trace) {
    std::fputs("  (no trace)\n", to);
    return;
  }
  for (int i = 0; i < trace->count; ++i)
    print_function(to, "", trace->frames[i] - 1); // a frame says where its call returns to
  if (trace->truncated)
    std::fputs("  (and their callers, for which the trace has no room)\n", to);
  for (int i = 0; i < trace->awaited; ++i)
    print_function(to, "task ", trace->awaiters[i]);
  if (trace->awaited_truncated)
    std::fputs("  (and the tasks that wait for these)\n", to);
}
```

It says when a trace was cut: a trace holds 16 functions and 16 tasks, the innermost. A
throw from inside `std::regex` can fill it with the library's own.

**When there is no trace.** `find` says `std::nullopt` in these cases:

- You caught a copy: `catch (std::invalid_argument e)`, without the `&`, or a copy that
  you kept for later. Catch by reference, and keep a `std::exception_ptr`, which has it.
- It is the 17th exception alive in the whole program; the first 16 keep theirs. One that
  is caught and gone does not count. Many threads can reach that together: where 32
  threads did nothing but throw, 64,000 times in all, one exception in six had no trace.
- The exception was made with `std::make_exception_ptr` and never thrown.

What is no `std::exception`, such as `throw 42`, cannot be asked at all. An exception
thrown in place of another shows its own place; `std::throw_with_nested` keeps both, and
`cause_of` in [`causes.hpp`](include/vtr/throw_trace/causes.hpp) finds the inner one.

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

- `const std::uintptr_t start = getauxval(AT_PHDR) - sizeof(ElfW(Ehdr));` breaks 1: a
  number from the system, a file of the system's and two kinds of address stand between
  `find` and a line of text. Wanted: `vtr::throw_trace::print(e);`.
- `if (own_names.table() && address - start <= UINT32_MAX)` breaks 5: without the second
  half, an address in a shared library can come out as the name of some other function.
  Wanted: a `name_table` that takes the address and knows where the program lies.
- `// noinline: or the compiler makes one function of these` breaks 4: an optimized
  program shows fewer functions than its source has, and no file or line. Wanted: both,
  where the program has its debug information.
- "Further throws have no trace" breaks 4: that is what the README says of the 17th. With
  many threads, or many exceptions held for later, the one you need may have none. Wanted:
  a number of places that one can choose.
- `} catch (...) { // no std::exception: it has no trace that one can ask for` breaks 4:
  wanted a `find` for the exception that is being handled, whatever its type.
