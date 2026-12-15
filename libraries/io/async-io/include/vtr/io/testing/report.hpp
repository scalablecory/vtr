// Result reporting for contract suites. Suites are coroutines; a failed check records the
// expression and stops the case (co_return), so suites need no test framework.
//
// A fixture whose implementation is converted to decision 0096 (its failures throw)
// declares `static constexpr bool throws_failures = true;`: the suites then expect the
// thrown kinds and run the cases only such an implementation passes, and expect the values
// otherwise. The flag goes when every implementation of a concept is converted.
#pragma once

#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>

namespace vtr::io::testing {

struct report {
  const char* suite_case = nullptr;
  const char* expr = nullptr;
  int line = 0;
  [[nodiscard]] bool ok() const noexcept { return expr == nullptr; }
};

// Runs one case; a vtr::failure that escapes it (a converted implementation throwing where
// the case expected a value) fails the case instead of reaching the fixture's detached
// task. The block and packet suites run each case through it.
template <class F>
vtr::task<void> guarded(vtr::task<void> (*fn)(F&, report&), F& fixture, report& results) {
  bool threw = false;
  try {
    co_await fn(fixture, results);
  } catch (const vtr::failure&) {
    threw = true;
  }
  if (threw && results.ok())
    results.expr = "an operation threw a vtr::failure the case did not expect";
}

// Whether fixture `F`'s implementation throws its failures (decision 0096).
template <class F>
concept converted_fixture = requires { requires F::throws_failures; };

#define VTR_CONTRACT(r, ...)                                                                       \
  do {                                                                                             \
    if (!(__VA_ARGS__)) {                                                                          \
      (r).expr = #__VA_ARGS__;                                                                     \
      (r).line = __LINE__;                                                                         \
      co_return;                                                                                   \
    }                                                                                              \
  } while (0)

// Checks that evaluating `expr` (a `co_await` of an operation, or a call) throws `Kind` with
// the code `code`; any other outcome (a return, another kind) fails the case. The handler
// only records, so the exception is gone before the case suspends again: one slot of the
// no-OS exception pool, however many such checks a case makes.
#define VTR_CONTRACT_THROWS(rep_, expr_, Kind_, code_)                                             \
  do {                                                                                             \
    bool vtr_contract_caught_ = false;                                                             \
    ::vtr::errc vtr_contract_code_{};                                                              \
    try {                                                                                          \
      (void)(expr_);                                                                               \
    } catch (const Kind_& vtr_contract_e_) {                                                       \
      vtr_contract_caught_ = true;                                                                 \
      vtr_contract_code_ = vtr_contract_e_.code();                                                 \
    } catch (const ::vtr::failure&) {                                                              \
    }                                                                                              \
    if (!vtr_contract_caught_ || vtr_contract_code_ != (code_)) {                                  \
      (rep_).expr = #expr_ " throws " #Kind_ " (" #code_ ")";                                      \
      (rep_).line = __LINE__;                                                                      \
      co_return;                                                                                   \
    }                                                                                              \
  } while (0)

} // namespace vtr::io::testing
