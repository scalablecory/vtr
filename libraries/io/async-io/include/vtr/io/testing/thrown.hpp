// What a converted operation threw, as a value a test can store and compare: the kind of a
// caught `vtr::failure` (decision 0096 item 10) beside its code. A test's helper awaits the
// operation in a `try`, records `kind_of(e)` and `e.code()` in its handler, and checks them
// after the handler ends (`.claude/rules/errors.md`, "Coroutines": no co_await in a handler).
#pragma once

#include <cstdint>
#include <vtr/core/failure.hpp>

namespace vtr::io::testing {

// The eight kinds, and `none` for an operation that did not throw.
enum class thrown : std::uint8_t {
  none,
  io_failure,
  connection_failure,
  protocol_failure,
  malformed_data,
  authentication_failure,
  state_conflict,
  invalid_argument,
  out_of_space,
};

// The kind `caught` is.
inline thrown kind_of(const vtr::failure& caught) noexcept {
  const vtr::failure* const seen = &caught;
  if (dynamic_cast<const vtr::io_failure*>(seen) != nullptr)
    return thrown::io_failure;
  if (dynamic_cast<const vtr::connection_failure*>(seen) != nullptr)
    return thrown::connection_failure;
  if (dynamic_cast<const vtr::protocol_failure*>(seen) != nullptr)
    return thrown::protocol_failure;
  if (dynamic_cast<const vtr::malformed_data*>(seen) != nullptr)
    return thrown::malformed_data;
  if (dynamic_cast<const vtr::authentication_failure*>(seen) != nullptr)
    return thrown::authentication_failure;
  if (dynamic_cast<const vtr::state_conflict*>(seen) != nullptr)
    return thrown::state_conflict;
  if (dynamic_cast<const vtr::invalid_argument*>(seen) != nullptr)
    return thrown::invalid_argument;
  return thrown::out_of_space;
}

// The kind's name, as its class is spelled ("io_failure"), for a demo or test to print.
constexpr const char* name_of(thrown kind) noexcept {
  switch (kind) {
  case thrown::none:
    return "none";
  case thrown::io_failure:
    return "io_failure";
  case thrown::connection_failure:
    return "connection_failure";
  case thrown::protocol_failure:
    return "protocol_failure";
  case thrown::malformed_data:
    return "malformed_data";
  case thrown::authentication_failure:
    return "authentication_failure";
  case thrown::state_conflict:
    return "state_conflict";
  case thrown::invalid_argument:
    return "invalid_argument";
  case thrown::out_of_space:
    return "out_of_space";
  }
  return "unknown";
}

// What an operation threw: its kind and code, kind `none` if it returned.
struct caught {
  thrown kind = thrown::none;
  vtr::errc code{};
  friend bool operator==(const caught&, const caught&) = default;
};

// Calls `op()` (not a coroutine) and returns what it threw, or `none`.
template <class Op>
caught caught_from(Op&& op) {
  try {
    op();
  } catch (const vtr::failure& failed) {
    return {kind_of(failed), failed.code()};
  }
  return {};
}

} // namespace vtr::io::testing
