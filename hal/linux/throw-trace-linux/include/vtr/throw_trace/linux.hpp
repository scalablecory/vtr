// throw-trace's capture on Linux: the C++ runtime's throw reached by ELF interposition
// (decision 0107 item 7).
//
// A program linked with `vtr::throw-trace-capture` on Linux defines `__cxa_throw` and
// `__cxa_allocate_exception` itself: the link sets each to throw-trace's capture
// (`__wrap___cxa_throw`, `__wrap___cxa_allocate_exception`, libraries/core/throw-trace's
// src/capture.cpp) and exports it, so the dynamic linker binds every call of them to the
// program's, libstdc++.so's own calls included (its `vector::at` and `operator new`
// throws). This component supplies the capture's other end, `__real___cxa_throw` and
// `__real___cxa_allocate_exception`, which an image's link names with `--wrap`: each
// calls the C++ runtime's definition, found once by `next_definition` and kept.
//
// A sanitizer that intercepts `__cxa_throw` keeps its interceptor: when the program
// carries one (`__interceptor___cxa_throw`, compiler-rt's ASan and TSan, linked into the
// executable), the real throw is made through it, as an uninterposed program's would be;
// libasan.so (GCC) is a shared object, found as the next definition itself.
//
// Lookup and failure: the runtime's definition is resolved at the first call (a throw
// during static initialization included) and kept in an atomic; two threads resolving at
// once store the same value. A program with no other definition of the name (its C++
// runtime linked statically, where the two definitions also collide at link time) cannot
// throw at all: the first throw writes a line to standard error and aborts, never calling
// itself.
#pragma once

namespace vtr::throw_trace::linux_runtime {

// The definition of the function `name` that the program's own would hide: the next one
// after the calling object in the dynamic linker's search order (`dlsym(RTLD_NEXT)`), else
// the first in it (`RTLD_DEFAULT`: an object loaded before the caller's), but never
// `self`, the address the caller's own definition has. nullptr when no other definition is
// loaded. Safe from any thread, at any time after the program's relocation (static
// initialization included); it allocates only as the dynamic linker's lookup does.
[[nodiscard]] void* next_definition(const char* name, const void* self) noexcept;

// next_definition(name, self); when there is none, writes "throw-trace: no C++ runtime
// definition of NAME" and a newline to standard error (with write(2) alone) and aborts:
// what the capture's first throw or allocation does in a program with no runtime to
// forward to (the header comment). Never returns null.
[[nodiscard]] void* definition_or_abort(const char* name, const void* self) noexcept;

} // namespace vtr::throw_trace::linux_runtime
