// Result reporting for contract suites. Suites are coroutines; a failed check records the
// expression and stops the case (co_return), so suites need no test framework.
#pragma once

namespace vtr::io::testing {

struct report {
  const char* suite_case = nullptr;
  const char* expr = nullptr;
  int line = 0;
  [[nodiscard]] bool ok() const noexcept { return expr == nullptr; }
};

#define VTR_CONTRACT(r, ...)                                                                       \
  do {                                                                                             \
    if (!(__VA_ARGS__)) {                                                                          \
      (r).expr = #__VA_ARGS__;                                                                     \
      (r).line = __LINE__;                                                                         \
      co_return;                                                                                   \
    }                                                                                              \
  } while (0)

} // namespace vtr::io::testing
