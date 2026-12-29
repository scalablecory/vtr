// Whether a server of the suite was built from the sources that are there now (built.py).
#pragma once

#include <span>
#include <string>

namespace load {

// Why one of these processes must not be measured as the server of this tree, as a line without
// its stop; empty when nothing speaks against it. A program beside which there is no note of
// build.py is no server of the suite, or one of which nobody knows its sources: when `of_suite`,
// since a scenario is asked of it, that speaks against it.
// Throws: std::system_error when no process can be started for the question.
[[nodiscard]] std::string built_otherwise(std::span<const int> processes, bool of_suite);

// The file with build.py's note about the first of these programs that has one; empty: none has.
[[nodiscard]] std::string note_about(std::span<const int> processes);
// The file with the note about this very program, which its build leaves beside it.
[[nodiscard]] std::string note_about_this();

} // namespace load
