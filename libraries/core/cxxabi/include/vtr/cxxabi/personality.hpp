// What the C++ personality routine decides for one frame (Itanium C++ ABI, exception
// handling, 1.6.3, "Personality Routine", and the LSDA of lsda.hpp): from the call site
// holding the frame's pc and its action chain, whether the frame has a handler for the
// exception, a cleanup to run, nothing, or a call the compiler marked as never throwing
// (the ABI's "terminate").
//
// Portable: the decision is a function of the table, the pc and a `Matcher` that says
// whether a catch clause's type catches the exception, so it is tested on any host with
// hand-written tables; src/personality.cpp is `__gxx_personality_v0` over it, with the
// type-info matcher.
//
// The rules, in the order the action chain gives them (the first that holds wins):
// - a catch clause (filter > 0) whose type is 0 (catch (...)) catches anything; one with
//   a type catches a C++ exception of this runtime that `Matcher::catches` accepts;
// - an exception specification (filter < 0) catches a C++ exception that none of its
//   types catch, and any foreign exception (its landing pad calls
//   `__cxa_call_unexpected`);
// - a cleanup (filter 0) is remembered, and is the result when nothing catches.
// In a forced unwind (`catches` false) typed clauses and specifications are passed over;
// catch (...) still takes it (its handler must rethrow, as for thread cancellation), and
// cleanups run.
#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>

#include <vtr/cxxabi/lsda.hpp>
#include <vtr/unwind/ehabi_raise.hpp>
#include <vtr/unwind/encoding.hpp>

namespace vtr::cxxabi {

// What a frame holds for the exception.
enum class found : std::uint8_t {
  nothing,  // no landing pad for it: the unwind passes through
  cleanup,  // a landing pad that runs cleanups and resumes (selector 0)
  handler,  // a catch clause or exception specification that takes it
  terminate // the pc is in no call site: the exception must not leave this call
};

// The decision, with the landing pad and the selector (`switch_value`) it receives.
template <class Word>
struct decision {
  found what = found::nothing;
  Word landing_pad = 0;
  std::int64_t switch_value = 0;
};

// Says whether a catch clause catches the exception being raised (src/personality.cpp's
// matcher compares type-infos; tests script it).
template <class M, class Word>
concept catch_matcher = requires(M& m, const M& cm, Word type) {
  { cm.native() } -> std::same_as<bool>;     // a C++ exception of this runtime
  { m.catches(type) } -> std::same_as<bool>; // `type` (not 0) catches it; native only
};

// The decision for the frame of the function starting at `region_start`, whose LSDA is
// at `lsda` in `table` (the whole .gcc_except_table), standing at `ip` (the call's
// address: a return address minus one). `catches`: false in a forced unwind.
template <class Word, class Memory, catch_matcher<Word> Matcher>
constexpr std::expected<decision<Word>, unwind::error>
decide(unwind::section<Word> table, Word lsda, Word region_start, Word ip, bool catches,
       Matcher& matcher, const Memory& memory) noexcept {
  const auto header = parse_header(table, lsda, region_start, memory);
  if (!header) {
    return std::unexpected(header.error());
  }
  const auto site = find_call_site(table, *header, region_start, ip, memory);
  if (!site) {
    return std::unexpected(site.error());
  }
  if (!*site) {
    return decision<Word>{.what = found::terminate};
  }
  const call_site<Word>& s = **site;
  if (s.landing_pad == 0) {
    return decision<Word>{};
  }
  if (s.action == 0) {
    return decision<Word>{.what = found::cleanup, .landing_pad = s.landing_pad};
  }
  decision<Word> out{.landing_pad = s.landing_pad};
  bool cleanup = false;
  std::optional<unwind::error> failure;
  const auto visit = [&](std::int64_t filter) {
    if (filter == 0) {
      cleanup = true;
      return true;
    }
    bool taken = false;
    if (filter > 0) {
      const auto type = type_at(table, *header, static_cast<std::uint64_t>(filter), memory);
      if (!type) {
        failure = type.error();
        return false;
      }
      taken = *type == 0 || (catches && matcher.native() && matcher.catches(*type));
    } else if (!catches) {
      taken = false;
    } else if (!matcher.native()) {
      taken = true;
    } else {
      bool listed = false;
      const auto spec = walk_spec(table, *header, filter, memory, [&](Word type) {
        listed = type == 0 || matcher.catches(type);
        return !listed;
      });
      if (!spec) {
        failure = spec.error();
        return false;
      }
      taken = !listed;
    }
    if (taken) {
      out.what = found::handler;
      out.switch_value = filter;
    }
    return !taken;
  };
  if (const auto walked = walk_actions(table, *header, s.action, visit); !walked) {
    return std::unexpected(walked.error());
  }
  if (failure) {
    return std::unexpected(*failure);
  }
  if (out.what != found::handler) {
    out.what = cleanup ? found::cleanup : found::nothing;
  }
  return out;
}

// What the Arm EHABI asks of the C++ personality routine, in the Itanium ABI's actions,
// so that one decision serves both ABIs (src/personality.cpp).
struct ehabi_request {
  // What the routine does with the frame.
  enum class kind : std::uint8_t {
    decide, // decide the frame with `actions` (unwind::action bits)
    unwind, // only leave the frame: a forced search (a backtrace), or a resume
    invalid // a request the ABI does not define
  };
  kind what = kind::invalid;
  int actions = 0;
};

// The request `st` (unwind::ehabi::state) for a frame whose stack pointer is `frame_sp`,
// with the handler frame's (`barrier_cache.sp`, which the search set) `barrier_sp`: the
// search phase searches; the cleanup phase cleans up, the frame being the handler frame when the
// stack pointers agree and the unwind is not forced; a resume after the frame's cleanup only leaves
// it (the frame's one landing pad has run).
constexpr ehabi_request ehabi_actions(int st, std::uintptr_t barrier_sp,
                                      std::uintptr_t frame_sp) noexcept {
  namespace state = unwind::ehabi::state;
  const bool forced = (st & state::force_unwind) != 0;
  switch (st & state::action_mask) {
  case state::virtual_unwind_frame:
    if (forced) {
      return {.what = ehabi_request::kind::unwind};
    }
    return {.what = ehabi_request::kind::decide, .actions = unwind::action::search_phase};
  case state::unwind_frame_starting: {
    int actions = unwind::action::cleanup_phase;
    if (forced) {
      actions |= unwind::action::force_unwind;
    } else if (barrier_sp == frame_sp) {
      actions |= unwind::action::handler_frame;
    }
    return {.what = ehabi_request::kind::decide, .actions = actions};
  }
  case state::unwind_frame_resume:
    return {.what = ehabi_request::kind::unwind};
  default:
    return {};
  }
}

} // namespace vtr::cxxabi
