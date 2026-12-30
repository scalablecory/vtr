// A listener's number that UDP has free too (vtr/net/free_port.hpp), over numbers that this test
// makes up. On real sockets: net_linux_test.cpp and net_windows_test.cpp.
#include <cstdint>
#include <vector>
#include <vtr/io/error.hpp>
#include <vtr/net/free_port.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;

namespace {

const io::ipv6_endpoint any_port(io::ipv6_address::any(), 0);

struct ports {
  std::vector<std::uint16_t> udp;     // the numbers that UDP gives, one after another; then none
  std::vector<std::uint16_t> tcp_not; // that TCP refuses
  std::vector<std::uint16_t> asked{}; // of TCP
  int held = 0;
  int held_at_listen = 0; // when TCP was asked last

  struct holding {
    explicit holding(ports& of, std::uint16_t number) : of_(&of), number_(number) { ++of.held; }
    holding(const holding&) = delete;
    holding& operator=(const holding&) = delete;
    ~holding() { --of_->held; }
    [[nodiscard]] std::uint16_t port() const noexcept { return number_; }
    ports* of_;
    std::uint16_t number_;
  };
  std::uint16_t listen(const io::ipv6_endpoint& at) {
    std::size_t next = 0;
    return net::listen_at_free_port(
        at,
        [&](const io::ipv6_endpoint&) {
          return holding(*this, next < udp.size() ? udp[next++] : std::uint16_t{0});
        },
        [&](const io::ipv6_endpoint& there) {
          asked.push_back(there.port());
          held_at_listen = held;
          for (const std::uint16_t one : tcp_not)
            if (one == there.port())
              io::raise_failure(io::error::address_in_use);
          return there.port() != 0 ? there.port() : std::uint16_t{9};
        });
  }
};
using numbers = std::vector<std::uint16_t>;

} // namespace

TEST_CASE("free port: the first number of UDP that TCP has too, held until TCP has it") {
  ports it{.udp = {100, 200, 300}, .tcp_not = {100}};
  CHECK_EQ(it.listen(any_port), 200);
  CHECK(it.asked == numbers{100, 200});
  CHECK_EQ(it.held_at_listen, 1);
  CHECK_EQ(it.held, 0);
}

TEST_CASE("free port: a number that the program names is asked for alone") {
  ports it{.udp = {100}, .tcp_not = {}};
  CHECK_EQ(it.listen({io::ipv6_address::any(), 80}), 80);
  CHECK(it.asked == numbers{80});
}

TEST_CASE("free port: without a number of UDP, or of both, TCP gives one of its own") {
  ports no_udp{.udp = {}, .tcp_not = {}};
  CHECK_EQ(no_udp.listen(any_port), 9);
  CHECK(no_udp.asked == numbers{0});
  ports never{.udp = numbers(100, 7), .tcp_not = {7}};
  CHECK_EQ(never.listen(any_port), 9);
  CHECK_EQ(never.asked.size(), static_cast<std::size_t>(net::free_port_tries) + 1);
}

TEST_CASE("free port: another failure of TCP is the caller's") {
  bool thrown = false;
  try {
    (void)net::listen_at_free_port(
        any_port,
        [](const io::ipv6_endpoint&) {
          static ports of{};
          return ports::holding(of, 100);
        },
        [](const io::ipv6_endpoint&) -> int { raise<io_failure>(errc::io_failure); });
  } catch (const io_failure&) {
    thrown = true;
  }
  CHECK(thrown);
}
