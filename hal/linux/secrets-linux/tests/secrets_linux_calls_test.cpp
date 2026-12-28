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
#include <linux/fs.h>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <sys/file.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vtr/core/failure.hpp>
#include <vtr/secrets/error.hpp>
#include <vtr/secrets/system.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using secrets::error;

namespace {

// What the calls below do: `failing` fails with `why` the `at`-th time, or each time for 0.
struct plan {
  std::string_view failing;
  int why = 0;
  int at = 0;
  bool then_die = false;     // instead of failing, the program is killed there
  bool no_renameat2 = false; // as on an old kernel
  int seen = 0;
  int folders_flushed = 0;
};
plan now;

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
  return static_cast<int>(::syscall(SYS_openat, AT_FDCWD, path, how, mode));
}
int renameat2(int from, const char* old_name, int to, const char* new_name, unsigned how) noexcept {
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
