# cxxabi: throw and catch without an operating system

Embedded C++ often comes with a list of what you may not write: no exceptions, no
`dynamic_cast`. The images built here have both, from the first line, and nobody has to
ask for them: vtr brings the C++ runtime that a compiler expects, and links it into every
image. A program on Linux or Windows has its compiler's own and needs nothing from here.

## What you get

What you know from a hosted program works in an image: `throw` and `catch`, by type and by
base class; destructors on the way; `throw;`; `std::exception_ptr`, also across a
`co_await`; `std::throw_with_nested`; `dynamic_cast` and `typeid`. There is nothing to
call and nothing to include.

Nothing comes from the heap. An exception lies in one of a few places that each processor
has from the start, and that is where the limits are:

- **Four exceptions at once** on a processor. One counts until its last handler has ended,
  and until the last `std::exception_ptr` to it is gone. The fifth ends the program with
  `vtr panic: exception pool exhausted`.
- **64 bytes for each.** Throwing something larger ends the program too, with `vtr panic:
  exception object larger than a pool slot`. As members, give it numbers and pointers to
  constant texts, not a buffer.
- **`<stdexcept>` does not compile** in an image, so there is no `std::runtime_error`.
  Derive from `std::exception`, as below, or throw one of
  [core's kinds of failure](../core/USAGE.md#say-which-thing-was-wrong), which have an
  error code.
- **An exception stays on the processor that threw it.** Releasing its
  `std::exception_ptr` on another ends the program.
- **An interrupt handler must not let one out.** Mark it `noexcept`: then one that gets
  out ends the program where it happened.

What nobody catches ends the program with `vtr panic: std::terminate`. That names neither
the type nor its `what()`, so catch in `app_main` what you want to read. On the boards
that start with UEFI and on the Raspberry Pi, the
[addresses of the functions](../unwind/USAGE.md) that led there follow.

It costs about 4 KB of code in an x86-64 image, 21 KB more for
[unwind](../unwind/USAGE.md), which finds the handler, and 768 bytes of memory for each
processor that the image is built for.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## What then works

A coffee machine. Its valve must close whatever happens:

<!-- example: examples/cxxabi_image.cpp#image -->
```cpp
#include <exception>

using say = void (&)(const char*);

struct machine_failed : std::exception {};

struct pump_stuck : machine_failed {
  const char* what() const noexcept override { return "the pump does not turn"; }
};

struct open_valve {
  say print;
  explicit open_valve(say to) : print(to) { print("valve open"); }
  open_valve(const open_valve&) = delete;
  open_valve& operator=(const open_valve&) = delete;
  ~open_valve() { print("valve closed"); }
};

void brew(int pump_turns, say print) {
  const open_valve valve(print);
  if (pump_turns == 0)
    throw pump_stuck();
  print("coffee");
}

void button_pressed(int pump_turns, say print) {
  try {
    brew(pump_turns, print);
  } catch (const machine_failed& e) {
    print(e.what());
  }
}
```

The button is pressed twice, the second time with a pump that is stuck. This is what the
image prints, booted with no operating system under it:

<!-- expected: ../../../platforms/x86_64-uefi/CMakeLists.txt#guides_qemu -->
```text
valve open
coffee
valve closed
valve open
valve closed
the pump does not turn
```

`print` is a parameter only so that this file needs no header of vtr's. Another test boots
the same kinds of throw and catch on all five no-OS targets, 32-bit Arm and RISC-V among
them, and compares 91 casts and catches with what GCC's own runtime answers.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The language works, and vtr's own libraries throw through it. The standard library's
exception classes with a text do not, and the limits are fixed.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `const char* what() const noexcept override { return "the pump does not turn"; }`
  breaks 4: each failure needs a class of its own. Wanted:
  `throw std::runtime_error("the pump does not turn");`.
- "Throwing an object larger than" breaks 4: that is found when it is thrown, by a panic.
  Wanted: a build that fails.
- "`slots_per_core` exceptions in flight" breaks 3: nobody can choose another number for
  an image. Wanted: a setting of the image, where many tasks keep a failure at once.
