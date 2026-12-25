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

In CMake, `vtr_require(throw-trace)` and `vtr_throw_trace(bakery)`, for your program's
target. You change no `throw` and no `catch`. In a handler, `vtr::throw_trace::print(e)`,
from `<vtr/throw_trace/print.hpp>`, writes the trace to standard error.

The names, files and lines come from the program's `.pdb` file, which `vtr_throw_trace`
has the linker make. Keep that file beside the program. Without it `print` gives each
function as the program's name and the place in it, such as `bakery.exe+0x1f40`, which
`llvm-symbolizer --relative-address --obj=bakery.exe 0x1f40` names at home, where the
`.pdb` is.

A throw that is caught took 2.5 µs with it and 1.7 without. Naming comes on top: Windows'
library for that, DbgHelp, took some 50 ms for the first trace. If your program calls
DbgHelp itself, keep it from doing so while another thread prints: DbgHelp serves one
thread at a time.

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
#include <cstdio>
#include <exception>
#include <initializer_list>
#include <string>
#include <vtr/throw_trace/print.hpp>

static double price_of(const std::string& text) { return std::stod(text); }

static double add_up(std::initializer_list<const char*> prices) {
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
    vtr::throw_trace::print(e);
  }
}
```

<!-- output: examples/throw_trace_windows_first.out -->
```text
std::invalid_argument: invalid stod argument
  #0 std::_Xinvalid_argument at ...
  #1 std::stod at string:...
  #2 price_of at throw_trace_windows_first.cpp:10
  #3 add_up at throw_trace_windows_first.cpp:15
  #4 main at throw_trace_windows_first.cpp:22
...
```

`...` stands for lines and numbers of Microsoft's and Windows' own, which differ between
versions.

An exception that is kept in a `std::exception_ptr` and thrown again later still shows its
first place. In a program that logs with [`log-windows`](../log-windows/USAGE.md), give
`print` a function that logs the line, or the trace comes before what the log still holds.
What has no trace is in [throw-trace's
guide](../../../libraries/core/throw-trace/USAGE.md), and here also a throw inside a DLL
that has a runtime of its own.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

It finds the place, with file and line. It hangs on one version of Microsoft's tools.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- "The C++ runtime as a DLL (`/MD`)" breaks 3: that is what Visual Studio sets for a new
  program. Wanted: a capture for it, or a reason in the message why there is none.
