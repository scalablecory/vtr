// How many connections a listener's process can have: its limit of descriptors, which the first
// listener raises, the queue of those that nobody has accepted, and what is said when there are no
// more. In a child process each, for a limit is the process's.
#include "poor_system.hpp"

#include <cerrno>
#include <cstdio>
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

TEST_CASE("net linux: why there is no descriptor is cut where the room is short") {
  char room[10];
  CHECK_EQ(system_network::why_full(io::error::no_descriptors, room), "this prog");
  CHECK_EQ(system_network::why_full(io::error::no_descriptors, {}), "");
}
