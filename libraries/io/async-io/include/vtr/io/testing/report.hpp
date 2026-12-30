// Result reporting for contract suites. Suites are coroutines; a failed check records the
// expression and stops the case (co_return), so suites need no test framework. Every
// implementation the suites run throws its failures (decision 0096): a case checks a
// thrown kind with VTR_CONTRACT_THROWS.
#pragma once

#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>

namespace vtr::io::testing {

struct report {
  const char* suite_case = nullptr;
  const char* expr = nullptr;
  int line = 0;
  // Of a failure that the case did not expect: what() of it, its library's name, and that one's
  // number (on Windows, for a socket, the system's own). All static strings.
  const char* what = "";
  const char* domain = "";
  unsigned detail = 0;
  [[nodiscard]] bool ok() const noexcept { return expr == nullptr; }
  void unexpected(const vtr::failure& it) noexcept {
    expr = "an operation threw a vtr::failure the case did not expect";
    what = it.what();
    domain = it.domain() != nullptr ? it.domain()->name : "";
    detail = it.detail();
  }
};

// Runs one case; a vtr::failure that escapes it (an implementation throwing where the case
// expected a value) fails the case instead of reaching the fixture's detached task. The
// block and packet suites run each case through it.
template <class F>
vtr::task<void> guarded(vtr::task<void> (*fn)(F&, report&), F& fixture, report& results) {
  try {
    co_await fn(fixture, results);
  } catch (const vtr::failure& why) {
    if (results.ok())
      results.unexpected(why);
  }
}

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
