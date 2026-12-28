// secrets::path_for on Linux: the XDG Base Directory Specification's folder for what a program
// keeps for one user. In a file of its own, so that a program with a path of its own links nothing
// of it.
#include <cerrno>
#include <cstdlib>
#include <fcntl.h>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <unistd.h>
#include <vtr/core/failure.hpp>
#include <vtr/secrets/file_calls.hpp>
#include <vtr/secrets/system.hpp>

namespace vtr::secrets {

namespace {

// The variable's value if it is a whole path, as the specification asks, else nothing.
std::string_view folder_in(const char* variable) noexcept {
  const char* const value = std::getenv(variable);
  return value != nullptr && value[0] == '/' ? value : std::string_view();
}

// Makes the folder `name` in `in`, which becomes its path. Its name goes to the disk each time: the
// program that made it may have ended before that, and a secret in it would be lost with it.
void step_into(std::string& in, std::string_view name) {
  const int above = ::open(in.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  in += '/';
  in += name;
  const bool made = ::mkdir(in.c_str(), S_IRWXU) == 0 || errno == EEXIST;
  const int why = errno;
  if (above >= 0) {
    if (made)
      (void)::fsync(above);
    (void)::close(above);
  }
  if (!made)
    file_steps::refuse_to_write(why == ENOSPC || why == EDQUOT ? outcome::full
                                : why == ENAMETOOLONG          ? outcome::too_long
                                                               : outcome::failed);
}

} // namespace

std::string path_for(std::string_view program, std::string_view file) {
  file_steps::check_one_name(program);
  file_steps::check_one_name(file);
  std::string out(folder_in("XDG_DATA_HOME"));
  if (out.empty()) {
    out = folder_in("HOME");
    if (out.empty())
      raise<io_failure>(error::no_place);
    step_into(out, ".local");
    step_into(out, "share");
  }
  step_into(out, program);
  out += '/';
  out += file;
  return out;
}

} // namespace vtr::secrets
