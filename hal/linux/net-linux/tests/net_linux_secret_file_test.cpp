// system_network's file for a secret: who can read it, that it is replaced whole, and what is
// said when it cannot be read or written.
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <span>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <utility>
#include <vector>
#include <vtr/net/system_network.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using net::secret_file_error;
using net::system_network;

namespace {

// A directory of this test's own, which goes with it.
struct directory {
  std::string path;
  directory() {
    std::string name = (std::filesystem::temp_directory_path() / "vtr-secret-XXXXXX").string();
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

std::string read(const std::string& path, std::size_t room = 64) {
  std::string out(room, '\0');
  const auto found = system_network::read_secret(path, std::as_writable_bytes(std::span(out)));
  if (!found)
    return "none";
  out.resize(found->size);
  return out + (found->others_can_read ? " (others too)" : "") +
         (found->others_can_write ? " (others can write)" : "");
}
template <class Call>
std::string failure_of(Call call) {
  try {
    call();
  } catch (const vtr::io_failure& e) {
    return e.is(secret_file_error::cannot_read)    ? "cannot read"
           : e.is(secret_file_error::cannot_write) ? "cannot write"
           : e.is(secret_file_error::no_file)      ? "no file"
           : e.is(secret_file_error::folder_shut)  ? "folder shut"
                                                   : "?";
  }
  return "none";
}

} // namespace

TEST_CASE("net linux secret file: written, read and replaced, for its user alone") {
  const directory at;
  const std::string path = at / "house.key";
  CHECK_EQ(read(path), "none");
  const ::mode_t before = ::umask(0); // the most open one
  system_network::write_secret(path, bytes_of("first"));
  (void)::umask(before);
  CHECK_EQ(read(path), "first");
  struct ::stat about{};
  REQUIRE(::stat(path.c_str(), &about) == 0);
  CHECK_EQ(about.st_mode & 07777u, 0600u);
  // One that others could read is replaced by one that they cannot.
  REQUIRE(::chmod(path.c_str(), 0644) == 0);
  CHECK_EQ(read(path), "first (others too)");
  REQUIRE(::chmod(path.c_str(), 0640) == 0);
  CHECK_EQ(read(path), "first (others too)");
  for (const ::mode_t open_to_change : {0620u, 0602u}) {
    REQUIRE(::chmod(path.c_str(), open_to_change) == 0);
    CHECK_EQ(read(path), "first (others can write)");
  }
  system_network::write_secret(path, bytes_of("second"));
  CHECK_EQ(read(path), "second");
  CHECK_EQ(at.files(), 1u); // and nothing beside it
  CHECK_EQ(read(path, 3), "sec");
}

TEST_CASE("net linux secret file: a folder that others can write in is not said of the file") {
  const directory at;
  const std::string path = at / "house.key";
  system_network::write_secret(path, bytes_of("mine"));
  REQUIRE(::chmod(at.path.c_str(), 0777) == 0);
  CHECK_EQ(read(path), "mine"); // "chmod 600 house.key" would be no help there
  REQUIRE(::chmod(path.c_str(), 0666) == 0);
  CHECK_EQ(read(path), "mine (others too) (others can write)");
  system_network::write_secret(path, bytes_of("new"));
  CHECK_EQ(read(path), "new");
}

TEST_CASE("net linux secret file: a link leads to the file, for reading and for writing") {
  const directory at, disk;
  REQUIRE(::symlink((disk / "real.key").c_str(), (at / "house.key").c_str()) == 0);
  std::ofstream(disk / "real.key") << "old";
  system_network::write_secret(at / "house.key", bytes_of("new"));
  CHECK_EQ(read(at / "house.key"), "new");
  CHECK_EQ(read(disk / "real.key"), "new");
  CHECK(std::filesystem::is_symlink(at / "house.key"));
}

TEST_CASE("net linux secret file: threads that write it at once each write it whole") {
  const directory at;
  const std::string path = at / "house.key";
  std::atomic<int> failed = 0, torn = 0;
  {
    std::vector<std::jthread> writers;
    for (const char each : {'a', 'b', 'c', 'd'})
      writers.emplace_back([&, each] {
        const std::string text(20'000, each);
        for (int i = 0; i < 25; ++i) {
          failed +=
              failure_of([&] { system_network::write_secret(path, bytes_of(text)); }) != "none";
          const std::string found = read(path, 30'000);
          torn += found.size() != text.size() || found.find_first_not_of(found[0]) != found.npos;
        }
      });
  }
  CHECK_EQ(failed.load(), 0);
  CHECK_EQ(torn.load(), 0);
  CHECK_EQ(at.files(), 1u); // and nothing beside it
}

TEST_CASE("net linux secret file: one at a time has the lock, of all threads and programs") {
  const directory at, elsewhere;
  const std::string path = at / "house.key";
  {
    const auto first = system_network::lock_secret(path);
    CHECK(first.has_value());
    CHECK(!system_network::lock_secret(path).has_value());
    CHECK(system_network::lock_secret(elsewhere / "house.key").has_value());
    const ::pid_t other = ::fork();
    if (other == 0)
      ::_exit(system_network::lock_secret(path).has_value() ? 1 : 0);
    int how = 0;
    REQUIRE(::waitpid(other, &how, 0) == other);
    CHECK(WIFEXITED(how) && WEXITSTATUS(how) == 0);
    system_network::write_secret(path, bytes_of("x")); // which asks for none
  }
  {
    auto again = system_network::lock_secret(path);
    REQUIRE(again.has_value());
    const auto moved = std::move(*again);
    again.reset();
    CHECK(!system_network::lock_secret(path).has_value());
  }
  CHECK(system_network::lock_secret(path).has_value());
  // It leaves no file, and is no hindrance where there is no such directory.
  CHECK_EQ(at.files(), 1u);
  CHECK(system_network::lock_secret(at / "nowhere/house.key").has_value());
}

TEST_CASE("net linux secret file: it takes away nothing that it did not make") {
  const directory at;
  const std::string path = at / "house.key";
  const std::string half = path + "." + std::to_string(::getpid()) + ".new";
  std::ofstream(half) << "half";
  system_network::write_secret(path, bytes_of("whole"));
  CHECK_EQ(read(path), "whole");
  CHECK(std::filesystem::exists(half));
  CHECK_EQ(at.files(), 2u);
}

TEST_CASE("net linux secret file: what cannot be read or written is said, and the old one stays") {
  const directory at;
  const std::string path = at / "house.key";
  CHECK_EQ(

      failure_of([&] { system_network::write_secret(at / "nowhere/house.key", bytes_of("x")); }),
      "cannot write");
  // A name that is taken by a directory: the new file does not stay beside it.
  REQUIRE(::mkdir(path.c_str(), 0700) == 0);
  CHECK_EQ(failure_of([&] { system_network::write_secret(path, bytes_of("x")); }), "cannot write");
  CHECK_EQ(at.files(), 1u);
}

TEST_CASE("net linux secret file: what is no file is told from one that is shut") {
  const directory at;
  CHECK_EQ(failure_of([&] { (void)read(at.path); }), "no file"); // a directory
  REQUIRE(::mkfifo((at / "pipe").c_str(), 0600) == 0);
  CHECK_EQ(failure_of([&] { (void)read(at / "pipe"); }), "no file"); // and it does not wait
  CHECK_EQ(failure_of([&] { (void)read("/dev/null"); }), "no file");
  REQUIRE(::symlink("circle", (at / "circle").c_str()) == 0);
  CHECK_EQ(failure_of([&] { (void)read(at / "circle"); }), "no file");
  CHECK_EQ(failure_of([&] { (void)read(at / std::string(300, 'x')); }), "no file");
  REQUIRE(::symlink("nowhere", (at / "dangling").c_str()) == 0);
  CHECK_EQ(read(at / "dangling"), "none");
}

// The administrator may open everything.
TEST_CASE("net linux secret file: of a folder that is shut, nobody says that the file is there") {
  if (::geteuid() == 0)
    SKIP("the administrator can look into every folder");
  const directory at;
  const std::string folder = at / "live", path = folder + "/house.key";
  REQUIRE(::mkdir(folder.c_str(), 0700) == 0);
  system_network::write_secret(path, bytes_of("x"));
  REQUIRE(::chmod(path.c_str(), 0) == 0);
  CHECK_EQ(failure_of([&] { (void)read(path); }), "cannot read");
  REQUIRE(::chmod(folder.c_str(), 0) == 0);
  CHECK_EQ(failure_of([&] { (void)read(path); }), "folder shut");
  CHECK_EQ(failure_of([&] { (void)read(folder + "/other.key"); }), "folder shut");
  // As certbot's: the link is in a folder that is open, and leads into one that is not.
  REQUIRE(::symlink(path.c_str(), (at / "link").c_str()) == 0);
  CHECK_EQ(failure_of([&] { (void)read(at / "link"); }), "folder shut");
  REQUIRE(::chmod(folder.c_str(), 0700) == 0);
}

TEST_CASE("net linux secret file: what helps depends on whose the file is") {
  std::array<std::byte, 64> room;
  const auto mend_of = [&](const std::string& path) {
    const auto found = system_network::read_secret(path, room);
    REQUIRE(found.has_value());
    CHECK(found->others_can_read);
    return found->mend;
  };
  const directory at;
  const std::string path = at / "house.key";
  system_network::write_secret(path, bytes_of("x"));
  CHECK_EQ(system_network::read_secret(path, room)->mend, "");
  REQUIRE(::chmod(path.c_str(), 0644) == 0);
  CHECK_EQ(mend_of(path), ""); // chmod 600 does
  // The administrator's, for everybody to read: closing it would stop other programs.
  CHECK(mend_of("/etc/passwd").starts_with("That right looks meant"));
}

TEST_CASE("net linux secret file: a name without a directory is in the current one") {
  const directory at;
  const std::string before = std::filesystem::current_path().string();
  REQUIRE(::chdir(at.path.c_str()) == 0);
  system_network::write_secret("house.key", bytes_of("here"));
  const std::string found = read("house.key");
  REQUIRE(::chdir(before.c_str()) == 0);
  CHECK_EQ(found, "here");
  CHECK_EQ(read(at / "house.key"), "here");
}
