// The level I unwinding interface (abi.hpp) over the image's tables and the register
// save and restore pair of the architecture's hal/ component.
//
// Each entry point captures its own registers and starts from its caller, so the walk
// never depends on how this file was compiled beyond its own unwind entries
// (-funwind-tables, the toolchain files). The captured frame stays live until a context
// is installed, which abandons it.
#include <cstdint>
#include <exception>

#include <vtr/unwind/abi.hpp>
#include <vtr/unwind/image.hpp>

namespace {

using vtr::unwind::context;
using vtr::unwind::direct_memory;
using vtr::unwind::engine;
using vtr::unwind::exception_header;
using vtr::unwind::native_arch;
using vtr::unwind::outcome;
using vtr::unwind::reason;
using vtr::unwind::registers;
using word = native_arch::word;

// Installs `out` when it says so; otherwise returns its code.
reason finish(const outcome& out) noexcept {
  if (out.code == reason::install_context) {
    vtr_unwind_restore(&out.install);
  }
  return out.code;
}

} // namespace

extern "C" {

[[gnu::noinline]] reason _Unwind_RaiseException(exception_header* exception) noexcept {
  registers<native_arch> own;
  vtr_unwind_capture(&own);
  const auto tables = vtr::unwind::image_tables();
  const direct_memory<word> memory;
  const engine<direct_memory<word>> e(tables, memory);
  const auto start = e.caller_of(own);
  if (!start) {
    return reason::fatal_phase1_error;
  }
  return finish(e.raise(exception, *start));
}

[[gnu::noinline]] void _Unwind_Resume(exception_header* exception) noexcept {
  registers<native_arch> own;
  vtr_unwind_capture(&own);
  const auto tables = vtr::unwind::image_tables();
  const direct_memory<word> memory;
  const engine<direct_memory<word>> e(tables, memory);
  if (const auto start = e.caller_of(own)) {
    (void)finish(e.resume(exception, *start));
  }
  std::terminate();
}

[[gnu::noinline]] reason _Unwind_Resume_or_Rethrow(exception_header* exception) noexcept {
  registers<native_arch> own;
  vtr_unwind_capture(&own);
  const auto tables = vtr::unwind::image_tables();
  const direct_memory<word> memory;
  const engine<direct_memory<word>> e(tables, memory);
  const auto start = e.caller_of(own);
  if (!start) {
    return reason::fatal_phase2_error;
  }
  return finish(e.resume_or_rethrow(exception, *start));
}

[[gnu::noinline]] reason _Unwind_ForcedUnwind(exception_header* exception,
                                              vtr::unwind::stop_function stop,
                                              void* argument) noexcept {
  registers<native_arch> own;
  vtr_unwind_capture(&own);
  exception->private_1 = reinterpret_cast<std::uintptr_t>(stop);     // NOLINT
  exception->private_2 = reinterpret_cast<std::uintptr_t>(argument); // NOLINT
  const auto tables = vtr::unwind::image_tables();
  const direct_memory<word> memory;
  const engine<direct_memory<word>> e(tables, memory);
  const auto start = e.caller_of(own);
  if (!start) {
    return reason::fatal_phase2_error;
  }
  return finish(e.forced(exception, *start));
}

void _Unwind_DeleteException(exception_header* exception) noexcept {
  if (exception->cleanup != nullptr) {
    exception->cleanup(reason::foreign_exception_caught, exception);
  }
}

[[gnu::noinline]] reason _Unwind_Backtrace(vtr::unwind::trace_function trace,
                                           void* argument) noexcept {
  registers<native_arch> own;
  vtr_unwind_capture(&own);
  const auto tables = vtr::unwind::image_tables();
  const direct_memory<word> memory;
  const engine<direct_memory<word>> e(tables, memory);
  const auto start = e.caller_of(own);
  if (!start) {
    return reason::fatal_phase1_error;
  }
  return e.backtrace(trace, argument, *start);
}

_Unwind_Word _Unwind_GetGR(context* frame, int index) noexcept {
  const std::size_t column = native_arch::column(static_cast<std::uint64_t>(index));
  return column < native_arch::columns ? frame->regs.value[column] : 0;
}

void _Unwind_SetGR(context* frame, int index, _Unwind_Word value) noexcept {
  const std::size_t column = native_arch::column(static_cast<std::uint64_t>(index));
  if (column < native_arch::columns) {
    frame->regs.value[column] = static_cast<word>(value);
  }
}

_Unwind_Word _Unwind_GetIP(context* frame) noexcept { return frame->regs.pc; }

_Unwind_Word _Unwind_GetIPInfo(context* frame, int* out_before) noexcept {
  *out_before = frame->exact_pc ? 1 : 0;
  return frame->regs.pc;
}

void _Unwind_SetIP(context* frame, _Unwind_Word value) noexcept {
  frame->regs.pc = static_cast<word>(value);
}

_Unwind_Word _Unwind_GetCFA(context* frame) noexcept {
  return frame->regs.value[native_arch::stack_pointer];
}

_Unwind_Word _Unwind_GetLanguageSpecificData(context* frame) noexcept { return frame->lsda; }

_Unwind_Word _Unwind_GetRegionStart(context* frame) noexcept { return frame->region_start; }

void* _Unwind_FindEnclosingFunction(void* pc) noexcept {
  const auto tables = vtr::unwind::image_tables();
  const direct_memory<word> memory;
  const engine<direct_memory<word>> e(tables, memory);
  return reinterpret_cast<void*>( // NOLINT(performance-no-int-to-ptr)
      static_cast<std::uintptr_t>(
          e.enclosing_function(static_cast<word>(reinterpret_cast<std::uintptr_t>(pc)))));
}

_Unwind_Word _Unwind_GetDataRelBase(context* /*frame*/) noexcept { return 0; }
_Unwind_Word _Unwind_GetTextRelBase(context* /*frame*/) noexcept { return 0; }
}
