// Whether a server of the suite was built from the sources that are there now (built.py).
#pragma once

#include <span>
#include <string>

namespace load {

// Why one of these processes must not be measured as the server of this tree, as a line without
// its stop; empty when nothing speaks against it. A program beside which there is no note of
// build.py is nobody's concern here: it is not a server of the suite.
// Throws: std::system_error when no process can be started for the question.
[[nodiscard]] std::string built_otherwise(std::span<const int> processes);

} // namespace load
