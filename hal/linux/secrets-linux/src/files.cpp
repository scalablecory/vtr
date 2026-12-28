// The calls of calls.hpp that work with files, over Linux's. The steps and their order are in
// file_calls.hpp.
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
#include <utility>
#include <vtr/core/failure.hpp>
#include <vtr/random/system.hpp>
#include <vtr/secrets/file_calls.hpp>
#include <vtr/secrets/system.hpp>

namespace vtr::secrets {

namespace {

// A descriptor, closed when it goes.
class descriptor {
public:
  descriptor() noexcept = default;
  explicit descriptor(int number) noexcept : number_(number) {}
  descriptor(descriptor&& other) noexcept : number_(std::exchange(other.number_, -1)) {}
  descriptor& operator=(descriptor&& other) noexcept {
    if (this != &other) {
      close();
      number_ = std::exchange(other.number_, -1);
    }
    return *this;
  }
  ~descriptor() { close(); }
  [[nodiscard]] int number() const noexcept { return number_; }
  [[nodiscard]] bool open() const noexcept { return number_ >= 0; }

private:
  void close() noexcept {
    if (number_ >= 0)
      (void)::close(std::exchange(number_, -1));
  }
  int number_ = -1;
};

outcome why_not() noexcept {
  switch (errno) {
  case ENOSPC:
  case EDQUOT:
  case EFBIG: // more than this user may write in one file
    return outcome::full;
  case EEXIST:
    return outcome::exists;
  default:
    return outcome::failed;
  }
}

// The directory that the file is in, open; negative when it cannot be opened.
int directory_of(std::string_view path) {
  const std::size_t slash = path.rfind('/');
  const std::string directory(slash == std::string_view::npos ? "." : path.substr(0, slash + 1));
  return ::open(directory.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
}

struct linux_files {
  using file = descriptor;
  using name = std::string;

  static outcome open(std::string_view path, file& out) {
    // O_NONBLOCK: a pipe by that name does not hold the program up.
    out = file(::open(std::string(path).c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK));
    if (!out.open())
      return errno == ENOENT ? outcome::nothing : outcome::failed;
    struct ::stat about{};
    if (::fstat(out.number(), &about) != 0 || !S_ISREG(about.st_mode))
      return outcome::failed;
    return outcome::done;
  }

  static rights who_can(const file& of) noexcept {
    struct ::stat about{};
    if (::fstat(of.number(), &about) != 0)
      return {known::not_known, known::not_known};
    // Whoever owns it can also change who may read it.
    const bool theirs = about.st_uid != ::geteuid() && about.st_uid != 0;
    const auto open_to = [&](::mode_t who) {
      return theirs || (about.st_mode & who) != 0 ? known::yes : known::no;
    };
    return {open_to(S_IRGRP | S_IROTH), open_to(S_IWGRP | S_IWOTH)};
  }

  static std::optional<std::size_t> read(const file& from, std::span<std::byte> room) noexcept {
    for (;;) {
      const ::ssize_t some = ::read(from.number(), room.data(), room.size());
      if (some >= 0)
        return static_cast<std::size_t>(some);
      if (errno != EINTR)
        return std::nullopt;
    }
  }

  static outcome make_beside(std::string_view path, file& out, name& made) {
    random::system_source chance;
    for (int tries = 0; tries < 8; ++tries) {
      std::array<std::byte, 8> drawn;
      if (!chance.fill(drawn))
        return outcome::failed;
      made = std::string(path) + ".";
      for (const std::byte one : drawn) {
        made += "0123456789abcdef"[std::to_integer<unsigned>(one >> 4)];
        made += "0123456789abcdef"[std::to_integer<unsigned>(one & std::byte{15})];
      }
      made += ".new";
      out = file(::open(made.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW,
                        S_IRUSR | S_IWUSR));
      if (out.open())
        return outcome::done;
      if (errno != EEXIST)
        return why_not();
    }
    return outcome::failed;
  }

  static outcome write(const file& to, std::span<const std::byte> bytes) noexcept {
    while (!bytes.empty()) {
      const ::ssize_t some = ::write(to.number(), bytes.data(), bytes.size());
      if (some < 0 && errno == EINTR)
        continue;
      if (some < 0)
        return why_not();
      if (some == 0)
        return outcome::failed;
      bytes = bytes.subspan(static_cast<std::size_t>(some));
    }
    return outcome::done;
  }

  static outcome flush(const file& of) noexcept {
    return ::fsync(of.number()) == 0 ? outcome::done : why_not();
  }

  static outcome give_name(const name& made, std::string_view path, bool replace) {
    const std::string to(path);
    if (replace)
      return std::rename(made.c_str(), to.c_str()) == 0 ? outcome::done : why_not();
    if (::renameat2(AT_FDCWD, made.c_str(), AT_FDCWD, to.c_str(), RENAME_NOREPLACE) == 0)
      return outcome::done;
    if (errno != EINVAL && errno != ENOSYS)
      return why_not();
    // A file system or a kernel without that call: a second name, and the first one away.
    if (::link(made.c_str(), to.c_str()) != 0)
      return why_not();
    (void)::unlink(made.c_str());
    return outcome::done;
  }

  static outcome flush_name(std::string_view path) {
    const file directory(directory_of(path));
    // Where this program may make files and not list them, the directory cannot be opened.
    if (!directory.open())
      return errno == EACCES ? outcome::done : outcome::failed;
    if (::fsync(directory.number()) == 0 || errno == EINVAL || errno == ENOTSUP) // has no such call
      return outcome::done;
    return outcome::failed;
  }

  static void remove(const name& made) noexcept { (void)::unlink(made.c_str()); }
};
static_assert(file_calls<linux_files>);

} // namespace

std::optional<kept> read(std::string_view path, std::size_t most) {
  linux_files calls;
  return file_steps::read(calls, path, most);
}
std::optional<found> read(std::string_view path, std::span<std::byte> room) {
  linux_files calls;
  return file_steps::read(calls, path, room);
}
void make(std::string_view path, std::span<const std::byte> content, privacy rights) {
  linux_files calls;
  file_steps::make(calls, path, content, rights);
}
void replace(std::string_view path, std::span<const std::byte> content, privacy rights) {
  linux_files calls;
  file_steps::replace(calls, path, content, rights);
}
bytes detail::read_or_make(std::string_view path, drawer draw) {
  linux_files calls;
  return file_steps::read_or_make(calls, path, [&] { return draw.call(draw.function); });
}
bytes detail::read_closed(std::string_view path) {
  linux_files calls;
  auto there = file_steps::read_closed(calls, path);
  if (!there)
    raise<state_conflict>(error::not_there);
  return std::move(*there);
}

file_lock::~file_lock() {
  if (what_ != none)
    (void)::close(static_cast<int>(what_)); // which lets it go
}
std::optional<file_lock> lock(std::string_view path) {
  const int directory = directory_of(path);
  file_lock made(directory < 0 ? file_lock::none : directory);
  if (directory >= 0 && ::flock(directory, LOCK_EX | LOCK_NB) != 0 && errno == EWOULDBLOCK)
    return std::nullopt;
  return made; // which holds nothing where the file system knows no such locks
}

} // namespace vtr::secrets
