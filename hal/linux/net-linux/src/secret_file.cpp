// The file that a system_network keeps a secret in. In a file of its own, so that a program that
// keeps none links nothing of it.
#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdio>
#include <fcntl.h>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#include <vtr/core/failure.hpp>
#include <vtr/net/system_network.hpp>
#include <vtr/random/system.hpp>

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

// The directory that the file is in, open; negative when it cannot be opened.
int directory_of(std::string_view path) {
  const std::size_t slash = path.rfind('/');
  const std::string directory(slash == std::string_view::npos ? "." : path.substr(0, slash + 1));
  return ::open(directory.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
}

// Makes a file beside `path` for its user alone, open for writing, and puts its name into `made`.
// The name is drawn: nobody else writes there, in this process or another. Negative when there
// is none.
int open_beside(std::string_view path, std::string& made) {
  random::system_source chance;
  for (int tries = 0; tries < 8; ++tries) {
    std::array<std::byte, 8> drawn;
    if (!chance.fill(drawn))
      return -1;
    made = std::string(path) + ".";
    for (const std::byte one : drawn) {
      made += "0123456789abcdef"[std::to_integer<unsigned>(one >> 4)];
      made += "0123456789abcdef"[std::to_integer<unsigned>(one & std::byte{15})];
    }
    made += ".new";
    const int file = ::open(made.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW,
                            S_IRUSR | S_IWUSR);
    if (file >= 0 || errno != EEXIST)
      return file;
  }
  return -1;
}

} // namespace

system_network::secret_lock::~secret_lock() {
  if (directory_ >= 0)
    (void)::close(directory_); // which lets it go
}
std::optional<system_network::secret_lock> system_network::lock_secret(std::string_view path) {
  secret_lock lock(directory_of(path));
  if (lock.directory_ >= 0 && ::flock(lock.directory_, LOCK_EX | LOCK_NB) != 0 &&
      errno == EWOULDBLOCK)
    return std::nullopt;
  return lock; // which holds nothing where the file system knows no such locks
}

std::optional<secret_file> system_network::read_secret(std::string_view path,
                                                       std::span<std::byte> out) {
  // O_NONBLOCK: a pipe by that name does not hold the program up.
  const opened file(::open(std::string(path).c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK));
  if (file.number < 0 && errno == ENOENT)
    return std::nullopt;
  struct ::stat about{};
  if (file.number < 0 || ::fstat(file.number, &about) != 0 || !S_ISREG(about.st_mode))
    raise<io_failure>(secret_file_error::cannot_read);
  // Whoever owns it can also change who may read it.
  const bool theirs = about.st_uid != ::geteuid() && about.st_uid != 0;
  secret_file found{.size = 0,
                    .others_can_read = theirs || (about.st_mode & (S_IRGRP | S_IROTH)) != 0,
                    .others_can_write = theirs || (about.st_mode & (S_IWGRP | S_IWOTH)) != 0};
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
  std::string made;
  bool good = false;
  {
    const opened file(open_beside(path, made));
    if (file.number < 0)
      raise<io_failure>(secret_file_error::cannot_write);
    good = write_all(file.number, bytes) && ::fsync(file.number) == 0;
  }
  if (!good || std::rename(made.c_str(), std::string(path).c_str()) != 0) {
    (void)::unlink(made.c_str());
    raise<io_failure>(secret_file_error::cannot_write);
  }
  // The name is on the disk when its directory is. Some file systems have no such call.
  const opened place(directory_of(path));
  if (place.number >= 0)
    (void)::fsync(place.number);
}

} // namespace vtr::net
