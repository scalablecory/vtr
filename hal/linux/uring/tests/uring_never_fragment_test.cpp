// never_fragment() against the kernel, over a loopback interface of a small size in a network of
// this test's own (unshare(2)).
#include <vtr/testing/testing.hpp>
#include <vtr/uring/never_fragment.hpp>

#include <array>
#include <cerrno>
#include <cstdint>
#include <cstring>
#include <net/if.h>
#include <netinet/in.h>
#include <sched.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

using namespace vtr;

namespace {

constexpr int link_size = 1400;

// What a send came to: 0, or its errno. Each is asked in this order.
struct answers {
  bool ready = false; // false: no network of our own here
  std::array<int, 2> large_before{}, fits{}, large_after{}, over_four{}; // IPv4, both families
  std::array<bool, 2> said{};
  std::array<int, 2> mode_four{}, mode_six{};
  bool of_no_socket = true;
};

bool small_loopback() {
  if (::unshare(CLONE_NEWUSER | CLONE_NEWNET) != 0)
    return false;
  const int fd = ::socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
  ::ifreq wanted{};
  std::memcpy(wanted.ifr_name, "lo", 3);
  wanted.ifr_mtu = link_size;
  bool ok = ::ioctl(fd, SIOCSIFMTU, &wanted) == 0;
  wanted.ifr_flags = IFF_UP | IFF_RUNNING;
  ok = ok && ::ioctl(fd, SIOCSIFFLAGS, &wanted) == 0;
  ::close(fd);
  return ok;
}

int send(int fd, bool six, bool mapped, std::size_t octets) {
  static const std::array<char, 4000> data{};
  ::sockaddr_in four{};
  four.sin_family = AF_INET;
  four.sin_port = htons(9);
  four.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  ::sockaddr_in6 to{};
  to.sin6_family = AF_INET6;
  to.sin6_port = htons(9);
  to.sin6_addr = in6addr_loopback;
  if (mapped) {
    to.sin6_addr = {};
    to.sin6_addr.s6_addr[10] = to.sin6_addr.s6_addr[11] = 0xff;
    std::memcpy(&to.sin6_addr.s6_addr[12], &four.sin_addr, 4);
  }
  const auto sent = six ? ::sendto(fd, data.data(), octets, 0,
                                   reinterpret_cast<const ::sockaddr*>(&to), sizeof to)
                        : ::sendto(fd, data.data(), octets, 0,
                                   reinterpret_cast<const ::sockaddr*>(&four), sizeof four);
  return sent == static_cast<::ssize_t>(octets) ? 0 : errno;
}

answers ask() {
  answers all;
  all.ready = small_loopback();
  if (!all.ready)
    return all;
  all.of_no_socket = uring::never_fragment(-1);
  for (const std::size_t six : {std::size_t{0}, std::size_t{1}}) {
    const int fd = ::socket(six == 1 ? AF_INET6 : AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    const int off = 0;
    if (six == 1)
      (void)::setsockopt(fd, IPPROTO_IPV6, IPV6_V6ONLY, &off, sizeof off);
    all.large_before[six] = send(fd, six == 1, false, 3000);
    all.said[six] = uring::never_fragment(fd);
    ::socklen_t size = sizeof(int);
    (void)::getsockopt(fd, IPPROTO_IP, IP_MTU_DISCOVER, &all.mode_four[six], &size);
    (void)::getsockopt(fd, IPPROTO_IPV6, IPV6_MTU_DISCOVER, &all.mode_six[six], &size);
    all.fits[six] = send(fd, six == 1, false, link_size - 48); // an IPv6 and a UDP header
    all.large_after[six] = send(fd, six == 1, false, link_size - 27);
    all.over_four[six] = send(fd, six == 1, six == 1, link_size - 27); // its IPv4 half
    ::close(fd);
  }
  return all;
}

// ask() in a process of its own, which leaves this one in its network.
answers asked() {
  std::array<int, 2> ends{};
  REQUIRE(::pipe(ends.data()) == 0);
  const ::pid_t child = ::fork();
  if (child == 0) {
    const answers all = ask();
    ::_exit(::write(ends[1], &all, sizeof all) == sizeof all ? 0 : 1);
  }
  answers all;
  ::close(ends[1]);
  const auto got = ::read(ends[0], &all, sizeof all);
  ::close(ends[0]);
  int status = 0;
  REQUIRE(::waitpid(child, &status, 0) == child);
  REQUIRE(status == 0);
  REQUIRE(got == sizeof all);
  return all;
}

} // namespace

TEST_CASE("uring never_fragment: a datagram that the link doesn't take is refused, and not cut, in "
          "both families of a dual-stack socket") {
  const answers all = asked();
  if (!all.ready)
    SKIP("no network namespace of our own here");
  for (const std::size_t six : {std::size_t{0}, std::size_t{1}}) {
    CHECK_EQ(all.large_before[six], 0); // in fragments
    CHECK(all.said[six]);
    CHECK_EQ(all.fits[six], 0);
    CHECK_EQ(all.large_after[six], EMSGSIZE);
    CHECK_EQ(all.over_four[six], EMSGSIZE);
  }
  // Not 2 (IP_PMTUDISC_DO), which refuses by what ICMP said too. Here nobody says anything.
  CHECK_EQ(all.mode_four[0], 3);
  CHECK_EQ(all.mode_four[1], 3);
  CHECK_EQ(all.mode_six[1], 3);
  CHECK(!all.of_no_socket);
}
