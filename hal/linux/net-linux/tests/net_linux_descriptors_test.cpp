// How many connections a listener's process can have: its limit of descriptors, which the first
// listener raises, the queue of those that nobody has accepted, and what is said when there are no
// more. In a child process each, for a limit is the process's. And how many datagrams wait on a
// UDP socket.
#include "poor_system.hpp"

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <limits>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <string>
#include <string_view>
#include <sys/eventfd.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <vtr/net/system_network.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using net::system_network;
using net_linux_test::refuse;
using net_linux_test::said_in_child;

namespace {

constexpr io::ipv6_endpoint loopback(io::ipv6_address::mapped({0x7f000001}), 0);

bool limits(unsigned soft, unsigned hard) {
  const ::rlimit set{.rlim_cur = soft, .rlim_max = hard};
  return ::setrlimit(RLIMIT_NOFILE, &set) == 0;
}
void say_limits() {
  ::rlimit now{};
  ::getrlimit(RLIMIT_NOFILE, &now);
  std::fprintf(stderr, "%lu of %lu;", static_cast<unsigned long>(now.rlim_cur),
               static_cast<unsigned long>(now.rlim_max));
}
void say_why(io::error code) {
  char room[240];
  const std::string_view why = system_network::why_full(code, room);
  std::fprintf(stderr, "%.*s", static_cast<int>(why.size()), why.data());
}

} // namespace

TEST_CASE("net linux: the first listener raises the limit of descriptors, and no later one") {
  CHECK_EQ(said_in_child([] {
             limits(64, 200);
             system_network net;
             say_limits();
             {
               auto one = net.listen(loopback);
               say_limits();
             }
             limits(100, 200); // the program's own wish, for select() perhaps
             auto other = net.listen(loopback);
             say_limits();
           }),
           "64 of 200;200 of 200;100 of 200;");
}

TEST_CASE("net linux: a system that refuses to raise the limit has listeners all the same") {
  CHECK_EQ(said_in_child([] {
             limits(64, 200);
             system_network net;
             refuse(__NR_prlimit64, EPERM);
             auto one = net.listen(loopback);
             std::fputs(one.local_endpoint().port() != 0 ? "listens" : "no port", stderr);
           }),
           "listens");
}

TEST_CASE("net linux: a listener's queue is as long as the system allows") {
  unsigned most = 0;
  std::FILE* const setting = std::fopen("/proc/sys/net/core/somaxconn", "r");
  REQUIRE(setting != nullptr);
  CHECK_EQ(std::fscanf(setting, "%u", &most), 1);
  std::fclose(setting);
  system_network net;
  const auto door = net.listen(loopback);
  ::tcp_info info{};
  ::socklen_t size = sizeof info;
  REQUIRE(::getsockopt(door.fd(), IPPROTO_TCP, TCP_INFO, &info, &size) == 0);
  CHECK_EQ(info.tcpi_sacked, most); // of a listening socket: its longest queue
}

TEST_CASE("net linux: why there is no descriptor names the limit and what raises it") {
  CHECK_EQ(said_in_child([] {
             limits(64, 64);
             say_why(io::error::no_descriptors);
           }),
           "this program may have 64 files and connections open. LimitNOFILE= in systemd, --ulimit "
           "nofile= in Docker or /etc/security/limits.conf raise that");
  CHECK_EQ(
      said_in_child([] {
        limits(64, 200);
        say_why(io::error::no_descriptors);
      }),
      "this program may have 64 files and connections open, although the system allows it 200");
  CHECK_EQ(said_in_child([] {
             refuse(__NR_eventfd2, ENFILE);
             say_why(io::error::no_descriptors);
           }),
           "this system has as many files open as it may (sysctl fs.file-max)");
  // This process's own limit, though its eventfd fails too.
  CHECK_EQ(said_in_child([] {
             limits(64, 64);
             refuse(__NR_eventfd2, EMFILE);
             say_why(io::error::no_descriptors);
           }).substr(0, 24),
           "this program may have 64");
  CHECK_EQ(said_in_child([] { say_why(io::error::no_buffer_space); }),
           "the system has no memory for another one");
}

namespace {
// What the system lets a socket hold (net.core.rmem_max), which this test leaves as it is.
unsigned most_held() {
  unsigned most = 0;
  std::FILE* const setting = std::fopen("/proc/sys/net/core/rmem_max", "r");
  REQUIRE(setting != nullptr);
  CHECK_EQ(std::fscanf(setting, "%u", &most), 1);
  std::fclose(setting);
  return most;
}
// The buffer of `socket` in the kernel's count, which is the double of what was asked.
unsigned buffer_of(const system_network::socket_type& socket) {
  int held = 0;
  ::socklen_t size = sizeof held;
  REQUIRE(::getsockopt(socket.fd(), SOL_SOCKET, SO_RCVBUF, &held, &size) == 0);
  return static_cast<unsigned>(held);
}
// The stand-in's net.core.rmem_max, and how many requests for a buffer it has cut to that.
int allowed = std::numeric_limits<int>::max();
int cuts = 0;
} // namespace

// The C library's, for this whole program, with a limit of the test's own.
extern "C" int setsockopt(int fd, int level, int name, const void* value,
                          ::socklen_t size) noexcept {
  int asked = 0;
  if (level == SOL_SOCKET && name == SO_RCVBUF && size == sizeof asked) {
    std::memcpy(&asked, value, sizeof asked);
    if (asked > allowed) {
      asked = allowed;
      ++cuts;
      value = &asked;
    }
  }
  return static_cast<int>(::syscall(SYS_setsockopt, fd, level, name, value, size));
}

TEST_CASE("net linux: a server's socket holds as many datagrams as asked, and never fewer") {
  char room[240];
  system_network net;
  const auto socket = net.bind(loopback);
  const unsigned before = buffer_of(socket);
  const unsigned most = most_held();
  CHECK_EQ(system_network::hold_datagrams(socket, 1024, room), "");
  CHECK_EQ(buffer_of(socket), before);
  CHECK_EQ(system_network::hold_datagrams(socket, most, room), "");
  CHECK_EQ(buffer_of(socket), 2 * most);
}

TEST_CASE("net linux: a socket that holds more than the system allows to ask for keeps it") {
  // As where net.core.rmem_default is above rmem_max. Only the machine's root may set those, so
  // the stand-in for setsockopt below cuts a request where such a kernel would.
  char room[240];
  system_network net;
  const auto socket = net.bind(loopback);
  const unsigned before = buffer_of(socket);
  allowed = static_cast<int>(before / 4); // half of what it holds
  cuts = 0;
  const std::string told(system_network::hold_datagrams(socket, 2 * before, room));
  CHECK_EQ(cuts, 1); // it was tried, and the stand-in is what the library calls
  CHECK_EQ(buffer_of(socket), before);
  const std::string start = "while this program is busy, the system holds " +
                            std::to_string(before / 2 / 1024) + " KiB of";
  CHECK_EQ(told.substr(0, start.size()), start);
  // A limit above what it holds, and below what is asked: as much as there is.
  allowed = static_cast<int>(before);
  CHECK(!system_network::hold_datagrams(socket, 2 * before, room).empty());
  CHECK_EQ(buffer_of(socket), 2 * before);
  allowed = std::numeric_limits<int>::max();
}

TEST_CASE("net linux: a system that holds fewer datagrams says so, with the setting") {
  char room[240];
  system_network net;
  const auto socket = net.bind(loopback);
  const unsigned most = most_held();
  const unsigned wanted = most + 1024 * 1024;
  const std::string told =
      "while this program is busy, the system holds " + std::to_string(most / 1024) +
      " KiB of the UDP datagrams that come and loses the rest; the program asked for " +
      std::to_string(wanted / 1024) +
      " KiB, which sysctl net.core.rmem_max=" + std::to_string(wanted) + " allows";
  CHECK_EQ(system_network::hold_datagrams(socket, wanted, room), told);
  CHECK_EQ(buffer_of(socket), 2 * most); // as many as it may, all the same
  char little[10];
  CHECK_EQ(system_network::hold_datagrams(socket, wanted, little), "while thi");
  CHECK_EQ(system_network::hold_datagrams(socket, wanted, {}), "");
}

TEST_CASE("net linux: why there is no descriptor is cut where the room is short") {
  char room[10];
  CHECK_EQ(system_network::why_full(io::error::no_descriptors, room), "this prog");
  CHECK_EQ(system_network::why_full(io::error::no_descriptors, {}), "");
}
