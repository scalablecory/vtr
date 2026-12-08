// Minimal test harness (decision 0008). Works hosted; the registry and checks have no
// hosted dependency, so a freestanding image can run the same tests with its own output.
#pragma once

#include <cstddef>
#include <cstdint>
#include <source_location>
#include <string_view>

namespace vtr::testing {

struct test_case {
  std::string_view name;
  void (*fn)();
  test_case* next = nullptr;
};

void register_test(test_case* t) noexcept;
test_case* first_test() noexcept;

// Output hook: hosted default writes to stderr.
void write(std::string_view s) noexcept;
void write_int(long long v) noexcept;

// Called by failing checks.
void report_failure(std::string_view expr, std::source_location loc) noexcept;
[[noreturn]] void abort_test() noexcept;
std::size_t failures() noexcept;
// Ends a forked test child with `code` (hosted only). Use it, not _exit: it writes the
// child's coverage profile first in coverage builds (_exit skips the handler that would),
// so code that only a child runs is counted.
[[noreturn]] void exit_child(int code) noexcept;

struct registrar {
  explicit registrar(test_case* t) noexcept { register_test(t); }
};

// Runs registered tests whose name contains `filter`; returns the number of failed tests.
int run_all(std::string_view filter, bool list_only) noexcept;

} // namespace vtr::testing

#define VTR_TESTING_CAT2(a, b) a##b
#define VTR_TESTING_CAT(a, b) VTR_TESTING_CAT2(a, b)

#define VTR_TEST_IMPL(id, name)                                                                    \
  static void id();                                                                                \
  static ::vtr::testing::test_case VTR_TESTING_CAT(id, _case){name, &id};                          \
  static ::vtr::testing::registrar VTR_TESTING_CAT(id, _reg){&VTR_TESTING_CAT(id, _case)};         \
  static void id()

#define TEST_CASE(name) VTR_TEST_IMPL(VTR_TESTING_CAT(vtr_test_, __COUNTER__), name)

#define CHECK(...)                                                                                 \
  do {                                                                                             \
    if (!(__VA_ARGS__))                                                                            \
      ::vtr::testing::report_failure(#__VA_ARGS__, std::source_location::current());               \
  } while (0)

#define REQUIRE(...)                                                                               \
  do {                                                                                             \
    if (!(__VA_ARGS__)) {                                                                          \
      ::vtr::testing::report_failure(#__VA_ARGS__, std::source_location::current());               \
      ::vtr::testing::abort_test();                                                                \
    }                                                                                              \
  } while (0)

#define CHECK_EQ(a, b)                                                                             \
  do {                                                                                             \
    auto&& vtr_a_ = (a);                                                                           \
    auto&& vtr_b_ = (b);                                                                           \
    if (!(vtr_a_ == vtr_b_)) {                                                                     \
      ::vtr::testing::report_failure(#a " == " #b, std::source_location::current());               \
      ::vtr::testing::detail_print_pair(vtr_a_, vtr_b_);                                           \
    }                                                                                              \
  } while (0)

namespace vtr::testing {
template <class A, class B>
void detail_print_pair(const A& a, const B& b) noexcept {
  if constexpr (requires {
                  static_cast<long long>(a);
                  static_cast<long long>(b);
                }) {
    write("    values: ");
    write_int(static_cast<long long>(a));
    write(" vs ");
    write_int(static_cast<long long>(b));
    write("\n");
  } else if constexpr (requires {
                         std::string_view(a);
                         std::string_view(b);
                       }) {
    write("    values: \"");
    write(std::string_view(a));
    write("\" vs \"");
    write(std::string_view(b));
    write("\"\n");
  }
}
} // namespace vtr::testing
