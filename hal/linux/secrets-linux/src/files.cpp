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

constexpr const char* further_people = "system.posix_acl_access"; // a list that shows as the group

// Whether others may write in the folder, whoever owns it.
bool others_may_write(const std::string& folder, const struct ::stat& about, bool group_meant) {
  if ((about.st_mode & S_IWOTH) != 0)
    return true;
  if ((about.st_mode & S_IWGRP) == 0)
    return false;
  if (::getxattr(folder.c_str(), further_people, nullptr, 0) > 0)
    return true;
  return !group_meant && !group_of_our_own(about.st_gid);
}

// Whether others can put a file of theirs in the place of ours in this folder.
known others_in(const std::string& folder, bool group_meant) {
  struct ::stat about{};
  if (::stat(folder.c_str(), &about) != 0)
    return known::not_known;
  const ::uid_t us = ::geteuid();
  if (about.st_uid != us && about.st_uid != 0 && us != 0)
    return known::yes;
  // With this bit only the owner of a file takes it away, as in /tmp.
  if ((about.st_mode & S_ISVTX) != 0)
    return known::no;
  return others_may_write(folder, about, group_meant) ? known::yes : known::no;
}

// Whether the program is the administrator's, and somebody else may have made a link on this way:
// that person would choose what the administrator reads and writes.
bool led_by_others(const std::vector<std::string>& way) {
  if (::geteuid() != 0)
    return false;
  for (std::size_t i = 0; i + 1 < way.size(); ++i) {
    const std::string folder = parts_of(way[i]).folder;
    struct ::stat about{}, link{};
    if (::stat(folder.c_str(), &about) != 0 || ::lstat(way[i].c_str(), &link) != 0)
      return true;
    const bool only_owners = (about.st_mode & S_ISVTX) != 0; // take away what is there
    if (about.st_uid != 0 ||
        (others_may_write(folder, about, false) && !(only_owners && link.st_uid == 0)))
      return true;
  }
  return false;
}

// The name in front of the drawn part: cut, if the whole would be longer than a name may be.
std::string_view short_enough(std::string_view name) noexcept {
  return name.substr(0, NAME_MAX - new_name::added);
}

struct linux_files {
  struct file : descriptor {
    using descriptor::descriptor;
    bool by_others_link = false; // as led_by_others says
  };
  using name = std::string;

  static outcome open(std::string_view path, file& out) {
    // O_NONBLOCK: a pipe by that name does not hold the program up.
    int how = O_RDONLY | O_CLOEXEC | O_NONBLOCK;
    std::string its(path);
    bool led = false;
    if (::geteuid() == 0) {
      // It goes the way itself that is judged, or a link could be put there in between.
      const auto way = links_of(path);
      if (way.empty())
        return outcome::failed;
      led = led_by_others(way);
      its = way.back();
      how |= O_NOFOLLOW;
    }
    out = file(again([&] { return ::open(its.c_str(), how); }));
    out.by_others_link = led;
    if (!out.open())
      return errno == ENOENT         ? outcome::nothing
             : errno == ENAMETOOLONG ? outcome::too_long
                                     : outcome::failed;
    struct ::stat about{};
    if (::fstat(out.number(), &about) != 0 || !S_ISREG(about.st_mode))
      return outcome::failed;
    return outcome::done;
  }

  static rights who_can(const file& of, bool group_meant) noexcept {
    struct ::stat about{};
    if (::fstat(of.number(), &about) != 0)
      return {known::not_known, known::not_known};
    const ::uid_t us = ::geteuid();
    // Whoever owns it can also change who may read it.
    if (about.st_uid != us && about.st_uid != 0)
      return {known::yes, known::yes, error::somebody_elses};
    if (group_meant && ::fgetxattr(of.number(), further_people, nullptr, 0) <= 0)
      about.st_mode &= ~static_cast<::mode_t>(S_IRWXG);
    const auto open_to = [&](::mode_t who) {
      return (about.st_mode & who) != 0 ? known::yes : known::no;
    };
    // The administrator's file with rights for others, or one for a group that is not the one that
    // this user's files get by themselves: closing it could stop another program.
    const bool meant =
        about.st_uid != us || ((about.st_mode & S_IRWXO) == 0 && about.st_gid != ::getegid());
    rights out{open_to(S_IRGRP | S_IROTH), open_to(S_IWGRP | S_IWOTH),
               meant ? error::given_to_others : error::others_can_use};
    if (of.by_others_link) {
      if (out.others_can_read == known::no && out.others_can_write == known::no)
        out.because = error::folder_is_open;
      out.others_can_write = known::yes;
    }
    return out;
  }

  static known others_in_folder(std::string_view path, bool group_meant) {
    const auto way = links_of(path);
    known out = led_by_others(way) ? known::yes : known::no;
    for (const std::string& one : way) {
      const known here = others_in(parts_of(one).folder, group_meant);
      if (here == known::yes)
        return here;
      if (here == known::not_known && out == known::no)
        out = here;
    }
    return out;
  }

  static std::optional<std::string> follow(std::string_view path) {
    auto all = links_of(path);
    if (all.empty() || led_by_others(all))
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
    const auto why = [] { return errno == ENOENT ? outcome::nothing : why_not(); };
    if (replace)
      return std::rename(made.c_str(), to.c_str()) == 0 ? outcome::done : why();
    if (::renameat2(AT_FDCWD, made.c_str(), AT_FDCWD, to.c_str(), RENAME_NOREPLACE) == 0)
      return outcome::done;
    if (errno != EINVAL && errno != ENOSYS && errno != EPERM)
      return why();
    // A file system or a kernel without that call, or a container that forbids what it does not
    // know: a second name, and the first one away.
    if (::link(made.c_str(), to.c_str()) != 0)
      return why();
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
detail::answer detail::read_or_make(std::string_view path, drawer draw, privacy rights) {
  linux_files calls;
  return file_steps::read_or_make(calls, path, [&] { return draw.call(draw.function); }, rights);
}
bytes detail::read_closed(std::string_view path, privacy rights) {
  linux_files calls;
  auto there = file_steps::read_closed(calls, path, rights == privacy::with_group);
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
