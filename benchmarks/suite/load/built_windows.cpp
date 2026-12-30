#include "built.hpp"
#include "python.hpp"
#include "windows_calls.hpp"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include <filesystem>
#include <set>
#include <system_error>
#include <utility>

namespace load {
namespace {

std::string note_beside(const std::string& program) {
  std::error_code unseen;
  const std::string note = program + ".sources";
  return !program.empty() && std::filesystem::exists(windows::wide(note), unseen) ? note : "";
}

} // namespace

// Windows lets nobody replace a program that runs, so one that was built since is no case here.
std::string built_otherwise(std::span<const int> processes, bool of_suite) {
  std::set<std::string> asked;
  std::string unknown; // the first program without a note
  for (const int each : processes) {
    std::string program = windows::program_of(each);
    if (program.empty())
      continue;
    if (note_beside(program).empty()) {
      if (unknown.empty())
        unknown = std::move(program);
      continue;
    }
    if (!asked.insert(program).second)
      continue;
    script_answer said = ask_script(VTR_SUITE_BUILT, {program});
    if (!said.good)
      return said.text.empty()
                 ? "from which sources " + program + " was built could not be looked up"
                 : std::move(said.text);
  }
  if (of_suite && asked.empty() && !unknown.empty())
    return "nothing says from which sources " + unknown +
           " was built, as benchmarks/suite/servers/build.py notes it";
  return "";
}

std::string note_about(std::span<const int> processes) {
  for (const int each : processes)
    if (std::string note = note_beside(windows::program_of(each)); !note.empty())
      return note;
  return "";
}

std::string note_about_this() {
  return windows::program_of(static_cast<int>(::GetCurrentProcessId())) + ".sources";
}

} // namespace load
