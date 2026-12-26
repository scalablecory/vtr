// system_network's file for a secret: who can read it, that it is replaced whole, and what is
// said when it cannot be read or written.
#include <array>
#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <span>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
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

TEST_CASE("net linux secret file: a new one takes nobody's place") {
  const directory at;
  const std::string path = at / "house.key";
  CHECK(system_network::write_new_secret(path, bytes_of("first")));
  CHECK_EQ(read(path), "first");
  CHECK(!system_network::write_new_secret(path, bytes_of("second")));
  CHECK_EQ(read(path), "first");
  CHECK_EQ(at.files(), 1u); // and nothing beside it
  // A link that leads nowhere has the name too.
  REQUIRE(::symlink("not-there", (at / "link.key").c_str()) == 0);
  CHECK_EQ(read(at / "link.key"), "none");
  CHECK(!system_network::write_new_secret(at / "link.key", bytes_of("x")));
  CHECK_EQ(at.files(), 2u);
  CHECK_EQ(failure_of([&] {
             (void)system_network::write_new_secret(at / "nowhere/house.key", bytes_of("x"));
           }),
           "cannot write");
}

TEST_CASE("net linux secret file: of many programs that make it at once, one does") {
  const directory at;
  for (int round = 0; round < 20; ++round) {
    const std::string path = at / ("key" + std::to_string(round));
    std::array<::pid_t, 8> all{};
    for (::pid_t& one : all) {
      one = ::fork();
      if (one == 0)
        ::_exit(system_network::write_new_secret(path, bytes_of(std::to_string(::getpid()))) ? 1
                                                                                             : 0);
    }
    std::string winner;
    int winners = 0;
    for (const ::pid_t one : all) {
      int how = 0;
      REQUIRE(::waitpid(one, &how, 0) == one);
      REQUIRE(WIFEXITED(how));
      if (WEXITSTATUS(how) == 1) {
        ++winners;
        winner = std::to_string(one);
      }
    }
    CHECK_EQ(winners, 1);
    CHECK_EQ(read(path), winner);
  }
  CHECK_EQ(at.files(), 20u);
}

TEST_CASE("net linux secret file: what is left of a write that was broken off is in nobody's way") {
  const directory at;
  const std::string path = at / "house.key";
  std::ofstream(path + "." + std::to_string(::getpid()) + ".new") << "half";
  system_network::write_secret(path, bytes_of("whole"));
  CHECK_EQ(read(path), "whole");
  CHECK_EQ(at.files(), 1u);
}

TEST_CASE("net linux secret file: what cannot be read or written is said, and the old one stays") {
  const directory at;
  const std::string path = at / "house.key";
  CHECK_EQ(failure_of([&] { (void)read(at.path); }), "cannot read"); // a directory
  REQUIRE(::mkfifo((at / "pipe").c_str(), 0600) == 0);
  CHECK_EQ(failure_of([&] { (void)read(at / "pipe"); }), "cannot read"); // and it does not wait
  CHECK_EQ(
      failure_of([&] { system_network::write_secret(at / "nowhere/house.key", bytes_of("x")); }),
      "cannot write");
  // A name that is taken by a directory: the new file does not stay beside it.
  REQUIRE(::mkdir(path.c_str(), 0700) == 0);
  CHECK_EQ(failure_of([&] { system_network::write_secret(path, bytes_of("x")); }), "cannot write");
  CHECK_EQ(at.files(), 2u);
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
