#include "built.hpp"

#include <array>
#include <cerrno>
#include <fcntl.h>
#include <filesystem>
#include <set>
#include <spawn.h>
#include <string_view>
#include <sys/wait.h>
#include <system_error>
#include <unistd.h>
#include <utility>

namespace load {
namespace {

namespace files = std::filesystem;

// What `built.py PROGRAM` says, when it refuses the program.
std::string answer_about(const std::string& program) {
  std::array<int, 2> pipe{};
  if (::pipe2(pipe.data(), O_CLOEXEC) != 0)
    throw std::system_error(errno, std::generic_category(), "a pipe to python3");
  posix_spawn_file_actions_t files;
  ::posix_spawn_file_actions_init(&files);
  ::posix_spawn_file_actions_adddup2(&files, pipe[1], STDOUT_FILENO);
  std::string python = "python3";
  std::string script = VTR_SUITE_BUILT;
  std::string name = program;
  std::array<char*, 4> words = {python.data(), script.data(), name.data(), nullptr};
  pid_t child = 0;
  const int failed = ::posix_spawnp(&child, python.c_str(), &files, nullptr, words.data(), environ);
  ::posix_spawn_file_actions_destroy(&files);
  ::close(pipe[1]);
  if (failed != 0) {
    ::close(pipe[0]);
    throw std::system_error(failed, std::generic_category(), "python3");
  }
  std::string said;
  std::array<char, 1024> part;
  for (ssize_t got = 0; (got = ::read(pipe[0], part.data(), part.size())) != 0;) {
    if (got > 0)
      said.append(part.data(), static_cast<std::size_t>(got));
    else if (errno != EINTR)
      break;
  }
  ::close(pipe[0]);
  int status = 0;
  while (::waitpid(child, &status, 0) < 0 && errno == EINTR)
    continue;
  while (!said.empty() && said.back() == '\n')
    said.pop_back();
  if (WIFEXITED(status) && WEXITSTATUS(status) == 0)
    return "";
  return said.empty() ? "from which sources " + program + " was built could not be looked up"
                      : said;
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
