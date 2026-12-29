#include "built.hpp"
#include "python.hpp"

#include <filesystem>
#include <set>
#include <string_view>
#include <system_error>
#include <utility>

namespace load {
namespace {

namespace files = std::filesystem;

// What `built.py PROGRAM` says, when it refuses the program.
std::string answer_about(const std::string& program) {
  script_answer said = ask_script(VTR_SUITE_BUILT, {program});
  if (said.good)
    return "";
  return said.text.empty() ? "from which sources " + program + " was built could not be looked up"
                           : std::move(said.text);
}

} // namespace

std::string built_otherwise(std::span<const int> processes, bool of_suite) {
  constexpr std::string_view gone = " (deleted)"; // the kernel's word behind the path
  std::set<std::string> asked;
  std::string unknown; // the first program without a note
  for (const int each : processes) {
    std::error_code ended;
    std::string program =
        files::read_symlink("/proc/" + std::to_string(each) + "/exe", ended).string();
    const bool replaced = !ended && program.ends_with(gone);
    if (replaced)
      program.resize(program.size() - gone.size());
    std::error_code unseen;
    if (ended)
      continue;
    if (!files::exists(program + ".sources", unseen)) {
      if (unknown.empty())
        unknown = std::move(program);
      continue;
    }
    if (!asked.insert(program).second)
      continue;
    if (replaced)
      return program + " was built again since this server started: start it again";
    if (std::string why = answer_about(program); !why.empty())
      return why;
  }
  // A helper of a server that is known needs none.
  if (of_suite && asked.empty() && !unknown.empty())
    return "nothing says from which sources " + unknown +
           " was built, as benchmarks/suite/servers/build.py notes it";
  return "";
}

std::string note_about(std::span<const int> processes) {
  for (const int each : processes) {
    std::error_code unseen;
    const std::string file =
        files::read_symlink("/proc/" + std::to_string(each) + "/exe", unseen).string() + ".sources";
    if (files::exists(file, unseen))
      return file;
  }
  return "";
}

std::string note_about_this() {
  std::error_code unseen;
  return files::read_symlink("/proc/self/exe", unseen).string() + ".sources";
}

} // namespace load
