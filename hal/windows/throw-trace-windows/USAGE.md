# throw-trace-windows: where an exception was thrown, on Windows

A log says `invalid stod argument`, and nothing else. Which of the hundred places was it?
With [`throw-trace`](../../../libraries/core/throw-trace/USAGE.md) each exception
remembers the functions that led to it, those from Microsoft's own library too. On
Windows, this component does the remembering. You do not link it yourself, for
`throw-trace` brings it.

**Look at the debugger first.** If you can run the failing case, Visual Studio stops at
the throw and shows every variable. For a program that ends, a crash dump holds the whole
stack. Take this for a program that catches the exception and goes on, where nobody
watches.

## What you get

Write `vtr_require(throw-trace)`, and link `vtr::throw-trace-capture` and `dbghelp` to the
program. You change no `throw` and no `catch`. In a handler, `vtr::throw_trace::find(e)`,
from `<vtr/throw_trace/trace.hpp>`, gives the addresses of up to 16 functions, the
innermost first.

`dbghelp` is Windows' library that turns addresses into names, files and lines. It reads
them from the program's `.pdb` file, which CMake's `RelWithDebInfo` build makes and its
`Release` build does not. Keep that file beside the program. Without it the function below
prints bare addresses, which are of no use later, since Windows loads the program
somewhere else each time. [Another example](examples/throw_trace_windows_example.cpp)
prints addresses that `llvm-symbolizer` can name afterwards, for a `.pdb` that stays at
home.

A throw that is caught took 2.5 µs with it and 1.7 without. Naming comes on top: the first
trace that `dbghelp` named took some 50 ms. Recording allocates nothing. The whole program
has room for the traces of 32 exceptions at a time; one more has none.

**It needs LLVM's linker and the runtime linked in** (`/MT`, not `/MD`), since it replaces
functions of Microsoft's runtime while the program is linked. Any other setting is refused
when you build. **A new version of Microsoft's compiler can break it:** the program then
does not link, or an exception that is held and thrown again has no trace. We tried
toolset 14.37 alone.

[In your own program](../../../libraries/USAGE.md#in-your-own-program): how CMake gets
this library.

## What then works

<!-- example: examples/throw_trace_windows_first.cpp#bakery -->
```cpp
// noinline: or the compiler makes one function of these, and the trace shows only that one.
[[gnu::noinline]] static double price_of(const std::string& text) { return std::stod(text); }

[[gnu::noinline]] static double add_up(std::initializer_list<const char*> prices) {
  double sum = 0;
  for (const char* price : prices)
    sum += price_of(price);
  return sum;
}

int main() {
  try {
    std::printf("%.2f euros\n", add_up({"3.20", "2.80"}));
    std::printf("%.2f euros\n", add_up({"3.20", "free"}));
  } catch (const std::exception& e) {
    std::printf("%s\n", e.what());
    print_trace(e);
  }
}
```

<!-- output: examples/throw_trace_windows_first.out -->
```text
6.00 euros
invalid stod argument
...
  price_of, throw_trace_windows_first.cpp:55
  add_up, throw_trace_windows_first.cpp:60
  main, throw_trace_windows_first.cpp:67
...
```

`...` stands for lines of Microsoft's and Windows' own, which differ between versions.
This is the function that prints them:

<!-- example: examples/throw_trace_windows_first.cpp#print -->
```cpp
#include <windows.h>

#include <cstdio>
#include <dbghelp.h>
#include <exception>
#include <initializer_list>
#include <mutex>
#include <string>
#include <string_view>
#include <vtr/throw_trace/trace.hpp>

namespace {

// Prints the function at `address`, with its file and line, from the program's .pdb file.
// DbgHelp is for one thread at a time.
void print_function(std::uintptr_t address) {
  const ::HANDLE self = ::GetCurrentProcess();
  static const bool ready = ::SymInitialize(self, nullptr, TRUE) != FALSE;
  alignas(::SYMBOL_INFO) char room[sizeof(::SYMBOL_INFO) + 256] = {};
  auto& symbol = *reinterpret_cast<::SYMBOL_INFO*>(room);
  symbol.SizeOfStruct = sizeof(::SYMBOL_INFO);
  symbol.MaxNameLen = 256;
  if (!ready || ::SymFromAddr(self, address, nullptr, &symbol) == FALSE) {
    std::printf("  0x%zx\n", address);
    return;
  }
  ::IMAGEHLP_LINE64 line{};
  line.SizeOfStruct = sizeof line;
  ::DWORD past = 0;
  if (::SymGetLineFromAddr64(self, address, &past, &line) == FALSE) {
    std::printf("  %s\n", symbol.Name);
    return;
  }
  const std::string_view file = line.FileName;
  std::printf("  %s, %s:%lu\n", symbol.Name, file.substr(file.find_last_of("/\\") + 1).data(),
              line.LineNumber);
}

void print_trace(const std::exception& e) {
  static std::mutex dbghelp; // hold it for every other call of DbgHelp's in the program, too
  const std::scoped_lock alone(dbghelp);
  if (const auto trace = vtr::throw_trace::find(e))
    for (int i = 0; i < trace->count; ++i)
      print_function(trace->frames[i] - 1); // a frame says where its call returns to
}

} // namespace
```

DbgHelp serves one thread at a time, so a program with several threads needs the lock.

An exception that is kept in a `std::exception_ptr` and thrown again later still shows its
first place. In a program that logs with [`log-windows`](../log-windows/USAGE.md), log the
trace instead of printing it, or its lines come before those that the log still holds.
What `find` cannot trace is in [throw-trace's
guide](../../../libraries/core/throw-trace/USAGE.md), and here also a throw inside a DLL
that has a runtime of its own.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

It finds the place, with file and line. It hangs on one version of Microsoft's tools, and
the last step is a function of your own.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `alignas(::SYMBOL_INFO) char room[sizeof(::SYMBOL_INFO) + 256] = {};` breaks 1: between
  `find` and a line of text stand two structures of Windows'. Wanted:
  `vtr::throw_trace::print(e);`.
- "The C++ runtime as a DLL (`/MD`)" breaks 3: that is what Visual Studio sets for a new
  program. Wanted: a capture for it, or a reason in the message why there is none.
