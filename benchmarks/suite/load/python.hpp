// The suite's scripts in Python, asked by the load tool.
#pragma once

#include <string>
#include <vector>

namespace load {

struct script_answer {
  bool good = false; // it ended with 0
  std::string text;  // what it printed, without the line's end
};
// Runs `python3 SCRIPT WORDS...` to its end; what it says to stderr goes to this program's.
// Throws: std::system_error when no process can be started for it.
[[nodiscard]] script_answer ask_script(std::string script, std::vector<std::string> words);

} // namespace load
