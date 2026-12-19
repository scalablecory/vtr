// The C++ ABI entry points the in-tree runtime defines in the no-OS images of x86-64,
// AArch64 and RV32 (decision 0096 item 2): what compiled code calls to throw and catch
// (Itanium C++ ABI, exception handling, 2.4 to 2.5: `__cxa_allocate_exception`,
// `__cxa_throw`, `__cxa_begin_catch`, `__cxa_end_catch`, `__cxa_rethrow`, ...), the
// personality routine its unwind tables name, and the libstdc++ members the standard
// headers leave out of line (`std::exception_ptr`'s, `std::current_exception`,
// `std::rethrow_exception`, `std::uncaught_exceptions`, the standard exception classes'
// destructors and `what()`, `std::type_info`'s virtual members). A hosted build links the
// toolchain's runtime, which defines the same names; this header declares nothing there.
//
// Defined in src/abi.cpp, src/personality.cpp, src/std_exceptions.cpp and
// src/type_info.cpp. Exhaustion panics (`vtr::panic`, the platform's): a thrown object
// larger than `object_capacity`, a full exception pool, a caught stack deeper than
// `caught_depth`, an `exception_ptr` used on a core other than its exception's. A throw
// nothing catches, a rethrow with nothing caught and a call the compiler marked as never
// throwing end in `std::terminate`, the platform's panic.
//
// Context: any code on a core but an interrupt handler (decision 0096 item 6: handlers
// are `noexcept`, and a throw inside one would share the interrupted code's state).
#pragma once

#include <cstddef>
#include <cstdint>
#include <exception>
#include <typeinfo>

#include <vtr/cxxabi/runtime.hpp>
#include <vtr/unwind/abi.hpp>

#if !__STDC_HOSTED__ && (defined(VTR_UNWIND_DWARF) || defined(VTR_UNWIND_EHABI))
#define VTR_CXXABI_RUNTIME 1

namespace __cxxabiv1 { // NOLINT(readability-identifier-naming): the ABI's names
extern "C" {
// Throwing (2.4). __cxa_allocate_exception, __cxa_free_exception and
// __cxa_init_primary_exception are declared by <exception> (libstdc++'s
// bits/cxxabi_init_exception.h) with these signatures.
[[noreturn]] void __cxa_throw(void* object, std::type_info* type, void (*destroy)(void*));
// Catching (2.5). __cxa_end_catch is declared as GCC declares it, without noexcept.
void* __cxa_get_exception_ptr(void* header) noexcept;
void* __cxa_begin_catch(void* header) noexcept;
void __cxa_end_catch();
[[noreturn]] void __cxa_rethrow();
std::type_info* __cxa_current_exception_type() noexcept;
unsigned int __cxa_uncaught_exceptions() noexcept;
// What a landing pad calls when an exception reaches a frame that must not let one
// through (GCC), or an exception specification it breaks: `std::terminate` after
// catching it. No exception leaves it, so it may be nothrow.
[[noreturn]] void __cxa_call_terminate(void* header) noexcept; // NOLINT(noreturn-nothrow)
[[noreturn]] void __cxa_call_unexpected(void* header);
#if defined(VTR_UNWIND_EHABI)
// The end of a cleanup's landing pad (the C++ ABI for the Arm Architecture, IHI 0041:
// GCC and Clang call it where other targets call `_Unwind_Resume`): resumes the exception whose
// cleanup the personality routine installed last on this core.
[[noreturn]] void __cxa_end_cleanup();
#endif
}
} // namespace __cxxabiv1

#if defined(VTR_UNWIND_EHABI)
// The Arm EHABI's signature (IHI 0038, 7.3): the request, the control block, the frame.
extern "C" vtr::unwind::reason __gxx_personality_v0(int state,
                                                    vtr::unwind::exception_header* header,
                                                    vtr::unwind::context* frame) noexcept;
#else
extern "C" vtr::unwind::reason __gxx_personality_v0(int version, int actions,
                                                    std::uint64_t exception_class,
                                                    vtr::unwind::exception_header* header,
                                                    vtr::unwind::context* frame) noexcept;
#endif

namespace vtr::cxxabi {

// The running core's exception state (the platform's `vtr_cpu_index()` picks it when the
// toolchain builds more than one core, VTR_ALLOC_MAX_CPUS).
core_state& this_core_state() noexcept;
// Explicit static runtime compositions encode capacity in the accessor's symbol.
// Only capacities supplied by the selected runtime archive are linkable.
template <std::size_t Capacity>
basic_core_state<Capacity>& configured_core_state() noexcept;
// A native exception's unwind cleanup (the header's `cleanup`): a foreign runtime that
// caught it lets it go (Itanium 2.4.2); any other reason terminates.
void native_cleanup(unwind::reason why, unwind::exception_header* header) noexcept;
// After a raise that returned (nothing catches, or the unwind failed): the exception is
// caught, as std::terminate's handler may look at it, and the program ends (2.4.4). No
// exception leaves it.
// NOLINTNEXTLINE(noreturn-nothrow)
[[noreturn]] void unhandled(core_state& state, unwind::exception_header* header) noexcept;
// The section the image's LSDAs are in: .gcc_except_table, through the linker script's
// `__gcc_except_table_start` and `__gcc_except_table_end` (tools/image-builder/uefi.ld,
// platforms/aarch64-kernel/kernel.ld, platforms/riscv32-virt/link.ld); on 32-bit Arm
// .ARM.extab, where each follows its function's unwinding instructions (`__extab_start`
// and `__extab_end`: platforms/mps2-an505/link.ld, platforms/rp2350-gpsdo-hat/link.ld).
unwind::section<unwind::native_arch::word> except_table() noexcept;
#if defined(VTR_UNWIND_EHABI)
// The exception whose cleanup the personality routine is installing goes on this core's
// stack of cleanups in progress, which `__cxa_end_cleanup` pops; false when it is full
// (`caught_depth` entries: the caller fails the unwind).
bool begin_cleanup(unwind::exception_header* header) noexcept;
#endif

} // namespace vtr::cxxabi
#endif
