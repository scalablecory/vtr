// What the load tool's sources for Windows share: handles that close themselves, names in UTF-8,
// and programs that run in WSL, where the suite's scripts and the shop's databases are.
#pragma once

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/time/time.hpp>

#include "python.hpp"

namespace load::windows {

struct close_handle {
  void operator()(void* handle) const noexcept;
};
// Empty for both values by which Windows says that there is none.
using handle = std::unique_ptr<void, close_handle>;
[[nodiscard]] handle own(void* from_windows) noexcept;

[[nodiscard]] std::string narrow(std::wstring_view text);
[[nodiscard]] std::wstring wide(std::string_view text);

// The program's file. Empty when the process has ended, or is one that we may not look into.
[[nodiscard]] std::string program_of(int process);

// Runs a program of WSL's usual distribution to its end, without a window; what it says to stderr
// goes to this program's.
// Throws: std::system_error when it cannot be started.
[[nodiscard]] script_answer ask_wsl(const std::vector<std::string>& command);

// A script in WSL that says "ready" and then answers questions, a line each, until this ends.
class wsl_script {
public:
  // Throws: std::system_error when it cannot be started.
  explicit wsl_script(const std::vector<std::string>& command);
  // The lines up to "end", without that; nothing when it has said another last word or has ended.
  [[nodiscard]] std::optional<std::string> ask();
  [[nodiscard]] bool ready() const noexcept { return ready_; }

private:
  // Up to the end of a line. False when the script has ended.
  bool read_line(std::string& line);

  handle to_;
  handle from_;
  std::string rest_; // read, and not yet taken
  bool ready_ = false;
};

// Windows counts what a thread computes in cycles of a clock that never changes its pace, and else
// in ticks of 15.6 ms.
[[nodiscard]] vtr::time::duration time_of(unsigned long long cycles) noexcept;

} // namespace load::windows
