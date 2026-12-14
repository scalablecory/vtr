// The Arm EHABI's language-independent unwinding (IHI 0038, section 7): the unwinding
// control block, the context a personality routine sees, the compact model's routines'
// work (9.2, frames with no descriptors), and the engine that runs a raise's two phases,
// a resume after a cleanup, a forced unwind and a backtrace over the index (ehabi.hpp).
//
// The ABI's split differs from the Itanium one (raise.hpp): the personality routine of
// each frame unwinds the frame itself (it runs the frame's unwinding instructions on the
// virtual register set) and returns `continue_unwind`, or stops at the frame with
// `handler_found` (the search phase) or `install_context` (the cleanup phase). The engine finds
// each frame's entry, fills the control block's `pr_cache`, calls the routine through a `Dispatch`
// policy (the image calls the routines the tables name; a test scripts them), and checks
// that each frame moved the walk. It never jumps: an installed context is returned, and
// the ABI layer (src/ehabi_abi.cpp) hands it to `vtr_unwind_restore`.
//
// The end of the stack is a pc of 0, a pc no index entry covers (below the first
// function), an EXIDX_CANTUNWIND entry, or an exception return value: an EXC_RETURN or
// FNC_RETURN in lr (pc 0xfe000000 and up, which the M profile reserves for them) means
// the frame below was entered by the hardware's exception or Secure-call entry, whose
// stacked frame no table describes. A raise, a cleanup, a resume and a forced unwind
// never cross one: an exception that reaches it is unhandled. A backtrace crosses an
// EXC_RETURN through its `exception_frames` policy (ehabi_exception.hpp) into the
// interrupted code, and ends at a FNC_RETURN and at an EXC_RETURN the policy refuses.
// Every walk is bounded by `max_frames` frames; a frame whose routine leaves the stack
// pointer and the pc unchanged is `malformed` (the walk fails rather than loops).
//
// The engine's use of the control block: `unwinder_cache` words 0 and 1 hold a forced
// unwind's stop function and its argument (0: a raise), word 2 the stack pointer of the
// frame whose cleanup was last installed, which `resume` walks back to (a stack pointer
// names one frame of a walk: each frame below a caller lowers it, saving at least lr; the
// function start does not, as a cleanup may run in the function's cold part);
// `barrier_cache.sp` is the handler frame's stack pointer, which the personality routine
// sets in the search phase and compares in the cleanup phase (the ABI's protocol), and
// which the engine checks a cleanup-phase frame did not pass.
#pragma once

#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <expected>

#include <vtr/unwind/arch.hpp>
#include <vtr/unwind/ehabi.hpp>
#include <vtr/unwind/ehabi_exception.hpp>
#include <vtr/unwind/ehabi_instructions.hpp>
#include <vtr/unwind/frame.hpp>
#include <vtr/unwind/raise.hpp>

namespace vtr::unwind::ehabi {

struct control_block;
using control_cleanup = void (*)(reason, control_block*) noexcept;

// _Unwind_Control_Block (7.2): the header the language runtime puts before its exception
// object. Its layout is the ABI's on 32-bit Arm (88 bytes, 8-aligned); on a 64-bit host,
// where tests build it, its words are pointer-sized. `exception_class` holds the ABI's
// char[8] (a runtime compares it as the 8 bytes it stored).
struct alignas(8) control_block {
  // The unwinder's own words (this engine's use: the header comment).
  struct unwinder_words {
    std::array<std::uintptr_t, 5> reserved{};
  };
  // What the search phase's personality routine leaves for the cleanup phase: the
  // handler frame's sp, and five words of its own.
  struct barrier_words {
    std::uintptr_t sp = 0;
    std::array<std::uintptr_t, 5> bitpattern{};
  };
  // A personality routine's words across a cleanup and the resume after it.
  struct cleanup_words {
    std::array<std::uintptr_t, 4> bitpattern{};
  };
  // What the unwinder tells a personality routine about the frame it is called for.
  struct personality_words {
    std::uintptr_t fnstart = 0;
    std::uintptr_t ehtp = 0;       // the frame's table entry
    std::uintptr_t additional = 0; // bit 0: the entry sits inline in the index
    std::uintptr_t reserved1 = 0;
  };

  std::uint64_t exception_class = 0;
  control_cleanup cleanup = nullptr;
  unwinder_words unwinder_cache{};
  barrier_words barrier_cache{};
  cleanup_words cleanup_cache{};
  personality_words pr_cache{};
};
#if defined(VTR_UNWIND_EHABI)
static_assert(sizeof(control_block) == 88, "the ABI's _Unwind_Control_Block");
#endif

// _Unwind_State (7.3): what the unwinder asks of a personality routine. The low two bits
// are the request; the rest are flags.
namespace state {
inline constexpr int virtual_unwind_frame = 0;  // search: does the frame handle it?
inline constexpr int unwind_frame_starting = 1; // cleanup: run the frame's cleanup or handler
inline constexpr int unwind_frame_resume = 2;   // cleanup, after the frame's cleanup ran
inline constexpr int action_mask = 3;
inline constexpr int force_unwind = 8;  // a forced unwind (or, with a search: just unwind it)
inline constexpr int end_of_stack = 16; // to a stop function: the walk reached the end
} // namespace state

// _Unwind_Context: one frame as the unwinder stands in it. `regs` are its registers at
// its call site; a personality routine changes them by unwinding the frame (its caller's
// then) or by setting a landing pad's.
struct context {
  registers<arm> regs;
  entry frame; // the frame's index entry; valid when `located`
  bool located = false;
  bool untracked_saved = false; // unwinding it skipped floating-point registers
  // The pc is where an exception interrupted the frame (a backtrace crossed its stacked
  // frame), not a return address: its entry is looked up at the pc, not the pc - 1.
  bool interrupted = false;
};

// Where `locate` found a frame: at its index entry, at the end of the stack, or at an
// EXC_RETURN in its pc (the frame below was interrupted; only a backtrace goes on).
enum class position : std::uint8_t { entry, end, exception_return };

// The callbacks are `noexcept`, as the routines are: the engine is built with exceptions
// in an image (abi.hpp) and calls them from `noexcept` code, where a call that may throw
// would need a terminate handler, and with it the C++ personality routine.
using stop_function = reason (*)(int version, int states, std::uint64_t exception_class,
                                 control_block* exception, context* frame, void* argument) noexcept;
using trace_function = reason (*)(context* frame, void* argument) noexcept;

// What a phase ended with; `install` holds the landing pad's registers when `code` is
// `install_context`.
struct outcome {
  reason code = reason::no_reason;
  registers<arm> install{};
};

// Calls a frame's personality routine: the compact model's by index, a generic one by
// address (src/ehabi_abi.cpp), or a test's script.
template <class D>
concept dispatch = requires(const D& d, int st, control_block* ucb, context* frame) {
  { d(st, ucb, frame) } -> std::same_as<reason>;
};

// Unwinds `frame` by its entry's instructions (what the compact routines, and a generic
// routine that keeps GCC's layout, do to leave a frame): `continue_unwind`, or `failure`
// when the instructions are corrupt, refuse, or pop from memory the policy refuses.
template <class Memory>
constexpr reason unwind_frame(const tables& tabs, context& frame, const Memory& memory) noexcept {
  const auto done = execute(tabs, frame.frame, frame.regs, memory);
  if (!done || done->refused) {
    return reason::failure;
  }
  frame.untracked_saved = frame.untracked_saved || done->untracked_saved;
  return reason::continue_unwind;
}

// __aeabi_unwind_cpp_pr0, pr1 and pr2 for a frame (9.2): every request unwinds it. A pr1 or
// pr2 entry with descriptors (cleanups, catch clauses or exception specifications, which
// GCC and Clang never emit; Arm's own compilers did) fails, but for a request only to
// unwind (`virtual_unwind_frame` with `force_unwind`: a backtrace), which passes them.
template <class Memory>
constexpr reason compact_personality(int st, const tables& tabs, context& frame,
                                     const Memory& memory) noexcept {
  if (frame.frame.kind != model::compact) {
    return reason::failure;
  }
  const bool only_unwind =
      (st & state::action_mask) == state::virtual_unwind_frame && (st & state::force_unwind) != 0;
  if (frame.frame.personality_index != 0 && !only_unwind) {
    const auto first = word_at(tabs.extab, frame.frame.data);
    if (!first || *first != 0) {
      return reason::failure; // descriptors (or a list cut short)
    }
  }
  return unwind_frame(tabs, frame, memory);
}

// The engine over one image's tables. `image` and `routines` must outlive it.
template <dispatch Dispatch>
class engine {
public:
  constexpr engine(const tables& image, const Dispatch& routines) noexcept
      : tables_(image), dispatch_(routines) {}

  // Finds the entry of the frame `frame` stands in (`position::entry`, and `located`).
  constexpr std::expected<position, error> locate(context& frame) const noexcept {
    frame.located = false;
    frame.untracked_saved = false;
    const word pc = frame.regs.pc & ~word{1};
    if (exception_return(frame.regs.pc)) {
      return frame.regs.pc >= 0xff000000U ? position::exception_return : position::end;
    }
    if (pc == 0) {
      return position::end;
    }
    const auto found = find_entry(tables_, frame.interrupted ? pc : static_cast<word>(pc - 1));
    if (!found) {
      return std::unexpected(found.error());
    }
    if (!*found || (*found)->kind == model::cant_unwind) {
      return position::end;
    }
    frame.frame = **found;
    frame.located = true;
    return position::entry;
  }

  // The registers of the caller of the frame `own` describes: an ABI entry point
  // captures its own registers and starts from its caller.
  constexpr std::expected<registers<arm>, error>
  caller_of(const registers<arm>& own) const noexcept {
    context frame = standing_at(own);
    const auto located = locate(frame);
    if (!located) {
      return std::unexpected(located.error());
    }
    if (*located != position::entry) {
      return std::unexpected(error::no_entry);
    }
    control_block scratch{};
    if (auto moved = advance(frame, scratch); !moved) {
      return std::unexpected(moved.error());
    }
    return frame.regs;
  }

  // _Unwind_RaiseException from `start`: the search phase, then the cleanup phase.
  constexpr outcome raise(control_block& exception, const registers<arm>& start) const noexcept {
    exception.unwinder_cache = {};
    const reason found = search(exception, start);
    if (found != reason::handler_found) {
      return {.code = found};
    }
    return cleanup(exception, start, false);
  }

  // The search phase: `handler_found` (the routine set `barrier_cache`), `end_of_stack`,
  // or `failure`.
  constexpr reason search(control_block& exception, const registers<arm>& start) const noexcept {
    context frame = standing_at(start);
    for (std::size_t frames = 0; frames <= max_frames; ++frames) {
      const auto located = locate(frame);
      if (!located) {
        return reason::failure;
      }
      if (*located != position::entry) {
        return reason::end_of_stack;
      }
      const registers<arm> before = frame.regs;
      const reason r = call(state::virtual_unwind_frame, exception, frame);
      if (r == reason::handler_found) {
        return r;
      }
      if (r != reason::continue_unwind || !moved(before, frame.regs)) {
        return reason::failure;
      }
    }
    return reason::failure;
  }

  // The cleanup phase from `start` (its first frame asked to resume when `resuming`):
  // `install_context` with a cleanup's or the handler's registers, or `failure` (the walk
  // ended or failed, a routine refused, or a frame passed the handler frame).
  constexpr outcome cleanup(control_block& exception, const registers<arm>& start,
                            bool resuming) const noexcept {
    context frame = standing_at(start);
    bool crossed = false;
    for (std::size_t frames = 0; frames <= max_frames; ++frames) {
      const auto located = locate(frame);
      if (!located || *located != position::entry) {
        return {.code = reason::failure};
      }
      const registers<arm> before = frame.regs;
      const int st = resuming ? state::unwind_frame_resume : state::unwind_frame_starting;
      resuming = false;
      const reason r = call(st, exception, frame);
      if (r == reason::install_context) {
        return installed(exception, frame, crossed);
      }
      if (r != reason::continue_unwind || !moved(before, frame.regs) ||
          before.value[arm::stack_pointer] == exception.barrier_cache.sp) {
        return {.code = reason::failure};
      }
      crossed = crossed || frame.untracked_saved;
    }
    return {.code = reason::failure};
  }

  // _Unwind_ForcedUnwind from `start`: `stop` and `argument` kept in the control block,
  // then the forced walk.
  constexpr outcome forced(control_block& exception, stop_function stop, void* argument,
                           const registers<arm>& start) const noexcept {
    exception.unwinder_cache = {};
    exception.unwinder_cache.reserved[0] = reinterpret_cast<std::uintptr_t>(stop);     // NOLINT
    exception.unwinder_cache.reserved[1] = reinterpret_cast<std::uintptr_t>(argument); // NOLINT
    return forced_walk(exception, start, false);
  }

  // _Unwind_Resume from `start`, the frame that called it (or a frame below the one whose
  // cleanup ran: `__cxa_end_cleanup`'s): frames are unwound, without their handlers, up to
  // the frame of the installed cleanup, which is asked to resume; then the cleanup phase
  // or the forced walk goes on. `failure` when the walk passes the frame, or when no
  // cleanup was installed (word 2 is 0: the first frame is above it).
  constexpr outcome resume(control_block& exception, const registers<arm>& start) const noexcept {
    const std::uintptr_t target_sp = exception.unwinder_cache.reserved[2];
    context frame = standing_at(start);
    for (std::size_t frames = 0;; ++frames) {
      const auto located = locate(frame);
      if (frames > max_frames || !located || *located != position::entry ||
          frame.regs.value[arm::stack_pointer] > target_sp) {
        return {.code = reason::failure};
      }
      if (frame.regs.value[arm::stack_pointer] == target_sp) {
        break;
      }
      control_block scratch{};
      if (!advance(frame, scratch)) {
        return {.code = reason::failure};
      }
    }
    if (exception.unwinder_cache.reserved[0] != 0) {
      return forced_walk(exception, frame.regs, true);
    }
    return cleanup(exception, frame.regs, true);
  }

  // _Unwind_Resume_or_Rethrow (a rethrow): a new raise, or the forced walk again for a
  // forced unwind.
  constexpr outcome resume_or_rethrow(control_block& exception,
                                      const registers<arm>& start) const noexcept {
    if (exception.unwinder_cache.reserved[0] != 0) {
      return forced_walk(exception, start, false);
    }
    return raise(exception, start);
  }

  // _Unwind_Backtrace from `start`: `trace` for each frame, the last one (with no entry)
  // included; `end_of_stack`, or `failure` when `trace` stops the walk or a frame fails.
  // An EXC_RETURN is crossed when `exceptions` gives the interrupted code's registers
  // (that frame is traced with `interrupted` set, the EXC_RETURN itself is not); one it
  // refuses is the last frame. Each crossing counts as a frame toward `max_frames`.
  template <exception_frames Exceptions = no_exception_frames>
  constexpr reason backtrace(trace_function trace, void* argument, const registers<arm>& start,
                             const Exceptions& exceptions = {}) const noexcept {
    context frame = standing_at(start);
    control_block scratch{};
    for (std::size_t frames = 0; frames <= max_frames; ++frames) {
      const auto located = locate(frame);
      if (!located) {
        return reason::failure;
      }
      if (*located == position::exception_return) {
        registers<arm> interrupted = frame.regs;
        if (exceptions(interrupted)) {
          frame = standing_at(interrupted);
          frame.interrupted = true;
          continue;
        }
      }
      if (trace(&frame, argument) != reason::no_reason) {
        return reason::failure;
      }
      if (*located != position::entry) {
        return reason::end_of_stack;
      }
      if (!advance(frame, scratch)) {
        return reason::failure;
      }
    }
    return reason::failure;
  }

  // The start of the function holding `pc`, or 0.
  constexpr word enclosing_function(word pc) const noexcept {
    const auto found = find_entry(tables_, pc);
    return found && *found ? (*found)->fnstart : 0;
  }

private:
  static constexpr context standing_at(const registers<arm>& regs) noexcept {
    context frame;
    frame.regs = regs;
    return frame;
  }

  constexpr reason call(int st, control_block& exception, context& frame) const noexcept {
    exception.pr_cache.fnstart = frame.frame.fnstart;
    exception.pr_cache.ehtp = frame.frame.ehtp;
    exception.pr_cache.additional = frame.frame.inline_entry ? 1 : 0;
    return dispatch_(st, &exception, &frame);
  }

  static constexpr bool moved(const registers<arm>& before, const registers<arm>& after) noexcept {
    return before.pc != after.pc ||
           before.value[arm::stack_pointer] != after.value[arm::stack_pointer];
  }

  // Unwinds the located `frame` by its routine without a handler search (the request a
  // backtrace makes).
  constexpr std::expected<void, error> advance(context& frame,
                                               control_block& scratch) const noexcept {
    const registers<arm> before = frame.regs;
    if (call(state::virtual_unwind_frame | state::force_unwind, scratch, frame) !=
        reason::continue_unwind) {
      return std::unexpected(error::malformed);
    }
    if (!moved(before, frame.regs)) {
      return std::unexpected(error::malformed);
    }
    frame.interrupted = false; // its caller's pc is a return address
    return {};
  }

  // The forced walk from `start`: each frame's stop function call, then its routine's.
  constexpr outcome forced_walk(control_block& exception, const registers<arm>& start,
                                bool resuming) const noexcept {
    const auto stop =
        reinterpret_cast<stop_function>(exception.unwinder_cache.reserved[0]);      // NOLINT
    auto* argument = reinterpret_cast<void*>(exception.unwinder_cache.reserved[1]); // NOLINT
    context frame = standing_at(start);
    bool crossed = false;
    for (std::size_t frames = 0; frames <= max_frames; ++frames) {
      const auto located = locate(frame);
      if (!located) {
        return {.code = reason::failure};
      }
      const int st = (resuming ? state::unwind_frame_resume : state::unwind_frame_starting) |
                     state::force_unwind;
      resuming = false;
      const bool at_entry = *located == position::entry;
      if (stop(1, st | (at_entry ? 0 : state::end_of_stack), exception.exception_class, &exception,
               &frame, argument) != reason::no_reason) {
        return {.code = reason::failure};
      }
      if (!at_entry) {
        return {.code = reason::end_of_stack};
      }
      const registers<arm> before = frame.regs;
      const reason r = call(st, exception, frame);
      if (r == reason::install_context) {
        return installed(exception, frame, crossed);
      }
      if (r != reason::continue_unwind || !moved(before, frame.regs)) {
        return {.code = reason::failure};
      }
      crossed = crossed || frame.untracked_saved;
    }
    return {.code = reason::failure};
  }

  // The landing pad's registers, or `failure` when the walk to it passed a frame that
  // saved floating-point registers this unwinder does not restore. The frame is recorded
  // for `resume`.
  static constexpr outcome installed(control_block& exception, const context& frame,
                                     bool crossed) noexcept {
    if (crossed) {
      return {.code = reason::failure};
    }
    exception.unwinder_cache.reserved[2] = frame.regs.value[arm::stack_pointer];
    return {.code = reason::install_context, .install = frame.regs};
  }

  const tables& tables_;
  const Dispatch& dispatch_;
};

} // namespace vtr::unwind::ehabi

#if defined(VTR_UNWIND_EHABI)
namespace vtr::unwind {
// The image's ABI types are EHABI's.
using exception_header = ehabi::control_block;
using exception_cleanup = ehabi::control_cleanup;
using context = ehabi::context;
using stop_function = ehabi::stop_function;
using trace_function = ehabi::trace_function;
using personality_routine = reason (*)(int st, exception_header* exception,
                                       context* frame) noexcept;
} // namespace vtr::unwind
#endif
