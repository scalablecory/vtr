// Two-phase raise and resume, the language-independent level of the Itanium C++ ABI's
// exception handling (section 1.6, "Throwing an Exception", and 1.6.3, the personality
// routine's actions): a search phase that asks each frame's personality routine whether
// it handles the exception, then a cleanup phase that runs every frame's cleanups up to
// that handler; a forced unwind that asks a stop function instead; and the backtrace.
//
// The engine works on the native architecture only (it calls personality routines
// through the pointers the tables hold). It never jumps: a phase that ends in "install
// this context" returns the registers to install, and the ABI layer (abi.cpp) hands them
// to `vtr_unwind_restore`. Tests drive it over hand-written tables and a stack in an
// array.
//
// The handler frame is told apart by its CFA, which the search phase stores in
// `private_2` and the cleanup phase compares. A landing pad receives the stack pointer
// plus the frame's DW_CFA_GNU_args_size (arguments pushed for the call it lands from).
#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>

#include <vtr/unwind/arch.hpp>
#include <vtr/unwind/frame.hpp>

namespace vtr::unwind {

// _Unwind_Reason_Code, with the ABI's values.
enum class reason : int {
  no_reason = 0,
  foreign_exception_caught = 1,
  fatal_phase2_error = 2,
  fatal_phase1_error = 3,
  normal_stop = 4,
  end_of_stack = 5,
  handler_found = 6,
  install_context = 7,
  continue_unwind = 8,
  failure = 9 // the Arm EHABI's _URC_FAILURE (IHI 0038, 7.2), in place of the fatal codes
};

// _Unwind_Action bits, as the ABI numbers them.
namespace action {
inline constexpr int search_phase = 1;
inline constexpr int cleanup_phase = 2;
inline constexpr int handler_frame = 4;
inline constexpr int force_unwind = 8;
inline constexpr int end_of_stack = 16;
} // namespace action

#if !defined(VTR_UNWIND_EHABI)
struct exception_header;
using exception_cleanup = void (*)(reason, exception_header*) noexcept;

// _Unwind_Exception: the header the language runtime puts before its exception object.
// `private_1` is 0 for a raise and the stop function for a forced unwind; `private_2` is
// the handler frame's CFA, or the stop function's argument. (An EHABI image's header is
// the control block of ehabi_raise.hpp.)
struct alignas(16) exception_header {
  std::uint64_t exception_class = 0;
  exception_cleanup cleanup = nullptr;
  std::uintptr_t private_1 = 0;
  std::uintptr_t private_2 = 0;
};
#endif

#if defined(VTR_UNWIND_DWARF)
// _Unwind_Context: the frame a personality or stop function is called for.
using context = basic_context<native_arch>;

using personality_routine = reason (*)(int version, int actions, std::uint64_t exception_class,
                                       exception_header* exception, context* frame);
using stop_function = reason (*)(int version, int actions, std::uint64_t exception_class,
                                 exception_header* exception, context* frame, void* argument);
using trace_function = reason (*)(context* frame, void* argument);

// What a phase ended with; `install` holds the landing pad's registers when `code` is
// `install_context`.
struct outcome {
  reason code = reason::no_reason;
  registers<native_arch> install{};
};

// The engine over one image's tables, reading memory through `Memory`. `tables` and
// `memory` must outlive it.
template <class Memory>
class engine {
public:
  using word = native_arch::word;

  constexpr engine(const tables<word>& image, const Memory& memory) noexcept
      : tables_(image), memory_(memory) {}

  // The registers of the caller of the frame `own` describes: an ABI entry point
  // captures its own registers and starts from its caller.
  std::expected<registers<native_arch>, error>
  caller_of(const registers<native_arch>& own) const noexcept {
    cursor<native_arch, Memory> c(tables_, memory_, own);
    auto located = c.locate();
    if (!located) {
      return std::unexpected(located.error());
    }
    if (!*located) {
      return std::unexpected(error::no_entry);
    }
    if (auto s = c.step(); !s) {
      return std::unexpected(s.error());
    }
    return c.context().regs;
  }

  // _Unwind_RaiseException from `start`: the search phase, then the cleanup phase.
  outcome raise(exception_header* exception, const registers<native_arch>& start) const noexcept {
    exception->private_1 = 0;
    const reason found = search(exception, start);
    if (found != reason::handler_found) {
      return {.code = found};
    }
    return cleanup(exception, start);
  }

  // The search phase alone: `handler_found` (the handler's CFA in `private_2`),
  // `end_of_stack`, or `fatal_phase1_error`.
  reason search(exception_header* exception, const registers<native_arch>& start) const noexcept {
    cursor<native_arch, Memory> c(tables_, memory_, start);
    for (;;) {
      auto located = c.locate();
      if (!located) {
        return reason::fatal_phase1_error;
      }
      if (!*located) {
        return reason::end_of_stack;
      }
      context& frame = c.context();
      if (frame.personality != 0) {
        const reason r = personality_of(frame)(1, action::search_phase, exception->exception_class,
                                               exception, &frame);
        if (r == reason::handler_found) {
          exception->private_2 = frame.cfa;
          return r;
        }
        if (r != reason::continue_unwind) {
          return reason::fatal_phase1_error;
        }
      }
      if (!c.step()) {
        return reason::fatal_phase1_error;
      }
    }
  }

  // The cleanup phase from `start` to the handler frame `private_2` names:
  // `install_context` with the registers of a cleanup or of the handler, or
  // `fatal_phase2_error` (the stack ended, a table failed, a personality refused, or the
  // handler frame did not install).
  outcome cleanup(exception_header* exception, const registers<native_arch>& start) const noexcept {
    cursor<native_arch, Memory> c(tables_, memory_, start);
    for (;;) {
      auto located = c.locate();
      if (!located || !*located) {
        return {.code = reason::fatal_phase2_error};
      }
      context& frame = c.context();
      const bool handler = frame.cfa == exception->private_2;
      if (frame.personality != 0) {
        const int actions = action::cleanup_phase | (handler ? action::handler_frame : 0);
        const reason r =
            personality_of(frame)(1, actions, exception->exception_class, exception, &frame);
        if (r == reason::install_context) {
          return installed(c);
        }
        if (r != reason::continue_unwind) {
          return {.code = reason::fatal_phase2_error};
        }
      }
      if (handler || !c.step()) {
        return {.code = reason::fatal_phase2_error};
      }
    }
  }

  // _Unwind_ForcedUnwind's walk from `start`: each frame's stop function call, then its
  // personality's, with force_unwind. `end_of_stack` when the stop function lets the
  // walk end; `install_context` when a personality installs a frame.
  outcome forced(exception_header* exception, const registers<native_arch>& start) const noexcept {
    const auto stop = reinterpret_cast<stop_function>(exception->private_1); // NOLINT
    auto* argument = reinterpret_cast<void*>(exception->private_2);          // NOLINT
    cursor<native_arch, Memory> c(tables_, memory_, start);
    for (;;) {
      auto located = c.locate();
      if (!located) {
        return {.code = reason::fatal_phase2_error};
      }
      context& frame = c.context();
      int actions = action::force_unwind | action::cleanup_phase;
      if (!*located) {
        actions |= action::end_of_stack;
      }
      if (stop(1, actions, exception->exception_class, exception, &frame, argument) !=
          reason::no_reason) {
        return {.code = reason::fatal_phase2_error};
      }
      if (!*located) {
        return {.code = reason::end_of_stack};
      }
      if (frame.personality != 0) {
        const reason r =
            personality_of(frame)(1, actions, exception->exception_class, exception, &frame);
        if (r == reason::install_context) {
          return installed(c);
        }
        if (r != reason::continue_unwind) {
          return {.code = reason::fatal_phase2_error};
        }
      }
      if (!c.step()) {
        return {.code = reason::fatal_phase2_error};
      }
    }
  }

  // _Unwind_Resume from `start` (the frame whose landing pad called it): the cleanup
  // phase again for a raise, the forced walk for a forced unwind.
  outcome resume(exception_header* exception, const registers<native_arch>& start) const noexcept {
    return exception->private_1 == 0 ? cleanup(exception, start) : forced(exception, start);
  }

  // _Unwind_Resume_or_Rethrow: a new raise for a raise, the forced walk for a forced
  // unwind.
  outcome resume_or_rethrow(exception_header* exception,
                            const registers<native_arch>& start) const noexcept {
    return exception->private_1 == 0 ? raise(exception, start) : forced(exception, start);
  }

  // _Unwind_Backtrace from `start`: `trace` for each frame, the last one without an FDE
  // included; `end_of_stack`, or `fatal_phase1_error` when `trace` stops the walk or a
  // table fails.
  reason backtrace(trace_function trace, void* argument,
                   const registers<native_arch>& start) const noexcept {
    cursor<native_arch, Memory> c(tables_, memory_, start);
    for (;;) {
      auto located = c.locate();
      if (!located) {
        return reason::fatal_phase1_error;
      }
      if (trace(&c.context(), argument) != reason::no_reason) {
        return reason::fatal_phase1_error;
      }
      if (!*located) {
        return reason::end_of_stack;
      }
      if (!c.step()) {
        return reason::fatal_phase1_error;
      }
    }
  }

  // The start of the function holding `pc`, or 0 (_Unwind_FindEnclosingFunction).
  word enclosing_function(word pc) const noexcept {
    const auto f = find_fde(tables_, pc, memory_);
    return f ? f->pc_begin : 0;
  }

private:
  static personality_routine personality_of(const context& frame) noexcept {
    return reinterpret_cast<personality_routine>(frame.personality); // NOLINT
  }

  // The landing pad's registers, or `fatal_phase2_error` when the walk to it stepped
  // through a frame that saved a register the descriptor does not track: the pad would
  // resume with that register not restored (rows.hpp).
  static outcome installed(const cursor<native_arch, Memory>& c) noexcept {
    if (c.crossed_untracked()) {
      return {.code = reason::fatal_phase2_error};
    }
    const context& frame = c.context();
    outcome out{.code = reason::install_context, .install = frame.regs};
    out.install.value[native_arch::stack_pointer] =
        static_cast<word>(out.install.value[native_arch::stack_pointer] + frame.args_size);
    return out;
  }

  const tables<word>& tables_;
  const Memory& memory_;
};
#endif

} // namespace vtr::unwind

#if defined(VTR_UNWIND_EHABI)
#include <vtr/unwind/ehabi_raise.hpp> // the image's header, context and engine
#endif
