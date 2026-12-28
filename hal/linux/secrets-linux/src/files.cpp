// The calls of calls.hpp that work with files, over Linux's. The steps and their order are in
// file_calls.hpp.
#include <algorithm>
#include <array>
#include <cerrno>
#include <climits>
#include <cstddef>
#include <cstdio>
#include <ctime>
#include <dirent.h>
#include <fcntl.h>
#include <grp.h>
#include <optional>
#include <pwd.h>
#include <span>
#include <string>
#include <string_view>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/xattr.h>
#include <unistd.h>
#include <utility>
#include <vector>
#include <vtr/core/failure.hpp>
#include <vtr/random/system.hpp>
#include <vtr/secrets/file_calls.hpp>
#include <vtr/secrets/system.hpp>

namespace vtr::secrets {

namespace {

// Calls again while a signal came in between.
template <class Call>
auto again(Call call) noexcept {
  for (;;)
    if (const auto how = call(); how != -1 || errno != EINTR)
      return how;
}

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
  case ENAMETOOLONG:
    return outcome::too_long;
  default:
    return outcome::failed;
  }
}

// A path as its folder, with the slash at its end, and the name in it.
struct parts {
  std::string folder;
  std::string name;
};
parts parts_of(std::string_view path) {
  const std::size_t slash = path.rfind('/');
  if (slash == std::string_view::npos)
    return {"./", std::string(path)};
  return {std::string(path.substr(0, slash + 1)), std::string(path.substr(slash + 1))};
}

int open_folder(const std::string& folder) noexcept {
  return again([&] { return ::open(folder.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC); });
}

// `path`, and what is behind it when it is a link, up to what is none; empty when the links go in a
// circle.
std::vector<std::string> links_of(std::string_view path) {
  constexpr std::size_t most = 40; // as the kernel's own
  std::vector<std::string> out{std::string(path)};
  std::vector<char> room(PATH_MAX);
  while (out.size() <= most) {
    const std::string& last = out.back();
    const ::ssize_t size = ::readlink(last.c_str(), room.data(), room.size());
    if (size < 0) // no link, or nothing
      return out;
    const std::string_view target(room.data(), static_cast<std::size_t>(size));
    out.push_back(target.starts_with('/') ? std::string(target)
                                          : parts_of(last).folder + std::string(target));
  }
  return {};
}

// Whether nobody else is in the group: many systems give each user one of the same name, in which
// that user is alone. Without a list of the names, equal numbers have to do.
bool group_of_our_own(::gid_t group) {
  std::vector<char> user_room(16384), group_room(16384);
  ::passwd user{}, *found_user = nullptr;
  ::group its{}, *found_group = nullptr;
  const ::uid_t us = ::geteuid();
  (void)::getpwuid_r(us, &user, user_room.data(), user_room.size(), &found_user);
  (void)::getgrgid_r(group, &its, group_room.data(), group_room.size(), &found_group);
  if (found_user == nullptr || found_group == nullptr)
    return found_user == nullptr && found_group == nullptr && group == us;
  const std::string_view name = user.pw_name;
  if (name != its.gr_name || user.pw_gid != group)
    return false;
  for (char** one = its.gr_mem; *one != nullptr; ++one)
    if (name != *one)
      return false;
  return true;
}

// Whether others can put a file of theirs in the place of ours in this folder.
known others_in(const std::string& folder) {
  struct ::stat about{};
  if (::stat(folder.c_str(), &about) != 0)
    return known::not_known;
  const ::uid_t us = ::geteuid();
  if (about.st_uid != us && about.st_uid != 0 && us != 0)
    return known::yes;
  // With this bit only the owner of a file takes it away, as in /tmp.
  if ((about.st_mode & S_ISVTX) != 0)
    return known::no;
  if ((about.st_mode & S_IWOTH) != 0)
    return known::yes;
  if ((about.st_mode & S_IWGRP) == 0)
    return known::no;
  // A list of further people (an ACL) shows as the group's rights.
  if (::getxattr(folder.c_str(), "system.posix_acl_access", nullptr, 0) > 0)
    return known::yes;
  return group_of_our_own(about.st_gid) ? known::no : known::yes;
}

// The name in front of the drawn part: cut, if the whole would be longer than a name may be.
std::string_view short_enough(std::string_view name) noexcept {
  return name.substr(0, NAME_MAX - new_name::added);
}

struct linux_files {
  using file = descriptor;
  using name = std::string;

  static outcome open(std::string_view path, file& out) {
    // O_NONBLOCK: a pipe by that name does not hold the program up.
    const std::string its(path);
    out = file(again([&] { return ::open(its.c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK); }));
    if (!out.open())
      return errno == ENOENT         ? outcome::nothing
             : errno == ENAMETOOLONG ? outcome::too_long
                                     : outcome::failed;
    struct ::stat about{};
    if (::fstat(out.number(), &about) != 0 || !S_ISREG(about.st_mode))
      return outcome::failed;
    return outcome::done;
  }

  static rights who_can(const file& of) noexcept {
    struct ::stat about{};
    if (::fstat(of.number(), &about) != 0)
      return {known::not_known, known::not_known};
    const ::uid_t us = ::geteuid();
    // Whoever owns it can also change who may read it.
    if (about.st_uid != us && about.st_uid != 0)
      return {known::yes, known::yes, error::somebody_elses};
    const auto open_to = [&](::mode_t who) {
      return (about.st_mode & who) != 0 ? known::yes : known::no;
    };
    // The administrator's file with rights for others, or one for a group that is not the one that
    // this user's files get by themselves: closing it could stop another program.
    const bool meant =
        about.st_uid != us || ((about.st_mode & S_IRWXO) == 0 && about.st_gid != ::getegid());
    return {open_to(S_IRGRP | S_IROTH), open_to(S_IWGRP | S_IWOTH),
            meant ? error::given_to_others : error::others_can_use};
  }

  static known others_in_folder(std::string_view path) {
    known out = known::no;
    for (const std::string& one : links_of(path)) {
      const known here = others_in(parts_of(one).folder);
      if (here == known::yes)
        return here;
      if (here == known::not_known)
        out = here;
    }
    return out;
  }

  static std::optional<std::string> follow(std::string_view path) {
    auto all = links_of(path);
    if (all.empty())
      return std::nullopt;
    return std::move(all.back());
  }

  static std::optional<std::size_t> read(const file& from, std::span<std::byte> room) noexcept {
    const ::ssize_t some = again([&] { return ::read(from.number(), room.data(), room.size()); });
    if (some < 0)
      return std::nullopt;
    return static_cast<std::size_t>(some);
  }

  static outcome make_beside(std::string_view path, file& out, name& made) {
    random::system_source chance;
    const auto [folder, own] = parts_of(path);
    for (int tries = 0; tries < 8; ++tries) {
      std::array<std::byte, new_name::digits / 2> drawn;
      if (!chance.fill(drawn))
        return outcome::failed;
      made = folder;
      made += short_enough(own);
      made += new_name::drawn<char>(drawn);
      constexpr int how = O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW;
      constexpr ::mode_t ours = S_IRUSR | S_IWUSR;
      out = file(again([&] { return ::open(made.c_str(), how, ours); }));
      if (out.open()) {
        // A umask may have taken this user's own rights away. A disk that knows none refuses.
        (void)::fchmod(out.number(), ours);
        return outcome::done;
      }
      if (errno != EEXIST)
        return why_not();
    }
    return outcome::failed;
  }

  static outcome write(const file& to, std::span<const std::byte> bytes) noexcept {
    while (!bytes.empty()) {
      const ::ssize_t some =
          again([&] { return ::write(to.number(), bytes.data(), bytes.size()); });
      if (some < 0)
        return why_not();
      if (some == 0)
        return outcome::failed;
      bytes = bytes.subspan(static_cast<std::size_t>(some));
    }
    return outcome::done;
  }

  static outcome flush(const file& of) noexcept {
    return again([&] { return ::fsync(of.number()); }) == 0 ? outcome::done : why_not();
  }

  static outcome give_name(const name& made, std::string_view path, bool replace) {
    const std::string to(path);
    if (replace)
      return std::rename(made.c_str(), to.c_str()) == 0 ? outcome::done : why_not();
    if (::renameat2(AT_FDCWD, made.c_str(), AT_FDCWD, to.c_str(), RENAME_NOREPLACE) == 0)
      return outcome::done;
    if (errno != EINVAL && errno != ENOSYS && errno != EPERM)
      return why_not();
    // A file system or a kernel without that call, or a container that forbids what it does not
    // know: a second name, and the first one away.
    if (::link(made.c_str(), to.c_str()) != 0)
      return why_not();
    (void)::unlink(made.c_str());
    return outcome::done;
  }

  static outcome flush_name(std::string_view path) {
    const file folder(open_folder(parts_of(path).folder));
    // Where this program may make files and not list them, the folder cannot be opened.
    if (!folder.open())
      return errno == EACCES ? outcome::done : outcome::failed;
    if (again([&] { return ::fsync(folder.number()); }) == 0 || errno == EINVAL ||
        errno == ENOTSUP) // has no such call
      return outcome::done;
    return outcome::failed;
  }

  static void remove(const name& made) noexcept { (void)::unlink(made.c_str()); }

  static void sweep(std::string_view path) {
    constexpr ::time_t a_minute = 60;
    const auto [folder, own] = parts_of(path);
    ::DIR* const all = ::opendir(folder.c_str());
    if (all == nullptr)
      return;
    const ::time_t now = ::time(nullptr);
    while (const ::dirent* one = ::readdir(all)) {
      if (!new_name::is_one<char>(one->d_name, short_enough(own)))
        continue;
      struct ::stat about{};
      if (::fstatat(::dirfd(all), one->d_name, &about, AT_SYMLINK_NOFOLLOW) == 0 &&
          S_ISREG(about.st_mode) && about.st_uid == ::geteuid() &&
          about.st_mtim.tv_sec < now - a_minute)
        (void)::unlinkat(::dirfd(all), one->d_name, 0);
    }
    (void)::closedir(all);
  }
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
detail::answer detail::read_or_make(std::string_view path, drawer draw) {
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
  const auto real = linux_files::follow(path);
  const int folder = real ? open_folder(parts_of(*real).folder) : -1;
  if (folder < 0)
    raise<io_failure>(error::cannot_lock);
  file_lock made(folder);
  if (again([&] { return ::flock(folder, LOCK_EX | LOCK_NB); }) == 0)
    return made;
  if (errno != EWOULDBLOCK)
    raise<io_failure>(error::cannot_lock);
  return std::nullopt;
}

} // namespace vtr::secrets
