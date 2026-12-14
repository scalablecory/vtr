// The Itanium C++ ABI's level I unwinding interface (section 1.6) over the image's own
// tables: what compiler-generated code (`_Unwind_Resume` from a cleanup) and a language
// runtime's throw and personality routine call. Defined by src/abi.cpp in the no-OS
// builds of x86-64, AArch64 and RV32, and by src/ehabi_abi.cpp in those of 32-bit Arm,
// where the interface is the Arm EHABI's (IHI 0038, section 7: the same names over the
// control block of ehabi_raise.hpp, plus `_Unwind_Complete`, the virtual register set's
// `_Unwind_VRS_*` and the compact model's `__aeabi_unwind_cpp_pr0/1/2`). A hosted build
// links the toolchain's unwinder, whose names these are; the image's tables come from
// image.hpp.
//
// The four entries an exception leaves through (raise, resume, resume-or-rethrow, forced
// unwind) are not `noexcept`: control leaves them as a throw does, by the installed
// context. The distinction matters to GCC's Arm backend, which drops the callee-saved
// register saves of a `noreturn` function it can prove does not throw: a caller built with
// exceptions (src/ehabi_abi.cpp, cxxabi's ABI layer) then keeps its saves, so the frames
// an unwind walks through give back their callers' registers. Every other entry is
// `noexcept`. `_Unwind_Resume` does not return: when the cleanup phase cannot go on it
// calls `std::terminate`, the platform's panic. The register numbers of `_Unwind_GetGR` and `_Unwind_SetGR` are DWARF numbers
// (on Arm, r0 to r15); a register the architecture's descriptor does not track reads as
// 0 and is not written.
#pragma once

#include <cstdint>

#include <vtr/unwind/raise.hpp>

#if defined(VTR_UNWIND_DWARF) || defined(VTR_UNWIND_EHABI)
extern "C" {
using _Unwind_Word = std::uintptr_t; // NOLINT(readability-identifier-naming): the ABI's name

vtr::unwind::reason _Unwind_RaiseException(vtr::unwind::exception_header* exception);
[[noreturn]] void _Unwind_Resume(vtr::unwind::exception_header* exception);
vtr::unwind::reason _Unwind_Resume_or_Rethrow(vtr::unwind::exception_header* exception);
vtr::unwind::reason _Unwind_ForcedUnwind(vtr::unwind::exception_header* exception,
                                         vtr::unwind::stop_function stop, void* argument);
// Calls the exception's cleanup with `foreign_exception_caught`, when it has one.
void _Unwind_DeleteException(vtr::unwind::exception_header* exception) noexcept;
vtr::unwind::reason _Unwind_Backtrace(vtr::unwind::trace_function trace, void* argument) noexcept;

_Unwind_Word _Unwind_GetGR(vtr::unwind::context* frame, int index) noexcept;
void _Unwind_SetGR(vtr::unwind::context* frame, int index, _Unwind_Word value) noexcept;
// The frame's pc (on Arm without the Thumb bit).
_Unwind_Word _Unwind_GetIP(vtr::unwind::context* frame) noexcept;
// The IP, and in `out_before` whether it is exact (1: the frame a trap frame returns to)
// rather than a return address (0; always on Arm).
_Unwind_Word _Unwind_GetIPInfo(vtr::unwind::context* frame, int* out_before) noexcept;
// Sets the pc (on Arm keeping the frame's Thumb bit).
void _Unwind_SetIP(vtr::unwind::context* frame, _Unwind_Word value) noexcept;
// The frame's stack pointer, as the toolchains' unwinders return it.
_Unwind_Word _Unwind_GetCFA(vtr::unwind::context* frame) noexcept;
// The frame's LSDA: on Arm a generic entry's data after its unwinding instructions (0 for
// a compact entry).
_Unwind_Word _Unwind_GetLanguageSpecificData(vtr::unwind::context* frame) noexcept;
_Unwind_Word _Unwind_GetRegionStart(vtr::unwind::context* frame) noexcept;
void* _Unwind_FindEnclosingFunction(void* pc) noexcept;
// Data- and text-relative bases: no target here uses them; both are 0.
_Unwind_Word _Unwind_GetDataRelBase(vtr::unwind::context* frame) noexcept;
_Unwind_Word _Unwind_GetTextRelBase(vtr::unwind::context* frame) noexcept;
}
#endif

#if defined(VTR_UNWIND_EHABI)
extern "C" {
// The language runtime's word that propagation ended in a handler (7.3): nothing here.
void _Unwind_Complete(vtr::unwind::exception_header* exception) noexcept;

// The virtual register set (7.5). Classes, representations and results as the ABI
// numbers them. Only the core class is kept: a VFP or WMMX get or set is
// `not_implemented`; a VFP pop skips the values (the frame then counts as saving
// registers the unwinder does not restore, and no landing pad above it is installed).
enum class _Unwind_VRS_RegClass : int { core = 0, vfp = 1, wmmxd = 3, wmmxc = 4 };
enum class _Unwind_VRS_DataRepresentation : int {
  uint32 = 0,
  vfpx = 1,
  uint64 = 3,
  float32 = 4,
  float64 = 5
};
enum class _Unwind_VRS_Result : int { ok = 0, not_implemented = 1, failed = 2 };

// Core register `regno` (0 to 15) as a 32-bit value through `valuep`.
_Unwind_VRS_Result _Unwind_VRS_Get(vtr::unwind::context* frame, _Unwind_VRS_RegClass regclass,
                                   std::uint32_t regno,
                                   _Unwind_VRS_DataRepresentation representation,
                                   void* valuep) noexcept;
_Unwind_VRS_Result _Unwind_VRS_Set(vtr::unwind::context* frame, _Unwind_VRS_RegClass regclass,
                                   std::uint32_t regno,
                                   _Unwind_VRS_DataRepresentation representation,
                                   void* valuep) noexcept;
// Pops from the virtual sp: for the core class the registers of the low 16 bits of
// `discriminator`; for VFP, `discriminator` is the first register << 16 | the count.
_Unwind_VRS_Result _Unwind_VRS_Pop(vtr::unwind::context* frame, _Unwind_VRS_RegClass regclass,
                                   std::uint32_t discriminator,
                                   _Unwind_VRS_DataRepresentation representation) noexcept;

// The compact model's personality routines (9.2): each unwinds its frame.
vtr::unwind::reason __aeabi_unwind_cpp_pr0(int st, vtr::unwind::exception_header* exception,
                                           vtr::unwind::context* frame) noexcept;
vtr::unwind::reason __aeabi_unwind_cpp_pr1(int st, vtr::unwind::exception_header* exception,
                                           vtr::unwind::context* frame) noexcept;
vtr::unwind::reason __aeabi_unwind_cpp_pr2(int st, vtr::unwind::exception_header* exception,
                                           vtr::unwind::context* frame) noexcept;
}

namespace vtr::unwind {
// Unwinds `frame` by its entry's instructions, as a generic personality routine does to
// leave a frame it does not stop in: `continue_unwind`, or `failure`.
reason unwind_frame(context* frame) noexcept;
} // namespace vtr::unwind
#endif
