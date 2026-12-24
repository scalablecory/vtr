# unwind: the way back up the stack, without an operating system

A `throw` has to find its `catch`, and a crash should say which functions led to it. On
Linux and Windows the compiler's own library does that. A program that boots on bare
hardware has none, so vtr brings one, and every image built here has it without asking.
You link `vtr::unwind` yourself only to write a tool that reads the same tables, such as a
profiler.

## What you get

In an image, without a call to this library:

- **An exception gets to its handler,** and the destructors on the way run.
  [cxxabi](../cxxabi/USAGE.md) is the other half of that, and says what you can throw.
- **A panic tells how it came to that,** on the boards that start with UEFI and on the
  Raspberry Pi: below its message, on the same console, it prints the address of each
  function that was running. On the microcontroller boards a panic prints its message
  alone.

The addresses become names, files and lines on your desk. Save what the board printed as
`serial.log`, and run `tools/symbolize/symbolize.py coffee.elf serial.log`, with the
`.elf` file that lies next to the image. The log says which build it is from, and the tool
refuses the `.elf` file of another.

The walk allocates nothing and takes no lock, so it also works when the program is in a
bad state. A damaged stack or table ends it with an error. In a small x86-64 image it is
21 KB of code, whether you throw or not, since vtr's own runtime has a `catch` in it.

[throw-trace](../throw-trace/USAGE.md) keeps the way to each exception that is thrown.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## What then works

This image runs out of water two calls deep:

<!-- expected: ../../../platforms/x86_64-uefi/CMakeLists.txt#guides_panic_qemu -->
```text
vtr panic: the tank is empty
pump_water(int)
make_coffee(int)
app_main()
```

These are the parts that a test holds, of the output after `symbolize.py`. Each of the
three stands in a line with its number, its address, and the file and the line of the
call. The program is
[`guides_panic_demo.cpp`](../../../platforms/x86_64-uefi/demo/guides_panic_demo.cpp).
Its functions are marked `noinline`. Without that the compiler may build one into its
caller, and `symbolize.py` then prints both in one line, as `inlined into`.

**To print the way without a panic,** the same program has this. `_Unwind_Backtrace` calls
a function of yours for each frame, as in GCC, but the types have vtr's names, so a
callback written for `<unwind.h>` does not compile unchanged:

<!-- example: examples/unwind_image.cpp#image -->
```cpp
#include <cstddef>
#include <cstdint>
#include <vtr/unwind/abi.hpp>

// "build ID at 0xSTART". The board's code has it, and no header declares it.
extern "C" std::size_t vtr_image_line(char* out, std::size_t size) noexcept;

struct way {
  void (*print)(const char* format, ...) noexcept;
  unsigned frames = 0;
};

vtr::unwind::reason print_frame(vtr::unwind::context* frame, void* argument) {
  auto& to_here = *static_cast<way*>(argument);
  const std::uintptr_t address = _Unwind_GetIP(frame);
  if (address == 0) // nobody called this one
    return vtr::unwind::reason::end_of_stack;
  to_here.print("#%u 0x%lx\n", to_here.frames++, static_cast<unsigned long>(address));
  return vtr::unwind::reason::no_reason;
}

void print_way_here(way to_here) { // print_way_here({vtr::platform::print})
  char image[96] = {};
  vtr_image_line(image, sizeof image - 1);
  to_here.print("image: %s\n", image);
  _Unwind_Backtrace(print_frame, &to_here);
}
```

Print the `image:` line first. It says where in memory the image lies, and without it
`symbolize.py` has only addresses that mean nothing in the file. `vtr_image_line` is there
on the boards whose panic prints a trace.

**For a tool of your own:** the readers of the tables take bytes, not addresses in the
running program, so they work on a file or on a stack that you copied, on any system. Two
formats are covered: `.eh_frame`, for x86-64, 64-bit Arm and 32-bit RISC-V, and
`.ARM.exidx`, for 32-bit Arm. [`unwind_example.cpp`](examples/unwind_example.cpp) finds a
function's entry and steps to its caller. For another process or a core dump on Linux take
elfutils' `libdw`, which also finds the files and the registers for you.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

Exceptions and panics rely on it in every image. What is missing shows where a backtrace
meets an interrupt, and where you want one yourself.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- "the interrupted code is not reported" breaks 4: on x86-64, 64-bit Arm and RISC-V a
  backtrace from an interrupt handler ends at the handler. Wanted: the code that was
  interrupted too, as on Cortex-M.
- "may report wrong callers" breaks 4: on Cortex-M, when the interrupt came in a
  function's first or last instructions. Wanted: a walk that knows where in the function
  it is.
- `extern "C" std::size_t vtr_image_line(char* out, std::size_t size) noexcept;` breaks 5:
  a program declares a function of the board's by hand. Wanted:
  `vtr::platform::print_trace()`.
