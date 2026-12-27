# unwind: find a throw's catch and who called whom, without an operating system

A `throw` has to find its `catch`, and a crash should say which functions led to it. On
Linux and Windows the compiler's own library does that. A program that boots on bare
hardware has none, so vtr brings one, and every image built here has it without asking.
You link `vtr::unwind` yourself only to write a tool that reads the same tables, such as a
profiler.

## What you get

In an image, without a call to this library:

- **An exception gets to its handler,** and the destructors on the way run.
  [cxxabi](../cxxabi/USAGE.md) is the other half of that, and says what you can throw.
- **A crash or a panic tells how it came to that,** on the boards that start with UEFI and
  on the Raspberry Pi: below its message, on the same console, it prints the address and
  the name of each function that was running. A crash's trace goes on from the handler
  into the function that failed. On the microcontroller boards the message comes alone.
- **`vtr::platform::print_trace()` prints the same trace anywhere,** on every board, and
  the program goes on. Call it from an interrupt too: it shows what the program was doing
  just then, which is how you find a loop that never ends.

The names come from a table in the image (an x86-64 image of a few routes carries 22 KB of
it). The full names, files and lines come on your desk. Save what the board printed as
`serial.log`, and run `tools/symbolize/symbolize.py coffee.elf serial.log`, with the
`.elf` file that lies next to the image. The log says which build it is from, and the tool
refuses the `.elf` file of another.

The walk allocates nothing and takes no lock, so it also works when the program is in a
bad state. A damaged stack or table ends it. In a small x86-64 image it is 21 KB of code,
whether you throw or not, since vtr's own runtime has a `catch` in it.

[throw-trace](../throw-trace/USAGE.md) keeps the way to each exception that is thrown.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## What then works

This image asks who fills the tank, and then makes coffee from a tank that is not there:

<!-- example: ../../../platforms/x86_64-uefi/demo/guides_panic_demo.cpp#image -->
```cpp
#include <vtr/platform/platform.hpp>

struct tank {
  int liters;
};

void fill(tank& t) {
  t.liters = 2;
  vtr::platform::print_trace(); // who fills it, and when?
}

void make_coffee(const tank* t) {
  if (t->liters == 0)
    vtr::platform::print("no water\n");
}

tank big;
tank* spare = nullptr; // nobody has put one in

int vtr::platform::app_main() noexcept {
  fill(big);
  make_coffee(&big);
  make_coffee(spare);
  return 0;
}
```

The image names each function itself. After `symbolize.py` the output has these parts,
which a test holds:

<!-- expected: ../../../platforms/x86_64-uefi/CMakeLists.txt#guides_panic_qemu -->
```text
vtr::platform::app_main()+0x
fill(tank&)
vtr: null pointer dereference
(interrupted) vtr::platform::app_main()+0x
make_coffee(tank const*)
```

Each function stands in a line with its number, its address and the name the image gives
it, then what `symbolize.py` adds: its full name, file and line. What is `(interrupted)`
was running when the fault or the interrupt came, and the lines after it are its callers.
The compiler may build a function into its caller: the image then names the caller, and
`symbolize.py` prints both in one line, as `inlined into`.

**On 32-bit and 64-bit Arm** the lines after `(interrupted)` can be wrong, when that
function was in its first or last instructions. The trace says so there. On x86-64 and
RISC-V they are exact.

**From an interrupt,** write `VTR_X86_64_INTERRUPT_HOOK(vector, function);` once in your
program, and call `vtr::platform::print_trace()` in the function. The other processors
have the same in their own `interrupt_hook.hpp`. Printing takes milliseconds on a serial
line, and nothing else runs meanwhile.

**For a tool of your own:** the readers of the tables take bytes, not addresses in the
running program, so they work on a file or on a stack that you copied, on any system. Two
formats are covered: `.eh_frame`, for x86-64, 64-bit Arm and 32-bit RISC-V, and
`.ARM.exidx`, for 32-bit Arm. [`unwind_example.cpp`](examples/unwind_example.cpp) finds a
function's entry and steps to its caller. For another process or a core dump on Linux take
elfutils' `libdw`, which also finds the files and the registers for you.

## Where it stands

Grade: **shippable**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

Exceptions, crashes and panics rely on it in every image. A fault inside an interrupt
handler on 64-bit Arm names the function that failed and not its callers, and says so.
