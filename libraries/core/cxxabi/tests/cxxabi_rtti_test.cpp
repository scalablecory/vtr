// The RTTI case table (vtr/cxxabi/testing/rtti_cases.hpp) on the host, through the
// toolchain's runtime (libsupc++): the answers checked in as rtti_expected.hpp are the
// hosted ABI's, which the no-OS images then hold the in-tree runtime to. When they
// differ (a case added or changed), the test fails and prints every row as the host
// answers it: those lines are the new body of `rtti_expected`. Compiled with exceptions
// and RTTI.
#include <cstddef>
#include <cstdio>

#include <vtr/cxxabi/testing/rtti_cases.hpp>
#include <vtr/cxxabi/testing/rtti_expected.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr::cxxabi::testing::rtti;

TEST_CASE("the checked-in RTTI answers are the hosted ABI's") {
  constexpr std::size_t count = sizeof(rtti_cases) / sizeof(rtti_cases[0]);
  constexpr std::size_t rows = sizeof(rtti_expected) / sizeof(rtti_expected[0]);
  CHECK_EQ(rows, count);
  bool all_equal = rows == count;
  for (std::size_t i = 0; i < count && i < rows; ++i) {
    const int answer = rtti_cases[i].run();
    if (!same_name(rtti_cases[i].name, rtti_expected[i].name) ||
        answer != rtti_expected[i].answer) {
      std::printf("  %s: host %d, checked in %s %d\n", rtti_cases[i].name, answer,
                  rtti_expected[i].name, rtti_expected[i].answer);
      all_equal = false;
    }
  }
  CHECK(all_equal);
  if (!all_equal) {
    std::printf("rtti_expected.hpp rows, as the host answers:\n");
    for (const rtti_case& entry : rtti_cases) {
      std::printf("    {\"%s\", %d},\n", entry.name, entry.run());
    }
  }
}

TEST_CASE("each listed divergence names a case the host answers otherwise") {
  for (const rtti_divergence& divergence : rtti_divergences) {
    bool found = false;
    for (const rtti_case& entry : rtti_cases) {
      if (same_name(entry.name, divergence.name)) {
        found = true;
        CHECK(entry.run() != divergence.answer);
      }
    }
    CHECK(found);
  }
}

TEST_CASE("the RTTI cases name distinct outcomes") {
  // A case whose answer is the same as a fixed guess on every path tests nothing: the
  // table holds catches by each handler position and casts to null and to a subobject.
  int null_casts = 0;
  int found_casts = 0;
  int first_handlers = 0;
  int later_handlers = 0;
  for (const rtti_case& entry : rtti_cases) {
    const int answer = entry.run();
    if (entry.name[0] == 'c' && entry.name[1] == 'a' && entry.name[2] == 's') {
      (answer == 0 ? null_casts : found_casts) += 1;
    } else if (entry.name[0] == 'c') {
      (answer / 1000 == 1 ? first_handlers : later_handlers) += 1;
    }
  }
  CHECK(null_casts >= 8);
  CHECK(found_casts >= 20);
  CHECK(first_handlers >= 10);
  CHECK(later_handlers >= 10);
}
