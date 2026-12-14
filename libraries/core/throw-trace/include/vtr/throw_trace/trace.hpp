// The stack trace of a thrown failure, captured where it was raised (decision 0105).
//
// Linking this component's capture defines `vtr_failure_raised`, the weak observer that
// `vtr::raise` calls just before it throws (vtr/core/failure.hpp). The capture walks the
// throwing core's machine stack with `_Unwind_Backtrace` (the toolchain's unwinder when
// hosted, libraries/core/unwind's in an image) into a record in a fixed ring: no heap, no
// lock. A catch then finds the record of the failure it holds with `find`. The capture is
// linked only into a program that calls `find`, so a program that never asks for a trace
// pays nothing for one but `raise`'s test of a null address.
//
// What a record holds is return addresses, the first `raise`'s own frame: the frames of
// the throw site and its callers, as the machine stack held them (a coroutine resumed by
// an executor shows the resume path, not who awaited it). Turning an address into a name
// is the host's (web's error page asks its host's symbols).
//
// Only failures thrown through `vtr::raise` are captured: an exception thrown by `throw`
// (a std::exception of the application's own, a library's bad_alloc) has no record, and
// `find` answers std::nullopt for it.
#pragma once

#include <cstddef>
#include <cstdint>
#include <exception>
#include <optional>
#include <typeinfo>
#include <vtr/core/failure.hpp>

namespace vtr::throw_trace {

// The frames a record holds; a deeper stack keeps the innermost ones (record::truncated).
inline constexpr std::size_t max_frames = 16;
// The records in the ring: the newest `slots` raises. Decision 0096 item 9's exception
// pool holds four exceptions per core at once, so four records cover every exception
// alive on one core.
inline constexpr std::size_t slots = 4;

// One raise: what was thrown, and the return addresses of the stack that threw it.
struct record {
  const std::type_info* kind = nullptr; // the failure's kind (`raise`'s Kind)
  errc code{};
  const error_domain* domain = nullptr; // nullptr without a library's domain
  std::uint16_t detail = 0;
  std::uint8_t count = 0;               // frames held, at most max_frames
  bool truncated = false;               // the stack was deeper than max_frames
  std::uintptr_t frames[max_frames]{};  // return addresses, `raise`'s frame first
};

// The record of `thrown`'s raise: the newest whose kind, code, domain and detail are
// thrown's. std::nullopt when `thrown` is not a vtr::failure, was not thrown through
// `raise`, or its record was overwritten by `slots` later raises. Called from a catch on
// the core that threw.
[[nodiscard]] std::optional<record> find(const std::exception& thrown) noexcept;

// Raises seen since the program started, and the records a later raise overwrote while
// `find` copied them (it skipped them). Both wrap at 2^32.
struct stats {
  std::uint32_t raised = 0;
  std::uint32_t torn = 0;
};
[[nodiscard]] stats counters() noexcept;

} // namespace vtr::throw_trace
