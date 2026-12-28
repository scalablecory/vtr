// What run_in_child (child_posix.cpp, child_windows.cpp) tells the harness (testing.cpp).
// Private to this component.
#pragma once

namespace vtr::testing {

// This is the child, and its call comes next. When that comes from a run of sim::search, the
// run's rules end here: a check that fails is reported and counted as in any child, and a
// REQUIRE or a SKIP ends the child, for the test case is on another thread.
void child_begins() noexcept;

} // namespace vtr::testing
