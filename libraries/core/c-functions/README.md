# c-functions

Status: experimental (0.1.0). Decision 0265.

Names: target `vtr::c-functions`, include `<vtr/c_functions/...>`, namespace
`vtr::c_functions`.

What compiled code calls of a C library, for a program without one: `memcpy`, `memmove`,
`memset`, `memcmp`, `bcmp`, `memchr` and `strlen`, and `std::terminate` as a panic. It is
for a program without an operating system that has no platform of vtr's under it. It is no
C library: there is no `printf`, no `malloc` and no `strcpy`. [USAGE.md](USAGE.md) shows
it in use.

- Small and portable: a word at a time, no assembly.
- Weak names in a static library: what a program defines itself is not replaced, and what
  it does not call is not linked.
- Compiled so that no loop in it becomes a call of itself.
- On a machine with an operating system it defines none of the names.

API: link the target. `vtr/c_functions/c_functions.hpp` has the same code under names of
its own, for a test on any machine.

Untrusted input: none (memory and sizes from the program itself).
Footprint gate: `c-functions_footprint`.

## Ownership, cancellation, allocation

Nothing is kept, and nothing allocates, waits or throws.

- The contracts are C's (ISO C 7.26), but that a pointer may be null when the size is 0.
- `std::terminate` calls `vtr_panic_handler`, which every program of vtr's has to define:
  what a failed check does is the program's to say.

## Limits and frames

No coroutines, and no memory but the stack. Bytes of code for all of it, of which a
program links what it calls: 2,213 for x86-64 and 318 for a Cortex-M (as `llvm-nm-20 -S`
says of the library in the presets `kvm-x86_64` and `qemu-cortex-m`).

## Known hazards

- **A file of your own with these functions** has to be compiled as this one is. Without
  `-fno-builtin`, and with GCC `-fno-tree-loop-distribute-patterns` as well, a compiler
  may turn the loop in a `memcpy` into a call of `memcpy`, which then never returns.

## Not supported

- The rest of the C library.
- Copies as fast as a processor can. The platforms of vtr have their own, faster ones on
  x86-64, and keep them.
- Sanitizers in an image: their functions of the same names are not here.

## Verification

- `c_functions_test` (7 cases): every size up to some words at every offset of both
  pointers, overlaps in both directions, bytes beside the range untouched, C's own answers
  beside ours. With the flags of the library, so that it looks at our loops.
- `c_functions_no_calls`, on every preset without an operating system: the object code
  defines the seven names, and refers to none of them.
- `guides_uefi_qemu` (`platforms/x86_64-uefi`): a whole program with it, booted.
- Mutations, two of the compiler's flags among them: `tests/mutations.json`.

## Benchmarks

`benchmarks/c_functions_bench.cpp` (`c_functions_bench`): 2026-12-26, AMD Ryzen 9 5950X
under WSL2, linux-clang (clang 20, optimized), not pinned, under the measurement lock at a
1-minute load of 5.22 to 5.81, `tools/bench/collect.py --runs 5`. On a PC, where the
compiler may use vector registers; an image may be compiled without them.

| | here, ns | the C library's, ns |
|---|---|---|
| copy 16 bytes | 1.2 | 2.8 |
| copy 1500 bytes | 20.9 | 12.4 |
| compare 1500 equal bytes | 43.4 | not measured |
