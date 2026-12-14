// The Itanium C++ ABI's level I unwinding interface (section 1.6) over the image's own
// tables: what compiler-generated code (`_Unwind_Resume` from a cleanup) and a language
// runtime's throw and personality routine call. Defined by src/abi.cpp in the no-OS
// builds of x86-64, AArch64 and RV32 (a hosted build links the toolchain's unwinder,
// whose names these are); the image's tables come from image.hpp.
//
// Every entry is `noexcept`: the unwinder runs inside a throw. `_Unwind_Resume` does not
// return: when the cleanup phase cannot go on it calls `std::terminate`, the platform's
// panic. The register numbers of `_Unwind_GetGR` and `_Unwind_SetGR` are DWARF numbers; a
// register the architecture's descriptor does not track reads as 0 and is not written.
#pragma once

#include <cstdint>

#include <vtr/unwind/raise.hpp>

#if defined(__x86_64__) || defined(__aarch64__) || (defined(__riscv) && __riscv_xlen == 32)
extern "C" {
using _Unwind_Word = std::uintptr_t; // NOLINT(readability-identifier-naming): the ABI's name

vtr::unwind::reason _Unwind_RaiseException(vtr::unwind::exception_header* exception) noexcept;
[[noreturn]] void _Unwind_Resume(vtr::unwind::exception_header* exception) noexcept;
vtr::unwind::reason _Unwind_Resume_or_Rethrow(vtr::unwind::exception_header* exception) noexcept;
vtr::unwind::reason _Unwind_ForcedUnwind(vtr::unwind::exception_header* exception,
                                         vtr::unwind::stop_function stop, void* argument) noexcept;
// Calls the exception's cleanup with `foreign_exception_caught`, when it has one.
void _Unwind_DeleteException(vtr::unwind::exception_header* exception) noexcept;
vtr::unwind::reason _Unwind_Backtrace(vtr::unwind::trace_function trace, void* argument) noexcept;

_Unwind_Word _Unwind_GetGR(vtr::unwind::context* frame, int index) noexcept;
void _Unwind_SetGR(vtr::unwind::context* frame, int index, _Unwind_Word value) noexcept;
_Unwind_Word _Unwind_GetIP(vtr::unwind::context* frame) noexcept;
// The IP, and in `out_before` whether it is exact (1: the frame a trap frame returns to)
// rather than a return address (0).
_Unwind_Word _Unwind_GetIPInfo(vtr::unwind::context* frame, int* out_before) noexcept;
void _Unwind_SetIP(vtr::unwind::context* frame, _Unwind_Word value) noexcept;
// The frame's stack pointer, as the toolchains' unwinders return it.
_Unwind_Word _Unwind_GetCFA(vtr::unwind::context* frame) noexcept;
_Unwind_Word _Unwind_GetLanguageSpecificData(vtr::unwind::context* frame) noexcept;
_Unwind_Word _Unwind_GetRegionStart(vtr::unwind::context* frame) noexcept;
void* _Unwind_FindEnclosingFunction(void* pc) noexcept;
// Data- and text-relative bases: no DWARF target here uses them; both are 0.
_Unwind_Word _Unwind_GetDataRelBase(vtr::unwind::context* frame) noexcept;
_Unwind_Word _Unwind_GetTextRelBase(vtr::unwind::context* frame) noexcept;
}
#endif
