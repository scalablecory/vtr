# c-functions: memcpy for a program without a C library

You write a program that starts without an operating system, and the linker says
`undefined symbol: memcpy`. You never called it. The compiler did: it makes calls of
`memcpy` and three others out of ordinary code, and expects that somebody has them. This
library has them.

**You may not need it.** A program on one of vtr's boards has them from the board's own
start-up code. So has a program that links a C library made for small machines, such as
newlib or picolibc: take one of those when you want `printf` or `strtol` as well.

## What you get

Link `vtr::c-functions`, and call nothing. It defines `memcpy`, `memmove`, `memset`,
`memcmp`, `bcmp`, `memchr` and `strlen`, and `std::terminate`, where an exception ends
that nobody caught.

- **You pay for what your program calls:** all of them together are about 2 KB on x86-64,
  and 0.3 KB on a Cortex-M.
- **Yours come first.** If your program has a `memcpy` of its own, that one is used.
- **One function is left to you:** `vtr_panic_handler`, where every failed check of vtr's
  ends, and `std::terminate` too. Whether your board then stops, restarts or blinks is not
  for a library to say.
- **They are small, not the fastest.** On a PC a copy of 1500 bytes takes 21 ns, and the C
  library's takes 12.

They are easy to write yourself, and easy to get wrong in one way: a compiler knows the
loop of a `memcpy` when it sees one, and puts a call of `memcpy` in its place. The
function then calls itself until the stack is gone. Here a test reads the compiled code
for that, on each kind of processor.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## What then works

Ordinary code. This file calls no C function by name. Compiled with Clang for an x86-64
image, it needs three of them:

<!-- example: examples/c_functions_needed.cpp -->
```cpp
// A program with no operating system and no C library: ordinary code, which calls one all the same.
#include <array>
#include <cstdint>
#include <string_view>

// The compiler clears `out` with a call of memset.
struct message {
  std::array<char, 500> text;
  std::uint32_t size;
};
message greet(std::string_view name) {
  message out{};
  for (const char c : name.substr(0, out.text.size()))
    out.text[out.size++] = c;
  return out;
}

// The C++ library measures "stick" with strlen, and compares with memcmp.
bool known(std::string_view name) { return name == "vtr" || name == "stick"; }

// Yours to say: what a failed check does, and an exception that nobody catches. Here it stops.
extern "C" [[noreturn]] void vtr_panic_handler(const char*, const char*, unsigned) noexcept {
  for (;;) {
  }
}
```

A whole program with this library is the stick in
[`uefi`'s guide](../../../hal/uefi/USAGE.md#what-then-works), which a test boots.

On a PC the C library has these names, so the library defines nothing there. The same code
has names of its own, with which you can try it:

<!-- example: examples/c_functions_on_pc.cpp -->
```cpp
// The same functions on a PC, by names of their own, as the C library there has the usual ones.
#include <cstdio>
#include <vtr/c_functions/c_functions.hpp>

int main() {
  char text[] = "one two three";
  vtr::c_functions::move(text + 4, text, 9); // the two overlap
  std::puts(text);
  return vtr::c_functions::length(text) == 13 ? 0 : 1;
}
```

<!-- output: examples/c_functions_on_pc.out -->
```text
one one two t
```

## Where it stands

Grade: **shippable**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

Tested for x86-64, 64-bit Arm, Cortex-M and 32-bit RISC-V, and booted on x86-64. Not
there: the rest of the C library, and copies that use what a processor has for them.
