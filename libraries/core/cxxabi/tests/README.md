# cxxabi tests

The evidence behind the Verification summary in `../README.md`. The mutations are in
`mutations.json` (`tools/mutate.py --spec libraries/core/cxxabi/tests/mutations.json`):
all killed but three, defensive checks no well-formed image reaches, each with its reason.

## On the host

Over hand-written LSDAs (`cxxabi_*_test.cpp`): every header field and encoding, the
call-site search at each boundary, action chains (stop, loop bound, displacements outside
the table), type entries (pc-relative, indirect, catch-all zero), specifications at their
bound, every truncation; the decision for each clause kind, order, foreign exceptions,
forced unwinds and table failures; the slots, memory that a case may refuse, the caught
list, reference counts, dependent exceptions, rethrow, foreign exceptions and the core
check; the text of an uncaught one with control characters and none. `cxxabi_rtti_test`
takes the RTTI case table's answers from libsupc++ and checks them in as
`rtti_expected.hpp`.

## In images

- `unwind_frames_qemu` (`tests/freestanding/unwind_frames.cpp`) throws and catches real
  C++ exceptions on kvm-x86_64, qemu-aarch64, qemu-aarch64-kernel, qemu-riscv32 and
  qemu-cortex-m: by type and base, catch-all, nested try blocks, a throw inside a handler
  and inside a destructor the unwinding runs, rethrow, cleanups, `exception_ptr`, forced
  unwinds, a thrown type-info whose name is an unmerged copy. It checks that three LSDA
  offsets that wrap a 32-bit `size_t` are refused, and runs the RTTI case table
  (`testing/rtti_cases.hpp`, 91 casts, `typeid`s and catches over 11 hierarchies).
- Twelve more images end in their panics: `std::terminate`, a fifth exception with no
  memory left, one too large for a slot with no memory left, each bound of the type-info
  walk, a cast of an object with no vtable, a throw through a frame with no table, one out
  of a `noexcept` function, and two that nobody catches. The first of these prints its
  type and its text on one line, though the text holds a line break and its
  `std::exception` is not at the object's start; the `what()` of the second ends the
  program itself, which ends all the same.
- `freestanding_link_probe` throws and catches in every no-OS preset.
- `throw_causes_qemu` (throw-trace's) nests two `std::throw_with_nested` wraps on all five.
- `throw_lifetime_qemu` (`tests/freestanding/throw_lifetime.cpp`), on all five: forty
  exceptions held while others come and go, each thrown again; one of 1000 bytes; twelve
  handlers inside each other; then every piece of the page heap taken, and small
  exceptions, `std::bad_alloc` and a rethrow still have their slots; at the end nothing is
  left over. Each has its trace throughout.
- `std_errors_qemu` (`tests/freestanding/std_errors.cpp`), on all five: each class of
  `<stdexcept>` caught by itself and by its bases and by no other; a literal kept by its
  address; a text on the stack, in writable data and in the pool's memory copied, shared
  by copies and assignments, given back with the last; and with no memory left the class
  kept, and the answer that its text is missing.
- `guides_qemu` boots the usage guide's coffee machine on kvm-x86_64.
