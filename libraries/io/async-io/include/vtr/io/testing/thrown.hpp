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

// The kind `f` is.
inline thrown kind_of(const vtr::failure& f) noexcept {
  if (dynamic_cast<const vtr::io_failure*>(&f) != nullptr)
    return thrown::io_failure;
  if (dynamic_cast<const vtr::connection_failure*>(&f) != nullptr)
    return thrown::connection_failure;
  if (dynamic_cast<const vtr::protocol_failure*>(&f) != nullptr)
    return thrown::protocol_failure;
  if (dynamic_cast<const vtr::malformed_data*>(&f) != nullptr)
    return thrown::malformed_data;
  if (dynamic_cast<const vtr::authentication_failure*>(&f) != nullptr)
    return thrown::authentication_failure;
  if (dynamic_cast<const vtr::state_conflict*>(&f) != nullptr)
    return thrown::state_conflict;
  if (dynamic_cast<const vtr::invalid_argument*>(&f) != nullptr)
    return thrown::invalid_argument;
  return thrown::out_of_space;
}

} // namespace vtr::io::testing
