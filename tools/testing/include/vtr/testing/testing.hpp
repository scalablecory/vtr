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
// For CHECK_EQ. In a run of sim::search (vtr/sim/search.hpp) a failed check ends the run and
// is told with it, so `values_first` then asks for the values before the report, and
// `write_value` keeps them for it. Elsewhere they are written after it.
void write_value(std::string_view text) noexcept;
void write_value(long long number) noexcept;
bool values_first() noexcept;

// Called by failing checks.
void report_failure(std::string_view expr, std::source_location loc) noexcept;
[[noreturn]] void abort_test() noexcept;
// Ends the current test case as skipped (SKIP): it is counted and named apart from passes.
[[noreturn]] void skip_test(std::string_view why) noexcept;
std::size_t failures() noexcept;
// Ends a forked test child with `code` (hosted only). Use it, not _exit: it writes the
// child's coverage profile first in coverage builds (_exit skips the handler that would),
// so code that only a child runs is counted.
[[noreturn]] void exit_child(int code) noexcept;

struct registrar {
  explicit registrar(test_case* t) noexcept { register_test(t); }
};

// Runs registered tests whose name contains `filter`; returns the number of failed tests.
// With `shards` > 1, only the cases whose position in the binary (counting every case,
// the filter aside) is `shard` modulo `shards`: vtr_test's SHARDS splits a slow binary
// into ctest tests that together run every case once.
int run_all(std::string_view filter, bool list_only, unsigned shard = 0,
            unsigned shards = 1) noexcept;
// Of the last run_all: test cases run (skipped ones included) and skipped.
int last_ran() noexcept;
int last_skipped() noexcept;

// The process exit status for a run: 1 when a case failed or none ran (a filter that
// matches nothing, an empty binary: a run that checked nothing must not pass), 77 when
// every case that ran was skipped (ctest's SKIP_RETURN_CODE, set by vtr_test), else 0.
inline constexpr int skip_exit_code = 77;
int exit_status(int failed, bool list_only) noexcept;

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

// Ends the test case as skipped, with the reason: for a test that cannot run here (a CPU
// feature, a privilege). Never for a test that fails; a skip is reported, not passed.
#define SKIP(why) ::vtr::testing::skip_test(why)

// Both operands are arguments of one call, so temporaries they refer into (*expected,
// .front() of a returned container) live until the comparison and the report are done.
// (Binding them to auto&& locals first left such references dangling.)
#define CHECK_EQ(a, b)                                                                             \
  ::vtr::testing::detail_check_eq((a), (b), #a " == " #b, std::source_location::current())

namespace vtr::testing {
template <class A, class B>
void detail_print_pair(const A& a, const B& b) noexcept;

template <class A, class B>
void detail_check_eq(const A& a, const B& b, const char* expr, std::source_location loc) noexcept {
  if (!(a == b)) {
    if (values_first())
      detail_print_pair(a, b);
    report_failure(expr, loc);
    detail_print_pair(a, b);
  }
}
template <class A, class B>
void detail_print_pair(const A& a, const B& b) noexcept {
  if constexpr (requires {
                  static_cast<long long>(a);
                  static_cast<long long>(b);
                }) {
    write_value("    values: ");
    write_value(static_cast<long long>(a));
    write_value(" vs ");
    write_value(static_cast<long long>(b));
    write_value("\n");
  } else if constexpr (requires {
                         std::string_view(a);
                         std::string_view(b);
                       }) {
    write_value("    values: \"");
    write_value(std::string_view(a));
    write_value("\" vs \"");
    write_value(std::string_view(b));
    write_value("\"\n");
  }
}
} // namespace vtr::testing
