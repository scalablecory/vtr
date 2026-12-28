// The calls of <vtr/secrets/system.hpp> on Linux's own files and a terminal of this test's own. The
// steps between them are tested over made-up ones, in secrets' tests.
#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <grp.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <optional>
#include <pwd.h>
#include <sched.h>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <termios.h>
#include <thread>
#include <unistd.h>
#include <utility>
#include <vector>
#include <vtr/core/failure.hpp>
#include <vtr/random/system.hpp>
#include <vtr/secrets/error.hpp>
#include <vtr/secrets/system.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using secrets::error;
using secrets::known;

namespace {

// A directory of this test's own, which goes with it.
struct directory {
  std::string path;
  directory() {
    std::string name = (std::filesystem::temp_directory_path() / "vtr-secrets-XXXXXX").string();
    if (::mkdtemp(name.data()) != nullptr)
      path = name;
  }
  ~directory() {
    std::error_code ignored;
    std::filesystem::remove_all(path, ignored);
  }
  directory(const directory&) = delete;
  directory& operator=(const directory&) = delete;
  [[nodiscard]] std::string operator/(std::string_view name) const {
    return path + "/" + std::string(name);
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

// 32 bytes of chance, as text of what they are.
std::string read_or_make(const std::string& path) {
  return std::string(secrets::read_or_make(path, [] {
                       std::array<std::byte, 32> drawn{};
                       random::system_source chance;
                       if (!chance.fill(drawn))
                         raise<io_failure>(errc::io_failure);
                       return drawn;
                     }).text());
}

// The exit status of a child that runs `call`, or 256 and the number of the signal that ended it.
template <class Call>
int in_child(Call call) {
  const ::pid_t child = ::fork();
  if (child == 0) {
    int status = 99;
    try {
      status = call();
    } catch (...) {
      status = 98;
    }
    ::_exit(status);
  }
  int how = 0;
  if (child < 0 || ::waitpid(child, &how, 0) != child)
    return -1;
  return WIFEXITED(how) ? WEXITSTATUS(how) : 256 + WTERMSIG(how);
}

// Lets one call of the system fail with `why` from now on, in this process.
bool refuse(std::uint32_t call, std::uint32_t why) {
  std::array<::sock_filter, 4> steps{{
      BPF_STMT(BPF_LD | BPF_W | BPF_ABS, 0), // seccomp_data's nr
      BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, call, 0, 1),
      BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | why),
      BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),
  }};
  const ::sock_fprog all{steps.size(), steps.data()};
  return ::prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) == 0 &&
         ::prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &all) == 0;
}

} // namespace

TEST_CASE("secrets linux: made once, for its user alone, and read after that") {
  const directory at;
  const std::string path = at / "a.key";
  const ::mode_t before = ::umask(0); // the most open one
  const std::string first = read_or_make(path);
  (void)::umask(before);
  CHECK_EQ(first.size(), 32u);
  struct ::stat about{};
  REQUIRE(::stat(path.c_str(), &about) == 0);
  CHECK_EQ(about.st_mode & 07777u, 0600u);
  CHECK(read_or_make(path) == first);
  CHECK_EQ(at.files(), 1u);
  const auto there = secrets::read(path);
  REQUIRE(there.has_value());
  CHECK(there->others_can_read == known::no && there->others_can_write == known::no);
  REQUIRE(::symlink("a.key", (at / "link").c_str()) == 0);
  CHECK(read_or_make(at / "link") == first);
}

TEST_CASE("secrets linux: a file that others can use is refused, and stays") {
  const directory at;
  const std::string path = at / "a.key";
  const std::string first = read_or_make(path);
  for (const ::mode_t mode : {0640u, 0604u, 0620u, 0602u}) {
    REQUIRE(::chmod(path.c_str(), mode) == 0);
    CHECK(refusal_of([&] { (void)read_or_make(path); }) == error::others_can_use);
    const auto there = secrets::read(path);
    REQUIRE(there.has_value());
    CHECK(there->content.text() == first);
    CHECK((there->others_can_read == known::yes) == ((mode & 0044u) != 0));
    CHECK((there->others_can_write == known::yes) == ((mode & 0022u) != 0));
  }
  REQUIRE(::chmod(path.c_str(), 0400) == 0); // nor its user can change it: good
  CHECK(read_or_make(path) == first);
}

TEST_CASE("secrets linux: the administrator is no other, and any other user is") {
  struct ::stat about{};
  if (::stat("/etc/passwd", &about) != 0 || about.st_uid != 0 || (about.st_mode & 022u) != 0 ||
      ::geteuid() == 0)
    SKIP("needs a file of root's, and not to be root");
  const auto own = secrets::read("/etc/passwd");
  REQUIRE(own.has_value());
  CHECK(own->others_can_write == known::no);
  // Everybody can read it, and that is the administrator's will.
  CHECK(refusal_of([] { (void)read_or_make("/etc/passwd"); }) == error::given_to_others);
  // In a user namespace that knows this user alone, root's files are somebody's.
  const int status = in_child([] {
    const std::string map = "0 " + std::to_string(::geteuid()) + " 1";
    if (::unshare(CLONE_NEWUSER) != 0 || !(std::ofstream("/proc/self/uid_map") << map).flush())
      return 77;
    const auto there = secrets::read("/etc/passwd");
    if (!there || there->others_can_write != known::yes)
      return 1;
    return refusal_of([] { (void)read_or_make("/etc/passwd"); }) == error::somebody_elses ? 0 : 2;
  });
  if (status == 77)
    SKIP("this system lets no user make a namespace");
  CHECK_EQ(status, 0);
}

TEST_CASE("secrets linux: what is no file, and where nothing can be made") {
  const directory at;
  CHECK(refusal_of([&] { (void)read_or_make(at.path); }) == error::cannot_read);
  REQUIRE(::mkfifo((at / "pipe").c_str(), 0600) == 0); // which does not hold it up
  CHECK(refusal_of([&] { (void)read_or_make(at / "pipe"); }) == error::cannot_read);
  REQUIRE(::symlink("nowhere", (at / "link").c_str()) == 0);
  CHECK(refusal_of([&] { (void)read_or_make(at / "link"); }) == error::cannot_read);
  std::ofstream(at / "empty").flush();
  REQUIRE(::chmod((at / "empty").c_str(), 0600) == 0);
  CHECK(refusal_of([&] { (void)read_or_make(at / "empty"); }) == error::empty);
  CHECK(refusal_of([&] { (void)read_or_make(at / "no/a.key"); }) == error::cannot_write);
  CHECK(refusal_of([&] { secrets::replace(at.path, bytes_of("x")); }) == error::cannot_write);
  CHECK(!secrets::read(at / "no/a.key").has_value());
  CHECK_EQ(at.files(), 3u);
  // /proc has rights that nobody can give away, and no new files.
  CHECK(refusal_of([&] { (void)read_or_make("/proc/a.key"); }) == error::cannot_write);
  // A file whose size the system calls 0.
  const auto version = secrets::read("/proc/version", secrets::any_size);
  REQUIRE(version.has_value());
  CHECK(!version->content.empty());
  CHECK(refusal_of([&] { (void)secrets::read("/proc/version", 3); }) == error::too_long);
}

TEST_CASE("secrets linux: a full disk leaves nothing, and the old file as it was") {
  const directory at;
  const std::string path = at / "a.key";
  secrets::make(path, bytes_of("old"));
  const int status = in_child([&] {
    const ::rlimit most{1000, 1000};
    if (::setrlimit(RLIMIT_FSIZE, &most) != 0 || ::signal(SIGXFSZ, SIG_IGN) == SIG_ERR)
      return 1;
    const std::string much(5000, 'x');
    if (refusal_of([&] { secrets::replace(path, bytes_of(much)); }) != error::disk_full)
      return 2;
    if (refusal_of([&] { secrets::make(at / "b.key", bytes_of(much)); }) != error::disk_full)
      return 3;
    return 0;
  });
  CHECK_EQ(status, 0);
  CHECK_EQ(at.files(), 1u);
  CHECK_EQ(secrets::read(path)->content.text(), "old");
}

TEST_CASE("secrets linux: a kernel without renameat2 makes it in one step too") {
  const directory at;
  const int status = in_child([&] {
    if (!refuse(__NR_renameat2, ENOSYS))
      return 77;
    secrets::make(at / "a.key", bytes_of("first"));
    if (refusal_of([&] { secrets::make(at / "a.key", bytes_of("second")); }) !=
        error::already_there)
      return 1;
    return at.files() == 1 && secrets::read(at / "a.key")->content.text() == "first" ? 0 : 2;
  });
  if (status == 77)
    SKIP("no filter for calls of the system here");
  CHECK_EQ(status, 0);
}

TEST_CASE("secrets linux: a disk that does not write is told") {
  const directory at;
  const int status = in_child([&] {
    if (!refuse(__NR_fsync, EIO))
      return 77;
    if (refusal_of([&] { secrets::make(at / "a.key", bytes_of("first")); }) != error::cannot_write)
      return 1;
    return at.files() == 0 ? 0 : 2;
  });
  if (status == 77)
    SKIP("no filter for calls of the system here");
  CHECK_EQ(status, 0);
}

TEST_CASE("secrets linux: programs and threads that make it at once all have the same") {
  const directory at;
  constexpr int rounds = 30, programs = 4, threads = 2;
  for (int round = 0; round < rounds; ++round) {
    const std::string path = at / ("key" + std::to_string(round));
    std::array<int, 2> pipe{};
    REQUIRE(::pipe(pipe.data()) == 0);
    std::vector<::pid_t> children;
    for (int i = 0; i < programs; ++i) {
      const ::pid_t child = ::fork();
      if (child == 0) {
        int failed = 0;
        std::vector<std::jthread> all;
        for (int t = 0; t < threads; ++t)
          all.emplace_back([&] {
            const std::string mine = read_or_make(path);
            if (::write(pipe[1], mine.data(), 32) != 32)
              ::_exit(1);
          });
        all.clear();
        ::_exit(failed);
      }
      children.push_back(child);
    }
    ::close(pipe[1]);
    std::set<std::string> found;
    std::array<char, 32> one{};
    int answers = 0;
    while (::read(pipe[0], one.data(), one.size()) == 32) {
      ++answers;
      found.emplace(one.data(), one.size());
    }
    ::close(pipe[0]);
    for (const ::pid_t child : children) {
      int how = 0;
      REQUIRE(::waitpid(child, &how, 0) == child);
      CHECK_EQ(how, 0);
    }
    CHECK_EQ(answers, programs * threads);
    CHECK_EQ(found.size(), 1u);
  }
  CHECK_EQ(at.files(), static_cast<std::size_t>(rounds));
}

TEST_CASE("secrets linux: one at a time has the lock, and it ends with it") {
  const directory at, elsewhere;
  {
    const auto first = secrets::lock(at / "a.key");
    CHECK(first.has_value());
    CHECK(!secrets::lock(at / "a.key").has_value());
    CHECK(secrets::lock(elsewhere / "a.key").has_value());
    CHECK_EQ(in_child([&] { return secrets::lock(at / "a.key").has_value() ? 1 : 0; }), 0);
    secrets::replace(at / "a.key", bytes_of("x")); // which asks for none
  }
  {
    auto again = secrets::lock(at / "a.key");
    REQUIRE(again.has_value());
    const auto moved = std::move(*again);
    again.reset();
    CHECK(!secrets::lock(at / "a.key").has_value());
  }
  CHECK(secrets::lock(at / "a.key").has_value());
  CHECK_EQ(at.files(), 1u);
}

TEST_CASE("secrets linux: a link leads to the file, for a new secret and for the lock too") {
  const directory at;
  const std::string real = at / "real/a.key", link = at / "a.key";
  REQUIRE(std::filesystem::create_directory(at / "real"));
  secrets::make(real, bytes_of("old"));
  REQUIRE(::symlink("real/a.key", (at / "middle").c_str()) == 0);
  REQUIRE(::symlink((at / "middle").c_str(), link.c_str()) == 0);
  {
    const auto mine = secrets::lock(link);
    CHECK(mine.has_value() && !secrets::lock(real).has_value());
  }
  secrets::replace(link, bytes_of("new"));
  CHECK_EQ(secrets::read(real)->content.text(), "new");
  CHECK(std::filesystem::is_symlink(link) && std::filesystem::is_symlink(at / "middle"));
  CHECK_EQ(at.files(), 3u);
  REQUIRE(::symlink("circle", (at / "circle").c_str()) == 0);
  CHECK(refusal_of([&] { secrets::replace(at / "circle", bytes_of("x")); }) == error::cannot_write);
  CHECK(refusal_of([&] { (void)read_or_make(at / "circle"); }) == error::cannot_read);
}

TEST_CASE("secrets linux: a folder where others may exchange the file is refused") {
  const directory at;
  const std::string folder = at / "open", path = folder + "/a.key", link = at / "link";
  REQUIRE(std::filesystem::create_directory(folder));
  const std::string first = read_or_make(path);
  REQUIRE(::symlink(path.c_str(), link.c_str()) == 0);
  const auto refused = [](const std::string& what) {
    return refusal_of([&] { (void)read_or_make(what); }) == error::folder_is_open;
  };
  REQUIRE(::chmod(folder.c_str(), 0777) == 0);
  CHECK(refused(path) && refused(link) && refused(folder + "/new.key"));
  CHECK(refusal_of([&] { secrets::replace(path, bytes_of("x")); }) == error::folder_is_open);
  secrets::replace(path, bytes_of("x"), secrets::if_possible);
  CHECK(secrets::read(path)->others_can_write == known::yes);
  REQUIRE(::chmod(folder.c_str(), 01777) == 0); // as /tmp
  CHECK_EQ(read_or_make(path), "x");
  // The other way round: the link lies where others may change it.
  REQUIRE(::chmod(folder.c_str(), 0700) == 0);
  REQUIRE(::chmod(at.path.c_str(), 0777) == 0);
  CHECK(refused(link));
  CHECK_EQ(read_or_make(path), "x");
  REQUIRE(::chmod(at.path.c_str(), 0700) == 0);
  // A group that many systems give each user has nobody else in it.
  const ::passwd* const user = ::getpwuid(::geteuid());
  const ::group* const group = ::getgrgid(::getegid());
  if (user != nullptr && group != nullptr) {
    const bool alone = std::string_view(user->pw_name) == group->gr_name;
    REQUIRE(::chmod(folder.c_str(), 0775) == 0);
    CHECK(refused(path) == !alone);
  }
  // Any other group has.
  std::array<::gid_t, 64> groups{};
  const int count = ::getgroups(static_cast<int>(groups.size()), groups.data());
  for (int i = 0; i < count; ++i)
    if (const ::gid_t other = groups[static_cast<std::size_t>(i)];
        other != ::getegid() && ::chown(folder.c_str(), ~::uid_t{0}, other) == 0) {
      REQUIRE(::chmod(folder.c_str(), 0775) == 0);
      CHECK(refused(path));
      // And a file for such a group was given to it: closing it could stop another program.
      REQUIRE(::chmod(folder.c_str(), 0700) == 0);
      REQUIRE(::chown(path.c_str(), ~::uid_t{0}, other) == 0);
      REQUIRE(::chmod(path.c_str(), 0640) == 0);
      CHECK(refusal_of([&] { (void)read_or_make(path); }) == error::given_to_others);
      break;
    }
}

TEST_CASE("secrets linux: the strictest umask and the longest name are no trouble") {
  const directory at;
  const ::mode_t before = ::umask(0777);
  const std::string first = read_or_make(at / "a.key");
  (void)::umask(before);
  CHECK(read_or_make(at / "a.key") == first);
  struct ::stat about{};
  REQUIRE(::stat((at / "a.key").c_str(), &about) == 0);
  CHECK_EQ(about.st_mode & 07777u, 0600u);
  for (const std::size_t size : {std::size_t{233}, std::size_t{234}, std::size_t{255}}) {
    const std::string path = at / std::string(size, 'n');
    const std::string one = read_or_make(path);
    CHECK(read_or_make(path) == one);
  }
  CHECK_EQ(at.files(), 4u);
  CHECK(refusal_of([&] { (void)read_or_make(at / std::string(256, 'n')); }) ==
        error::name_too_long);
  CHECK(refusal_of([&] { secrets::replace(at / std::string(256, 'n'), bytes_of("x")); }) ==
        error::name_too_long);
}

TEST_CASE("secrets linux: a program's place is in its user's home, and is made") {
  const directory at;
  const auto in_home = [&](auto call) {
    return in_child([&] {
      ::unsetenv("XDG_DATA_HOME");
      if (::setenv("HOME", at.path.c_str(), 1) != 0)
        return 10;
      return call();
    });
  };
  const std::string mine = at / ".local/share/garage/garage.code";
  CHECK_EQ(in_home([&] {
             const std::string path = secrets::path_for("garage", "garage.code");
             if (path != mine)
               return 1;
             (void)read_or_make(path);
             return secrets::path_for("garage", "garage.code") == mine ? 0 : 2;
           }),
           0);
  CHECK(std::filesystem::exists(mine));
  struct ::stat about{};
  REQUIRE(::stat((at / ".local/share/garage").c_str(), &about) == 0);
  CHECK_EQ(about.st_mode & 07777u, 0700u);
  CHECK_EQ(in_home([&] {
             if (::setenv("XDG_DATA_HOME", (at / "data").c_str(), 1) != 0 ||
                 refusal_of([] { (void)secrets::path_for("a", "b"); }) != error::cannot_write ||
                 ::mkdir((at / "data").c_str(), 0700) != 0 ||
                 secrets::path_for("a", "b") != at / "data/a/b")
               return 1;
             // The specification: a path that is not whole is as good as none.
             (void)::setenv("XDG_DATA_HOME", "data", 1);
             if (secrets::path_for("a", "b") != at / ".local/share/a/b")
               return 2;
             (void)::unsetenv("HOME");
             if (refusal_of([] { (void)secrets::path_for("a", "b"); }) != error::no_place)
               return 3;
             (void)::setenv("HOME", "home", 1);
             return refusal_of([] { (void)secrets::path_for("a", "b"); }) == error::no_place ? 0
                                                                                             : 4;
           }),
           0);
  for (const auto& [program, file] : {std::pair("", "b"), std::pair("a", "../b")}) {
    bool refused = false;
    try {
      (void)secrets::path_for(program, file);
    } catch (const invalid_argument&) {
      refused = true;
    }
    CHECK(refused);
  }
}

TEST_CASE("secrets linux: a name without a directory is in the current one") {
  const directory at;
  CHECK_EQ(in_child([&] {
             if (::chdir(at.path.c_str()) != 0)
               return 1;
             secrets::make("a.key", bytes_of("here"));
             const auto one = secrets::lock("a.key");
             return one && !secrets::lock("./a.key") ? 0 : 2;
           }),
           0);
  CHECK_EQ(secrets::read(at / "a.key")->content.text(), "here");
}

namespace {

// A terminal of this test's own, with a program at it.
class terminal {
public:
  terminal() {
    keys_ = ::posix_openpt(O_RDWR | O_NOCTTY | O_CLOEXEC);
    if (keys_ >= 0 && ::grantpt(keys_) == 0 && ::unlockpt(keys_) == 0)
      screen_ = ::open(::ptsname(keys_), O_RDWR | O_NOCTTY | O_CLOEXEC);
  }
  ~terminal() {
    ::close(screen_);
    ::close(keys_);
  }
  terminal(const terminal&) = delete;
  terminal& operator=(const terminal&) = delete;
  [[nodiscard]] bool good() const { return screen_ >= 0; }
  [[nodiscard]] ::tcflag_t mode() const {
    ::termios now{};
    (void)::tcgetattr(screen_, &now);
    return now.c_lflag;
  }

  // Runs `program` at it, and types each part once the program hides what is typed. Returns as
  // in_child.
  template <class Program>
  int run(Program program, const std::vector<std::string>& parts) {
    const ::pid_t child = ::fork();
    if (child == 0) {
      if (::dup2(screen_, 0) != 0 || ::dup2(screen_, 2) != 2)
        ::_exit(97);
      ::alarm(20);
      ::_exit(program());
    }
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    const auto wait_for = [&](std::string_view shown) {
      while (screen.find(shown, seen_) == screen.npos && std::chrono::steady_clock::now() < until) {
        std::array<char, 256> some{};
        (void)::fcntl(keys_, F_SETFL, O_NONBLOCK);
        const ::ssize_t size = ::read(keys_, some.data(), some.size());
        if (size > 0)
          screen.append(some.data(), static_cast<std::size_t>(size));
        else
          std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
      seen_ = screen.find(shown, seen_) + shown.size();
    };
    for (std::string_view part : parts) {
      wait_for(": "); // which is said once the terminal hides
      // A '~' is a gap of 5 ms, as in a paste over a line that is not here.
      while (!part.empty()) {
        const std::string_view piece = part.substr(0, part.find('~'));
        if (::write(keys_, piece.data(), piece.size()) != static_cast<::ssize_t>(piece.size()))
          return -2;
        part.remove_prefix(std::min(part.size(), piece.size() + 1));
        if (!part.empty())
          std::this_thread::sleep_for(std::chrono::milliseconds(5));
      }
    }
    int how = 0;
    if (::waitpid(child, &how, 0) != child)
      return -1;
    std::array<char, 1024> rest{};
    const ::ssize_t size = ::read(keys_, rest.data(), rest.size());
    if (size > 0)
      screen.append(rest.data(), static_cast<std::size_t>(size));
    return WIFEXITED(how) ? WEXITSTATUS(how) : 256 + WTERMSIG(how);
  }
  std::string screen; // all that was shown

private:
  int keys_ = -1, screen_ = -1;
  std::size_t seen_ = 0;
};

int asks(std::string_view want) {
  try {
    return secrets::ask_passphrase("Words: ").text() == want ? 0 : 1;
  } catch (const failure&) {
    return 2;
  }
}

} // namespace

TEST_CASE("secrets linux: a passphrase is typed and not shown, and the terminal is as before") {
  terminal at;
  REQUIRE(at.good());
  const ::tcflag_t before = at.mode();
  REQUIRE((before & (ECHO | ISIG | ICANON)) == (ECHO | ISIG | ICANON));
  CHECK_EQ(at.run([] { return asks("gr\xc3\xbcn"); }, {"gr\xc3\xbcx\x7fn\r"}), 0);
  CHECK_EQ(at.screen, "Words: \r\n");
  CHECK_EQ(at.mode(), before);
}

TEST_CASE("secrets linux: Ctrl-C ends the program, and the terminal shows again") {
  terminal at;
  REQUIRE(at.good());
  const ::tcflag_t before = at.mode();
  CHECK_EQ(at.run([] { return asks("?"); }, {"hal\x03"}), 256 + SIGINT);
  CHECK_EQ(at.mode(), before);
  CHECK(at.screen.find("hal") == std::string::npos);
}

TEST_CASE("secrets linux: several lines pasted are no answer, nor the next one's") {
  for (const std::string paste : {"one\rtwo\rthree\r", "one\r~two\r~three\r"}) {
    terminal at;
    REQUIRE(at.good());
    CHECK_EQ(at.run(
                 [] {
                   if (asks("one") != 2)
                     return 1;
                   return asks("right");
                 },
                 {paste, "right\r"}),
             0);
    CHECK(at.screen.find("two") == std::string::npos);
  }
}

TEST_CASE("secrets linux: two threads ask one after the other, and nothing shows") {
  terminal at;
  REQUIRE(at.good());
  const ::tcflag_t before = at.mode();
  CHECK_EQ(at.run(
               [] {
                 std::atomic<int> right = 0;
                 {
                   const auto ask = [&] {
                     const auto words = secrets::ask_passphrase("Words: ");
                     right += words.text() == "first" || words.text() == "second";
                   };
                   const std::jthread one(ask), other(ask);
                 }
                 return right == 2 ? 0 : 1;
               },
               {"first\r", "second\r"}),
           0);
  CHECK_EQ(at.screen, "Words: \r\nWords: \r\n");
  CHECK_EQ(at.mode(), before);
}

TEST_CASE("secrets linux: Ctrl-C at the question of a first start leaves no file") {
  const directory folder;
  terminal at;
  REQUIRE(at.good());
  CHECK_EQ(at.run(
               [&] {
                 (void)secrets::read_or_make(folder / "a.token",
                                             [] { return secrets::ask_passphrase("Token: "); });
                 return 0;
               },
               {"\x03"}),
           256 + SIGINT);
  CHECK_EQ(folder.files(), 0u);
}

TEST_CASE("secrets linux: a new passphrase is typed twice") {
  terminal at;
  REQUIRE(at.good());
  CHECK_EQ(at.run([] { return secrets::ask_new_passphrase("New: ").text() == "words" ? 0 : 1; },
                  {"slip\r", "words\r", "words\r", "words\r"}),
           0);
  CHECK_EQ(at.screen, "New: \r\nThe same once more: \r\nThese two are not the same.\r\n"
                      "New: \r\nThe same once more: \r\n");
}

TEST_CASE("secrets linux: from a pipe it is one line, and the rest is the program's") {
  std::array<int, 2> pipe{};
  REQUIRE(::pipe(pipe.data()) == 0);
  const std::string_view all = "the words\nthe rest\n";
  REQUIRE(::write(pipe[1], all.data(), all.size()) == static_cast<::ssize_t>(all.size()));
  ::close(pipe[1]);
  CHECK_EQ(in_child([&] {
             if (::dup2(pipe[0], 0) != 0 || asks("the words") != 0)
               return 1;
             std::string rest(64, '\0');
             const ::ssize_t size = ::read(0, rest.data(), rest.size());
             rest.resize(size < 0 ? 0 : static_cast<std::size_t>(size));
             return rest == "the rest\n" && asks("") == 2 ? 0 : 2;
           }),
           0);
  ::close(pipe[0]);
}
