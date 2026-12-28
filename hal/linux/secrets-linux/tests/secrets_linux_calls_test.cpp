// What secrets-linux does when a call of the system fails, is interrupted, or is the last one of
// the program. This program has calls of its own in the place of the C library's: they count, do
// as they are told, and otherwise ask the kernel.
#include <array>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdarg>
#include <cstddef>
#include <cstdlib>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <functional>
#include <grp.h>
#include <linux/fs.h>
#include <optional>
#include <pwd.h>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <sys/file.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>
#include <utility>
#include <vector>
#include <vtr/core/failure.hpp>
#include <vtr/secrets/error.hpp>
#include <vtr/secrets/system.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using secrets::error;

namespace {

// What the calls below do: `failing` fails with `why` the `at`-th time, or each time for 0.
struct plan {
  std::string_view failing = {};
  int why = 0;
  int at = 0;
  bool then_die = false;     // instead of failing, the program is killed there
  bool no_renameat2 = false; // as on an old kernel
  int seen = 0;
  int folders_flushed = 0;
  // The program is the administrator: what it makes is the administrator's, and all else, which was
  // there before, is another user's.
  bool as_root = false;
  std::set<::ino_t> of_root = {};
  // The group of all files and folders, in which the program is not alone.
  std::optional<::gid_t> group = {};
  std::set<::ino_t> of_another = {}; // these are another user's
  // What the lists of names say of the program's user and of any group; without it, neither has a
  // name.
  struct names {
    ::gid_t users_group = 0;
    std::string group = {};
    std::vector<std::string> people = {}; // the group's
  };
  std::optional<names> known_names = {};
  // Whether a folder or a file has a list of further people, which shows as the group's rights.
  bool list_on_folder = false;
  bool list_on_file = false;
  std::function<void()> before_name = {}; // runs when a new file is about to get its name
  std::function<void()> after_open = {};  // runs when the first file or folder is open
};
plan now;

// As the kernel says it, and then as the plan does.
int look(int from, const char* path, struct ::stat* out, int how) {
  const auto done = static_cast<int>(::syscall(SYS_newfstatat, from, path, out, how));
  if (done == 0 && now.as_root && now.of_root.contains(out->st_ino))
    out->st_uid = 0;
  if (done == 0 && now.of_another.contains(out->st_ino))
    out->st_uid = 54'321;
  if (done == 0 && now.group)
    out->st_gid = *now.group;
  return done;
}

// Whether this call fails.
bool stops(std::string_view what) {
  if (what != now.failing || (++now.seen != now.at && now.at != 0))
    return false;
  if (now.then_die)
    (void)::kill(::getpid(), SIGKILL);
  errno = now.why;
  return true;
}

} // namespace

extern "C" {
int fsync(int file) {
  struct ::stat about{};
  const bool folder = ::fstat(file, &about) == 0 && S_ISDIR(about.st_mode);
  if (stops(folder ? "fsync folder" : "fsync"))
    return -1;
  now.folders_flushed += folder;
  return static_cast<int>(::syscall(SYS_fsync, file));
}
int open(const char* path, int how, ...) {
  if (stops("open"))
    return -1;
  std::va_list more;
  va_start(more, how);
  const int mode = (how & O_CREAT) != 0 ? va_arg(more, int) : 0;
  va_end(more);
  const auto made = static_cast<int>(::syscall(SYS_openat, AT_FDCWD, path, how, mode));
  struct ::stat about{};
  if (made >= 0 && now.as_root && (how & O_CREAT) != 0 &&
      look(made, "", &about, AT_EMPTY_PATH) == 0)
    now.of_root.insert(about.st_ino);
  if (made >= 0 && now.after_open)
    std::exchange(now.after_open, nullptr)();
  return made;
}
// What an optimizing GCC calls in the place of an open without a mode.
int __open_2(const char* path, int how) { return open(path, how); }
int getpwuid_r(::uid_t, ::passwd* out, char*, std::size_t, ::passwd** found) {
  static char name[] = "me";
  *found = now.known_names ? out : nullptr;
  if (now.known_names) {
    out->pw_name = name;
    out->pw_gid = now.known_names->users_group;
  }
  return 0;
}
int getgrgid_r(::gid_t, ::group* out, char*, std::size_t, ::group** found) {
  static std::vector<char*> people;
  *found = now.known_names ? out : nullptr;
  if (now.known_names) {
    people.clear();
    for (std::string& one : now.known_names->people)
      people.push_back(one.data());
    people.push_back(nullptr);
    out->gr_name = now.known_names->group.data();
    out->gr_mem = people.data();
  }
  return 0;
}
::ssize_t getxattr(const char*, const char*, void*, std::size_t) noexcept {
  errno = ENODATA;
  return now.list_on_folder ? 44 : -1;
}
::ssize_t fgetxattr(int, const char*, void*, std::size_t) noexcept {
  errno = ENODATA;
  return now.list_on_file ? 44 : -1;
}
::uid_t geteuid() noexcept {
  return now.as_root ? 0 : static_cast<::uid_t>(::syscall(SYS_geteuid));
}
int stat(const char* path, struct ::stat* out) noexcept { return look(AT_FDCWD, path, out, 0); }
int lstat(const char* path, struct ::stat* out) noexcept {
  return look(AT_FDCWD, path, out, AT_SYMLINK_NOFOLLOW);
}
int fstat(int file, struct ::stat* out) noexcept { return look(file, "", out, AT_EMPTY_PATH); }
int renameat2(int from, const char* old_name, int to, const char* new_name, unsigned how) noexcept {
  if (now.before_name)
    std::exchange(now.before_name, nullptr)();
  if (stops("renameat2"))
    return -1;
  if (now.no_renameat2) {
    errno = ENOSYS;
    return -1;
  }
  return static_cast<int>(::syscall(SYS_renameat2, from, old_name, to, new_name, how));
}
int unlink(const char* path) noexcept {
  if (stops("unlink"))
    return -1;
  return static_cast<int>(::syscall(SYS_unlinkat, AT_FDCWD, path, 0));
}
int flock(int file, int how) noexcept {
  if (stops("flock"))
    return -1;
  return static_cast<int>(::syscall(SYS_flock, file, how));
}
}

namespace {

// A directory of this test's own, which goes with it.
struct directory {
  std::filesystem::path path;
  directory() {
    std::string name = (std::filesystem::temp_directory_path() / "vtr-secrets-XXXXXX").string();
    if (::mkdtemp(name.data()) != nullptr)
      path = name;
  }
  ~directory() {
    now = {};
    std::error_code ignored;
    std::filesystem::remove_all(path, ignored);
  }
  directory(const directory&) = delete;
  directory& operator=(const directory&) = delete;
  [[nodiscard]] std::string operator/(std::string_view name) const {
    return (path / name).string();
  }
  [[nodiscard]] std::size_t files() const {
    std::size_t count = 0;
    for ([[maybe_unused]] const auto& each : std::filesystem::directory_iterator(path))
      ++count;
    return count;
  }
};

std::span<const std::byte> bytes_of(std::string_view text) {
  return std::as_bytes(std::span(text));
}

template <class Call>
std::optional<error> refusal_of(Call call) {
  try {
    call();
  } catch (const failure& e) {
    for (const auto& each : errors_of(error{}).entries)
      if (e.is(each.code))
        return each.code;
  }
  return std::nullopt;
}

std::string read_or_make(const std::string& path, std::string_view fresh) {
  return std::string(secrets::read_or_make(path, [&] { return bytes_of(fresh); }).text());
}

// The number of the signal that ended a child that runs `call`, or 0.
template <class Call>
int killed(Call call) {
  const ::pid_t child = ::fork();
  if (child == 0) {
    try {
      call();
    } catch (...) {
      ::_exit(1);
    }
    ::_exit(0);
  }
  int how = 0;
  if (child < 0 || ::waitpid(child, &how, 0) != child)
    return -1;
  return WIFSIGNALED(how) ? WTERMSIG(how) : 0;
}

// The files in `at` but `name` itself, made two minutes older.
std::size_t age_the_others(const directory& at, std::string_view name) {
  std::size_t count = 0;
  for (const auto& each : std::filesystem::directory_iterator(at.path))
    if (each.path().filename() != name) {
      ++count;
      std::filesystem::last_write_time(each.path(), std::filesystem::file_time_type::clock::now() -
                                                        std::chrono::minutes(2));
    }
  return count;
}

} // namespace

TEST_CASE("secrets linux calls: the folder goes to the disk before a secret is given out") {
  const directory at;
  const std::string path = at / "a.key";
  const auto flushed_by = [](auto call) {
    now = {};
    call();
    return now.folders_flushed;
  };
  CHECK_EQ(flushed_by([&] { (void)read_or_make(path, "first"); }), 1);
  // Whoever made it may have ended before that.
  CHECK_EQ(flushed_by([&] { (void)read_or_make(path, "x"); }), 1);
  CHECK_EQ(flushed_by([&] { (void)secrets::detail::read_closed(path); }), 1);
  CHECK_EQ(flushed_by([&] { secrets::replace(path, bytes_of("second")); }), 1);
  CHECK_EQ(flushed_by([&] { secrets::make(at / "b.key", bytes_of("x")); }), 1);
  // And when it does not: a secret that may be gone tomorrow is not given out.
  for (const int why : {EIO, ENOSPC}) {
    now = {.failing = "fsync folder", .why = why};
    CHECK(refusal_of([&] { (void)read_or_make(path, "x"); }) == error::perhaps_lost);
    CHECK(refusal_of([&] { (void)read_or_make(at / "c.key", "x"); }) == error::perhaps_lost);
    CHECK(refusal_of([&] { (void)secrets::detail::read_closed(path); }) == error::perhaps_lost);
  }
  // A disk that has no such call for a folder has nothing to say.
  now = {.failing = "fsync folder", .why = EINVAL};
  CHECK_EQ(read_or_make(path, "x"), "second");
  // Nor does a folder that this user may put files in and not list.
  now = {};
  REQUIRE(::chmod(at.path.c_str(), 0300) == 0);
  CHECK_EQ(read_or_make(path, "x"), "second");
  CHECK_EQ(read_or_make(at / "d.key", "fourth"), "fourth");
  REQUIRE(::chmod(at.path.c_str(), 0700) == 0);
}

TEST_CASE("secrets linux calls: the folders of a program's place go to the disk too") {
  const directory at;
  const auto flushed_in = [&](const char* data) {
    REQUIRE(::setenv("HOME", at.path.c_str(), 1) == 0);
    REQUIRE((data != nullptr ? ::setenv("XDG_DATA_HOME", data, 1) : ::unsetenv("XDG_DATA_HOME")) ==
            0);
    now = {};
    (void)secrets::path_for("program", "a.key");
    return now.folders_flushed;
  };
  CHECK_EQ(flushed_in(at.path.c_str()), 1);
  CHECK_EQ(flushed_in(nullptr), 3); // .local, share and the program's
  CHECK_EQ(flushed_in(nullptr), 3); // whoever made them may have ended before that
}

TEST_CASE("secrets linux calls: a signal in between changes nothing") {
  const directory at;
  for (const std::string_view call : {"open", "fsync", "fsync folder", "flock"})
    for (int time = 1; time <= 4; ++time) {
      const std::string path = at / (std::string(call) + std::to_string(time));
      now = {.failing = call, .why = EINTR, .at = time};
      CHECK_EQ(read_or_make(path, "mine"), "mine");
      now = {.failing = call, .why = EINTR, .at = time};
      CHECK_EQ(read_or_make(path, "x"), "mine");
      now = {.failing = call, .why = EINTR, .at = time};
      CHECK(secrets::lock(path).has_value());
    }
}

TEST_CASE("secrets linux calls: a container that forbids renameat2 gets it by a second name") {
  const directory at;
  for (const int why : {EPERM, EINVAL, ENOSYS}) {
    const std::string path = at / std::to_string(why);
    now = {.failing = "renameat2", .why = why};
    secrets::make(path, bytes_of("first"));
    CHECK(refusal_of([&] { secrets::make(path, bytes_of("second")); }) == error::already_there);
    CHECK_EQ(secrets::read(path)->content.text(), "first");
  }
  CHECK_EQ(at.files(), 3u);
  now = {.failing = "renameat2", .why = EACCES};
  CHECK(refusal_of([&] { secrets::make(at / "a.key", bytes_of("x")); }) == error::cannot_write);
  CHECK_EQ(at.files(), 3u);
}

TEST_CASE("secrets linux calls: killed at any step, the next start has one secret") {
  struct step {
    std::string_view call;
    int at;
    bool named; // whether the file has its name by then
  };
  // The trial's file is made and removed first.
  for (const step& one : {step{"unlink", 1, false}, step{"fsync", 1, false},
                          step{"renameat2", 1, false}, step{"fsync folder", 1, true}}) {
    const directory at;
    const std::string path = at / "a.key";
    CHECK_EQ(killed([&] {
               now = {.failing = one.call, .at = one.at, .then_die = true};
               (void)read_or_make(path, "first");
             }),
             SIGKILL);
    CHECK_EQ(at.files(), 1u);
    CHECK_EQ(age_the_others(at, "a.key"), one.named ? 0u : 1u);
    CHECK_EQ(read_or_make(path, "second"), one.named ? "first" : "second");
    CHECK_EQ(at.files(), 1u); // what was left is gone
  }
}

TEST_CASE("secrets linux calls: a secret that was left under a drawn name goes with a next call") {
  const directory at;
  const std::string path = at / "a.key";
  for (const bool changed : {false, true}) {
    // The program ends between the second name and the end of the first. The trial's file is the
    // first one that is unlinked.
    std::filesystem::remove(path);
    CHECK_EQ(killed([&] {
               now = {.failing = "unlink", .at = 2, .then_die = true, .no_renameat2 = true};
               (void)read_or_make(path, "live");
             }),
             SIGKILL);
    CHECK_EQ(at.files(), 2u);
    CHECK_EQ(read_or_make(path, "x"), "live");
    CHECK_EQ(at.files(), 2u); // it may be another program's that is just being made
    CHECK_EQ(age_the_others(at, "a.key"), 1u);
    if (changed)
      secrets::replace(path, bytes_of("live"));
    else
      CHECK_EQ(read_or_make(path, "x"), "live");
    CHECK_EQ(at.files(), 1u);
  }
  // Nothing else goes: another file's, and what only looks so.
  for (const char* const other :
       {"b.key.0123456789abcdef.new", "a.key.0123456789abcdef.old", "a.key.mine.new", "a.key.new"})
    std::ofstream(at / other) << "mine";
  CHECK_EQ(age_the_others(at, "a.key"), 4u);
  secrets::replace(path, bytes_of("fresh"));
  CHECK_EQ(at.files(), 5u);
}

TEST_CASE("secrets linux calls: a program that slept while its file was swept makes it once more") {
  const directory at;
  const std::string path = at / "a.key";
  const auto sweep_all = [&] {
    for (const auto& each : std::filesystem::directory_iterator(at.path))
      if (each.path() != path)
        std::filesystem::remove(each.path());
  };
  now.before_name = sweep_all;
  CHECK_EQ(read_or_make(path, "first"), "first");
  CHECK_EQ(read_or_make(path, "x"), "first");
  // A folder that is gone too is no reason to go on for ever.
  now.before_name = [&] { std::filesystem::remove_all(at.path / "in"); };
  REQUIRE(std::filesystem::create_directory(at.path / "in"));
  CHECK(refusal_of([&] { secrets::make(at / "in/a.key", bytes_of("x")); }) == error::cannot_write);
}

TEST_CASE("secrets linux calls: the administrator is led nowhere by another user's link") {
  const directory at;
  now.as_root = true;
  // A folder of the administrator's with a file whose content the other user knows, and one of
  // that user's.
  const std::string ours = at / "ours", theirs = at / "theirs";
  for (const std::string& each : {ours, theirs}) {
    REQUIRE(std::filesystem::create_directory(each));
    REQUIRE(::chmod(each.c_str(), 0755) == 0); // whatever the umask is: only its owner writes
  }
  struct ::stat about{};
  REQUIRE(::stat(ours.c_str(), &about) == 0);
  now.of_root.insert(about.st_ino);
  secrets::make(ours + "/known", bytes_of("known"));
  const auto refused = [&](const std::string& path, error reading = error::folder_is_open) {
    CHECK(refusal_of([&] { (void)read_or_make(path, "x"); }) == error::folder_is_open);
    CHECK(refusal_of([&] { (void)secrets::detail::read_closed(path); }) == reading);
    CHECK(refusal_of([&] { secrets::replace(path, bytes_of("x")); }) == error::folder_is_open);
    CHECK(refusal_of([&] { secrets::replace(path, bytes_of("x"), secrets::if_possible); }) ==
          error::folder_is_open);
    CHECK(refusal_of([&] { (void)secrets::lock(path); }) == error::cannot_lock);
    CHECK_EQ(secrets::read(ours + "/known")->content.text(), "known");
  };
  REQUIRE(::symlink((ours + "/known").c_str(), (theirs + "/link").c_str()) == 0);
  refused(theirs + "/link");
  CHECK(secrets::read(theirs + "/link")->others_can_write == secrets::known::yes);
  CHECK(secrets::read(theirs + "/link")->others_can_read == secrets::known::no);
  CHECK(secrets::read(theirs + "/link")->because == error::folder_is_open);
  // Also when the user takes the link away as soon as it has led the administrator.
  now.after_open = [&] { (void)::unlink((theirs + "/link").c_str()); };
  const auto led = secrets::read(theirs + "/link");
  REQUIRE(led.has_value());
  CHECK(led->others_can_write == secrets::known::yes);
  CHECK(led->because == error::folder_is_open);
  REQUIRE(::symlink((ours + "/known").c_str(), (theirs + "/link").c_str()) == 0);
  // Also on the way, and to nothing.
  REQUIRE(::symlink((theirs + "/link").c_str(), (ours + "/first").c_str()) == 0);
  refused(ours + "/first");
  REQUIRE(::symlink((ours + "/new").c_str(), (theirs + "/dangling").c_str()) == 0);
  refused(theirs + "/dangling", error::not_there);
  CHECK(!std::filesystem::exists(ours + "/new"));
  // In a folder like /tmp too, but for a link that the administrator made there.
  now.of_root.insert([&] {
    REQUIRE(::stat(theirs.c_str(), &about) == 0);
    return about.st_ino;
  }());
  REQUIRE(::chmod(theirs.c_str(), 01777) == 0);
  refused(theirs + "/link");
  REQUIRE(::lstat((theirs + "/link").c_str(), &about) == 0);
  now.of_root.insert(about.st_ino);
  CHECK_EQ(read_or_make(theirs + "/link", "x"), "known");
}

TEST_CASE("secrets linux calls: the volume of a container, whose group is meant") {
  const directory at;
  const std::string path = at / "a.key";
  constexpr auto with_group = secrets::with_group;
  const auto draw = [] { return bytes_of("first"); };
  const auto got = [&] {
    return std::string(secrets::read_or_make(path, draw, with_group).text());
  };
  const auto closed = [&] {
    return std::string(secrets::detail::read_closed(path, with_group).text());
  };
  const auto refused = [&](error why) {
    CHECK(refusal_of([&] { (void)got(); }) == why);
    CHECK(refusal_of([&] { (void)closed(); }) == why);
  };
  REQUIRE(::chmod(at.path.c_str(), 02775) == 0);
  now.group = 54'321; // whose name and people nobody here knows
  CHECK(refusal_of([&] { (void)read_or_make(path, "x"); }) == error::folder_is_open);
  CHECK_EQ(at.files(), 0u);
  CHECK_EQ(got(), "first");
  CHECK_EQ(std::filesystem::status(path).permissions(), std::filesystem::perms(0600));
  // The next start finds the file with the rights of the folder.
  REQUIRE(::chmod(path.c_str(), 0660) == 0);
  CHECK_EQ(got(), "first");
  CHECK_EQ(closed(), "first");
  CHECK(refusal_of([&] { (void)read_or_make(path, "x"); }) == error::given_to_others);
  CHECK(refusal_of([&] { secrets::replace(path, bytes_of("x")); }) == error::folder_is_open);
  secrets::replace(path, bytes_of("second"), with_group);
  secrets::make(at / "b.key", bytes_of("x"), with_group);
  CHECK_EQ(got(), "second");
  // Further people on a list are not that group.
  REQUIRE(::chmod(path.c_str(), 0660) == 0);
  now.list_on_file = true;
  refused(error::given_to_others);
  now.list_on_file = false;
  now.list_on_folder = true;
  refused(error::folder_is_open);
  now.list_on_folder = false;
  // Everybody else is another all the same.
  REQUIRE(::chmod(path.c_str(), 0664) == 0);
  refused(error::others_can_use);
  REQUIRE(::chmod(path.c_str(), 0660) == 0);
  REQUIRE(::chmod(at.path.c_str(), 02777) == 0);
  refused(error::folder_is_open);
  CHECK(refusal_of([&] { secrets::replace(path, bytes_of("x"), with_group); }) ==
        error::folder_is_open);
}

TEST_CASE("secrets linux calls: a group is one's own when nobody else is in it") {
  const directory at;
  const std::string path = at / "a.key";
  REQUIRE(::chmod(at.path.c_str(), 0775) == 0);
  constexpr ::gid_t folders = 54'321;
  struct row {
    plan::names names;
    bool own;
  };
  const std::vector<row> rows{
      {{folders, "me", {}}, true},         {{folders, "me", {"me"}}, true},
      {{folders, "me", {"other"}}, false}, {{folders, "me", {"me", "other"}}, false},
      {{folders, "users", {}}, false},     {{100, "me", {}}, false}};
  for (const row& one : rows) {
    now = {.group = folders, .known_names = one.names};
    if (one.own)
      CHECK_EQ(read_or_make(path, "mine"), "mine");
    else
      CHECK(refusal_of([&] { (void)read_or_make(path, "x"); }) == error::folder_is_open);
  }
  // Further people on a list show as this group.
  now = {.group = folders, .known_names = rows[0].names, .list_on_folder = true};
  CHECK(refusal_of([&] { (void)read_or_make(path, "x"); }) == error::folder_is_open);
  // Where neither has a name, equal numbers have to do.
  now = {.group = static_cast<::gid_t>(::geteuid())};
  CHECK_EQ(read_or_make(path, "x"), "mine");
  now = {.group = folders};
  CHECK(refusal_of([&] { (void)read_or_make(path, "x"); }) == error::folder_is_open);
}

TEST_CASE("secrets linux calls: another user's folder keeps no secret of ours") {
  const directory at;
  const std::string path = at / "a.key";
  CHECK_EQ(read_or_make(path, "mine"), "mine");
  struct ::stat about{};
  REQUIRE(::stat(at.path.c_str(), &about) == 0);
  now.of_another.insert(about.st_ino);
  CHECK(refusal_of([&] { (void)read_or_make(path, "x"); }) == error::folder_is_open);
  CHECK(refusal_of([&] { (void)read_or_make(at / "b.key", "x"); }) == error::folder_is_open);
  CHECK(secrets::read(path)->others_can_write == secrets::known::yes);
  CHECK_EQ(at.files(), 1u);
}

TEST_CASE("secrets linux calls: the administrator's program works in a user's home") {
  const directory at;
  now.as_root = true;
  const std::string path = at / "a.key";
  CHECK_EQ(read_or_make(path, "first"), "first");
  CHECK_EQ(read_or_make(path, "x"), "first");
  secrets::replace(path, bytes_of("new"));
  CHECK_EQ(read_or_make(path, "x"), "new");
  CHECK(secrets::lock(path).has_value());
  // The user's own file in its place is another user's.
  REQUIRE(std::filesystem::remove(path));
  now = {}; // the new file may get the old one's number
  (void)read_or_make(path, "theirs");
  now.as_root = true;
  CHECK(refusal_of([&] { (void)read_or_make(path, "x"); }) == error::somebody_elses);
}

TEST_CASE("secrets linux calls: where there can be no lock, nobody is told that it is taken") {
  const directory at;
  const std::string path = at / "a.key";
  CHECK(refusal_of([&] { (void)secrets::lock(at / "nowhere/a.key"); }) == error::cannot_lock);
  for (const int why : {ENOLCK, EOPNOTSUPP}) {
    now = {.failing = "flock", .why = why};
    CHECK(refusal_of([&] { (void)secrets::lock(path); }) == error::cannot_lock);
  }
  for (const int why : {EMFILE, EACCES}) {
    now = {.failing = "open", .why = why};
    CHECK(refusal_of([&] { (void)secrets::lock(path); }) == error::cannot_lock);
  }
  now = {};
  CHECK(secrets::lock(path).has_value());
}
