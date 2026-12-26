// The file that a system_network keeps a secret in. In a file of its own, so that a program that
// keeps none links nothing of it.
#include <cerrno>
#include <cstddef>
#include <cstdio>
#include <fcntl.h>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <unistd.h>
#include <vtr/core/failure.hpp>
#include <vtr/net/system_network.hpp>

namespace vtr::net {

namespace {

// A descriptor, closed when it goes.
struct opened {
  int number;
  explicit opened(int made) noexcept : number(made) {}
  ~opened() {
    if (number >= 0)
      (void)::close(number);
  }
  opened(const opened&) = delete;
  opened& operator=(const opened&) = delete;
};

bool write_all(int file, std::span<const std::byte> bytes) noexcept {
  while (!bytes.empty()) {
    const ::ssize_t some = ::write(file, bytes.data(), bytes.size());
    if (some < 0 && errno == EINTR)
      continue;
    if (some <= 0)
      return false;
    bytes = bytes.subspan(static_cast<std::size_t>(some));
  }
  return true;
}

// Makes `path` anew, which must not be there, for its user alone, and has it on the disk.
bool write_new(const std::string& path, std::span<const std::byte> bytes) noexcept {
  const opened file(::open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW,
                           S_IRUSR | S_IWUSR));
  return file.number >= 0 && write_all(file.number, bytes) && ::fsync(file.number) == 0;
}

} // namespace

std::optional<secret_file> system_network::read_secret(std::string_view path,
                                                       std::span<std::byte> out) {
  // O_NONBLOCK: a pipe by that name does not hold the program up.
  const opened file(::open(std::string(path).c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK));
  if (file.number < 0 && errno == ENOENT)
    return std::nullopt;
  struct ::stat about{};
  if (file.number < 0 || ::fstat(file.number, &about) != 0 || !S_ISREG(about.st_mode))
    raise<io_failure>(secret_file_error::cannot_read);
  secret_file found{.size = 0, .others_can_read = (about.st_mode & (S_IRGRP | S_IROTH)) != 0};
  while (found.size < out.size()) {
    const ::ssize_t some = ::read(file.number, out.data() + found.size, out.size() - found.size);
    if (some < 0 && errno == EINTR)
      continue;
    if (some < 0)
      raise<io_failure>(secret_file_error::cannot_read);
    if (some == 0)
      break;
    found.size += static_cast<std::size_t>(some);
  }
  return found;
}

void system_network::write_secret(std::string_view path, std::span<const std::byte> bytes) {
  const std::string to(path);
  // Beside it, and with this process's number: two programs do not write into one file.
  const std::string made = to + "." + std::to_string(::getpid()) + ".new";
  (void)::unlink(made.c_str()); // of an earlier process with this number, which was ended
  if (!write_new(made, bytes) || std::rename(made.c_str(), to.c_str()) != 0) {
    (void)::unlink(made.c_str());
    raise<io_failure>(secret_file_error::cannot_write);
  }
  // The name is on the disk when its directory is. Some file systems have no such call.
  const std::size_t slash = to.rfind('/');
  const std::string directory = slash == std::string::npos ? "." : to.substr(0, slash + 1);
  const opened place(::open(directory.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC));
  if (place.number >= 0)
    (void)::fsync(place.number);
}

} // namespace vtr::net
