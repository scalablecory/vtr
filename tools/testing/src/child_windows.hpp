// What the harness (testing.cpp, main.cpp) tells child_windows.cpp, and asks it. Private
// to this component, Windows only.
#pragma once

namespace vtr::testing {

// Makes a failure end the process, with a status of its own for abort(), instead of opening
// a dialog box or the system's error reporting. Called once, before the first test.
void quiet_failures() noexcept;

// The case at `position` starts: its child calls are counted from here.
void child_case_begins(unsigned position) noexcept;

// Reads a --child argument (child_windows.cpp's header comment); false for any other.
bool parse_child(const char* argument, unsigned* out_position);

// Runs the case at `position` alone, for a child (defined in testing.cpp). Returns only
// when the case ended without making the call the child is for.
void run_child_case(unsigned position) noexcept;

// True in a child that has not reached its call yet: what it does until then, the parent
// has already done and reported.
bool replaying_child() noexcept;

// Ends a child that got to its call by other steps than its parent, or not at all, with a
// message saying `what` it did; the parent then fails its whole program.
[[noreturn]] void end_out_of_step(const char* what) noexcept;

} // namespace vtr::testing
