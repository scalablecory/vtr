// The Arm EHABI's unwinding interface (abi.hpp) over the image's index (image.hpp), the
// engine of ehabi_raise.hpp and the register save and restore of hal/cortex_m. A
// backtrace from an exception handler crosses into the code it interrupted
// (ehabi_exception.hpp).
//
// Each entry point captures its own registers and starts from its caller, as src/abi.cpp
// does for DWARF. The compact model's routines are defined here, so the image's index
// entries (which name `__aeabi_unwind_cpp_pr0`) link them with the unwinder; a platform's
// weak stand-ins (platforms/mps2-an505/src/runtime.cpp) give way to them.
#include <cstdint>
#include <cstring>
#include <exception>

#include <vtr/unwind/abi.hpp>
#include <vtr/unwind/image.hpp>

namespace {

using vtr::unwind::arm;
using vtr::unwind::context;
using vtr::unwind::direct_memory;
using vtr::unwind::exception_header;
using vtr::unwind::reason;
using vtr::unwind::registers;
namespace ehabi = vtr::unwind::ehabi;
using word = arm::word;

// The routines the index names: the compact ones by index, a generic one by address.
struct native_dispatch {
  reason operator()(int st, exception_header* exception, context* frame) const noexcept {
    if (frame->frame.kind == ehabi::model::generic) {
      const auto routine = reinterpret_cast<vtr::unwind::personality_routine>( // NOLINT
          static_cast<std::uintptr_t>(frame->frame.personality));
      return routine(st, exception, frame);
    }
    switch (frame->frame.personality_index) {
    case 0:
      return __aeabi_unwind_cpp_pr0(st, exception, frame);
    case 1:
      return __aeabi_unwind_cpp_pr1(st, exception, frame);
    default:
      return __aeabi_unwind_cpp_pr2(st, exception, frame);
    }
  }
};

using native_engine = ehabi::engine<native_dispatch>;

// A backtrace crosses the image's own exception frames (it walks from inside the
// handler, so the process stack pointer read here is the one the frame was pushed to).
struct native_exception_frames {
  bool operator()(registers<arm>& regs) const noexcept {
    const direct_memory<word> memory;
    const word process_sp = (regs.pc & (1U << 2)) != 0 ? vtr_unwind_process_stack() : 0;
    return ehabi::interrupted_frame(regs, process_sp, memory);
  }
};

// Installs `out` when it says so; otherwise returns its code.
reason finish(const ehabi::outcome& out) {
  if (out.code == reason::install_context) {
    vtr_unwind_restore(&out.install);
  }
  return out.code;
}

reason compact(int st, context* frame) noexcept {
  const auto tables = vtr::unwind::image_tables();
  const direct_memory<word> memory;
  return ehabi::compact_personality(st, tables, *frame, memory);
}

} // namespace

namespace vtr::unwind {

reason unwind_frame(context* frame) noexcept {
  const auto tables = image_tables();
  const direct_memory<word> memory;
  return ehabi::unwind_frame(tables, *frame, memory);
}

} // namespace vtr::unwind

extern "C" {

[[gnu::noinline]] reason _Unwind_RaiseException(exception_header* exception) {
  registers<arm> own;
  vtr_unwind_capture(&own);
  const auto tables = vtr::unwind::image_tables();
  const native_dispatch routines;
  const native_engine e(tables, routines);
  const auto start = e.caller_of(own);
  if (!start) {
    return reason::failure;
  }
  return finish(e.raise(*exception, *start));
}

[[gnu::noinline]] void _Unwind_Resume(exception_header* exception) {
  registers<arm> own;
  vtr_unwind_capture(&own);
  const auto tables = vtr::unwind::image_tables();
  const native_dispatch routines;
  const native_engine e(tables, routines);
  if (const auto start = e.caller_of(own)) {
    (void)finish(e.resume(*exception, *start));
  }
  std::terminate();
}

[[gnu::noinline]] reason _Unwind_Resume_or_Rethrow(exception_header* exception) {
  registers<arm> own;
  vtr_unwind_capture(&own);
  const auto tables = vtr::unwind::image_tables();
  const native_dispatch routines;
  const native_engine e(tables, routines);
  const auto start = e.caller_of(own);
  if (!start) {
    return reason::failure;
  }
  return finish(e.resume_or_rethrow(*exception, *start));
}

[[gnu::noinline]] reason _Unwind_ForcedUnwind(exception_header* exception,
                                              vtr::unwind::stop_function stop, void* argument) {
  registers<arm> own;
  vtr_unwind_capture(&own);
  const auto tables = vtr::unwind::image_tables();
  const native_dispatch routines;
  const native_engine e(tables, routines);
  const auto start = e.caller_of(own);
  if (!start) {
    return reason::failure;
  }
  return finish(e.forced(*exception, stop, argument, *start));
}

void _Unwind_Complete(exception_header* /*exception*/) noexcept {}

void _Unwind_DeleteException(exception_header* exception) noexcept {
  if (exception->cleanup != nullptr) {
    exception->cleanup(reason::foreign_exception_caught, exception);
  }
}

[[gnu::noinline]] reason _Unwind_Backtrace(vtr::unwind::trace_function trace,
                                           void* argument) noexcept {
  registers<arm> own;
  vtr_unwind_capture(&own);
  const auto tables = vtr::unwind::image_tables();
  const native_dispatch routines;
  const native_engine e(tables, routines);
  const auto start = e.caller_of(own);
  if (!start) {
    return reason::failure;
  }
  return e.backtrace(trace, argument, *start, native_exception_frames{});
}

reason __aeabi_unwind_cpp_pr0(int st, exception_header* /*exception*/, context* frame) noexcept {
  return compact(st, frame);
}
reason __aeabi_unwind_cpp_pr1(int st, exception_header* /*exception*/, context* frame) noexcept {
  return compact(st, frame);
}
reason __aeabi_unwind_cpp_pr2(int st, exception_header* /*exception*/, context* frame) noexcept {
  return compact(st, frame);
}

_Unwind_VRS_Result _Unwind_VRS_Get(context* frame, _Unwind_VRS_RegClass regclass,
                                   std::uint32_t regno,
                                   _Unwind_VRS_DataRepresentation representation,
                                   void* valuep) noexcept {
  if (regclass != _Unwind_VRS_RegClass::core) {
    return _Unwind_VRS_Result::not_implemented;
  }
  if (regno > arm::program_counter || representation != _Unwind_VRS_DataRepresentation::uint32) {
    return _Unwind_VRS_Result::failed;
  }
  const word value = regno == arm::program_counter ? frame->regs.pc : frame->regs.value[regno];
  std::memcpy(valuep, &value, sizeof(value));
  return _Unwind_VRS_Result::ok;
}

_Unwind_VRS_Result _Unwind_VRS_Set(context* frame, _Unwind_VRS_RegClass regclass,
                                   std::uint32_t regno,
                                   _Unwind_VRS_DataRepresentation representation,
                                   void* valuep) noexcept {
  if (regclass != _Unwind_VRS_RegClass::core) {
    return _Unwind_VRS_Result::not_implemented;
  }
  if (regno > arm::program_counter || representation != _Unwind_VRS_DataRepresentation::uint32) {
    return _Unwind_VRS_Result::failed;
  }
  word value = 0;
  std::memcpy(&value, valuep, sizeof(value));
  (regno == arm::program_counter ? frame->regs.pc : frame->regs.value[regno]) = value;
  return _Unwind_VRS_Result::ok;
}

_Unwind_VRS_Result _Unwind_VRS_Pop(context* frame, _Unwind_VRS_RegClass regclass,
                                   std::uint32_t discriminator,
                                   _Unwind_VRS_DataRepresentation representation) noexcept {
  if (regclass == _Unwind_VRS_RegClass::core) {
    if (representation != _Unwind_VRS_DataRepresentation::uint32 || discriminator > 0xffffU) {
      return _Unwind_VRS_Result::failed;
    }
    bool pc_set = false;
    const direct_memory<word> memory;
    return ehabi::pop_core(frame->regs, discriminator, memory, pc_set) ? _Unwind_VRS_Result::ok
                                                                       : _Unwind_VRS_Result::failed;
  }
  if (regclass != _Unwind_VRS_RegClass::vfp) {
    return _Unwind_VRS_Result::not_implemented;
  }
  const std::uint32_t first = discriminator >> 16;
  const std::uint32_t count = discriminator & 0xffffU;
  const bool fstmx = representation == _Unwind_VRS_DataRepresentation::vfpx;
  if ((!fstmx && representation != _Unwind_VRS_DataRepresentation::float64) ||
      first + count > (fstmx ? 16U : 32U)) {
    return _Unwind_VRS_Result::failed;
  }
  word& sp = frame->regs.value[arm::stack_pointer];
  sp = static_cast<word>(sp + 8 * count + (fstmx ? 4U : 0U));
  frame->untracked_saved = true;
  return _Unwind_VRS_Result::ok;
}

_Unwind_Word _Unwind_GetGR(context* frame, int index) noexcept {
  word value = 0;
  if (index < 0 ||
      _Unwind_VRS_Get(frame, _Unwind_VRS_RegClass::core, static_cast<std::uint32_t>(index),
                      _Unwind_VRS_DataRepresentation::uint32, &value) != _Unwind_VRS_Result::ok) {
    return 0;
  }
  return value;
}

void _Unwind_SetGR(context* frame, int index, _Unwind_Word value) noexcept {
  word v = static_cast<word>(value);
  if (index >= 0) {
    (void)_Unwind_VRS_Set(frame, _Unwind_VRS_RegClass::core, static_cast<std::uint32_t>(index),
                          _Unwind_VRS_DataRepresentation::uint32, &v);
  }
}

_Unwind_Word _Unwind_GetIP(context* frame) noexcept { return frame->regs.pc & ~word{1}; }

_Unwind_Word _Unwind_GetIPInfo(context* frame, int* out_before) noexcept {
  *out_before = frame->interrupted ? 1 : 0; // an interrupted pc is not a return address
  return _Unwind_GetIP(frame);
}

void _Unwind_SetIP(context* frame, _Unwind_Word value) noexcept {
  frame->regs.pc = static_cast<word>(value) | (frame->regs.pc & word{1});
}

_Unwind_Word _Unwind_GetCFA(context* frame) noexcept {
  return frame->regs.value[arm::stack_pointer];
}

_Unwind_Word _Unwind_GetLanguageSpecificData(context* frame) noexcept {
  return frame->located && frame->frame.kind == ehabi::model::generic ? frame->frame.data : 0;
}

_Unwind_Word _Unwind_GetRegionStart(context* frame) noexcept {
  return frame->located ? frame->frame.fnstart : 0;
}

void* _Unwind_FindEnclosingFunction(void* pc) noexcept {
  const auto tables = vtr::unwind::image_tables();
  const native_dispatch routines;
  const native_engine e(tables, routines);
  return reinterpret_cast<void*>( // NOLINT(performance-no-int-to-ptr)
      static_cast<std::uintptr_t>(
          e.enclosing_function(static_cast<word>(reinterpret_cast<std::uintptr_t>(pc)))));
}

_Unwind_Word _Unwind_GetDataRelBase(context* /*frame*/) noexcept { return 0; }
_Unwind_Word _Unwind_GetTextRelBase(context* /*frame*/) noexcept { return 0; }
}
