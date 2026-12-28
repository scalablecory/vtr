// A child call on Windows runs its test case again (panics.hpp). The first case repeats its
// steps; each of the others does something else the second time, in a way that would let its
// checks pass, and must end the program. CMakeLists.txt runs each by its name.
#include <cstring>
#include <stdexcept>
#include <thread>
#include <vtr/core/panic.hpp>
#include <vtr/testing/panics.hpp>

#include <Windows.h>

using vtr::testing::panics;

namespace {
// Whether the case runs in a child, which no honest test asks.
bool again() { return std::strstr(::GetCommandLineA(), "--child=") != nullptr; }
void fail() { vtr::panic("on purpose"); }
} // namespace

TEST_CASE("steps repeated: each call gets its own answer") {
  CHECK(panics([] { fail(); }));
  CHECK(!panics([] {}));
  CHECK(panics([] { fail(); }));
  CHECK(!vtr::testing::holds_in_child([] { return false; }));
}
TEST_CASE("thrown: an exception that nothing catches") { throw std::runtime_error("nobody's"); }
TEST_CASE("thrown elsewhere: one that leaves a thread") {
  std::thread([] { throw 7; }).join();
}
TEST_CASE("another call: a panic in the place of one that does not") {
  const auto quiet = [] { ::SetLastError(1); };
  const auto loud = [] { fail(); };
  CHECK(again() ? panics(loud) : panics(quiet));
}
TEST_CASE("another order: two panicking calls exchanged") {
  const auto first = [] { fail(); };
  const auto second = [] { vtr::panic("on purpose, too"); };
  CHECK(again() ? panics(second) : panics(first));
  CHECK(again() ? panics(first) : panics(second));
}
TEST_CASE("no call: the case ends before it") {
  if (!again())
    CHECK(!panics([] {}));
}
TEST_CASE("an early panic: the case fails on its way to the call") {
  if (again())
    fail();
  CHECK(panics([] {}));
}
TEST_CASE("an early crash: the case fails on its way to the call") {
  if (again())
    ::RaiseException(EXCEPTION_ACCESS_VIOLATION, 0, 0, nullptr);
  CHECK(!panics([] {}));
}
// For a run by hand (`testing_child_steps_test "many calls"`): it takes a minute, so it is no
// ctest. It ends the program with its reason, like the cases below.
TEST_CASE("many calls: more than a command line holds") {
  for (int i = 0; i < 4000; ++i)
    CHECK(vtr::testing::holds_in_child([] { return true; }));
}
TEST_CASE("an inner call: a child makes a child call of its own") {
  CHECK(!vtr::testing::panics_with([] {
           (void)vtr::testing::holds_in_child([] { return true; });
         }).first);
}
