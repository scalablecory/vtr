#include "python.hpp"

#include <array>
#include <cerrno>
#include <cstddef>
#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <system_error>
#include <unistd.h>

namespace load {

script_answer ask_script(std::string script, std::vector<std::string> words) {
  std::array<int, 2> pipe{};
  if (::pipe2(pipe.data(), O_CLOEXEC) != 0)
    throw std::system_error(errno, std::generic_category(), "a pipe to python3");
  posix_spawn_file_actions_t files;
  ::posix_spawn_file_actions_init(&files);
  ::posix_spawn_file_actions_adddup2(&files, pipe[1], STDOUT_FILENO);
  std::string python = "python3";
  std::vector<char*> all = {python.data(), script.data()};
  for (std::string& each : words)
    all.push_back(each.data());
  all.push_back(nullptr);
  pid_t child = 0;
  const int failed = ::posix_spawnp(&child, python.c_str(), &files, nullptr, all.data(), environ);
  ::posix_spawn_file_actions_destroy(&files);
  ::close(pipe[1]);
  if (failed != 0) {
    ::close(pipe[0]);
    throw std::system_error(failed, std::generic_category(), "python3");
  }
  script_answer out;
  std::array<char, 1024> part;
  for (ssize_t got = 0; (got = ::read(pipe[0], part.data(), part.size())) != 0;) {
    if (got > 0)
      out.text.append(part.data(), static_cast<std::size_t>(got));
    else if (errno != EINTR)
      break;
  }
  ::close(pipe[0]);
  int status = 0;
  while (::waitpid(child, &status, 0) < 0 && errno == EINTR)
    continue;
  while (!out.text.empty() && out.text.back() == '\n')
    out.text.pop_back();
  out.good = WIFEXITED(status) && WEXITSTATUS(status) == 0;
  return out;
}

} // namespace load
