// The suite's scripts run in WSL, where they are and where the shop's databases are.
#include "python.hpp"
#include "windows_calls.hpp"

#include <algorithm>
#include <cctype>
#include <utility>

namespace load {
namespace {

// C:\a\b as WSL has it, /mnt/c/a/b; every other word as it is.
std::string as_wsl_has_it(std::string word) {
  if (word.size() < 3 || std::isalpha(static_cast<unsigned char>(word[0])) == 0 || word[1] != ':' ||
      word[2] != '\\')
    return word;
  std::ranges::replace(word, '\\', '/');
  const auto drive = static_cast<char>(std::tolower(static_cast<unsigned char>(word[0])));
  return std::string("/mnt/") + drive + word.substr(2);
}

} // namespace

script_answer ask_script(std::string script, std::vector<std::string> words) {
  std::vector<std::string> command = {"python3", std::move(script)};
  for (std::string& each : words)
    command.push_back(as_wsl_has_it(std::move(each)));
  return windows::ask_wsl(command);
}

} // namespace load
