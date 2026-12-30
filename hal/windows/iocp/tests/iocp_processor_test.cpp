// Several UDP sockets on one port (udp_options::processor): who gets in beside whom, that each
// sender stays with one of them, and that with one for each processor of the computer none has
// much more than its share. What Windows does here, a server with sockets for each core rests on.
#include "fixtures.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <vector>
#include <vtr/io/testing/thrown.hpp>
#include <vtr/testing/panics.hpp>

#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>

#include <Windows.h>

using namespace vtr;
using namespace vtr::iocp::testing;
using io::ipv4_endpoint;
using io::ipv6_endpoint;
using io::testing::caught;
using io::testing::caught_from;
using io::testing::thrown;
using iocp::port;

namespace {
constexpr caught taken{thrown::state_conflict, vtr::errc::address_in_use};

template <class E>
void all_name_a_processor() {
  using socket = iocp::basic_udp_socket<E>;
  using options = typename socket::options_type;
  port p;
  const auto bind = [&](const E& at, const options& with) {
    return caught_from([&] { (void)socket::bind(p, at, with); });
  };
  {
    const auto first = socket::bind(p, loopback<E>(), {.processor = std::uint16_t{0}});
    const E at = first.local_endpoint();
    CHECK(bind(at, {.processor = std::uint16_t{1}}) == caught{});
    CHECK(bind(at, {}) == taken); // how a server finds out that another one runs
  }
  const auto alone = socket::bind(p, loopback<E>());
  CHECK(bind(alone.local_endpoint(), {.processor = std::uint16_t{1}}) == taken);
}

// The next datagram there, a sender's number, or -1. It has no port to tell.
int next_at(iocp::native_socket socket) {
  std::uint16_t number = 0;
  const int got = ::recv(socket, reinterpret_cast<char*>(&number), sizeof number, 0);
  return got == sizeof number ? number : -1;
}
} // namespace

TEST_CASE("iocp processor: UDP sockets share a port only if each names a processor") {
  all_name_a_processor<ipv4_endpoint>();
}
TEST_CASE("iocp processor: dual-stack UDP sockets share a port only if each names a processor") {
  all_name_a_processor<ipv6_endpoint>();
}

TEST_CASE("iocp processor: with a socket for each one, senders stay and spread") {
  constexpr std::size_t senders = 512;
  constexpr int each = 3;
  port p;
  const std::size_t processors = ::GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
  std::vector<iocp::udp_socket> sockets;
  for (std::size_t i = 0; i < processors; ++i) {
    const auto at = i == 0 ? loopback<ipv4_endpoint>() : sockets[0].local_endpoint();
    sockets.push_back(iocp::udp_socket::bind(p, at, {.processor = static_cast<std::uint16_t>(i)}));
    u_long on = 1;
    REQUIRE(::ioctlsocket(sockets[i].socket(), FIONBIO, &on) == 0);
  }
  std::vector<iocp::udp_socket> clients;
  for (std::size_t i = 0; i < senders; ++i)
    clients.push_back(iocp::udp_socket::bind(p, loopback<ipv4_endpoint>()));
  ::sockaddr_in to{};
  to.sin_family = AF_INET;
  to.sin_port = ::htons(sockets[0].local_endpoint().port());
  to.sin_addr.s_addr = ::htonl(INADDR_LOOPBACK);
  for (int turn = 0; turn < each; ++turn)
    for (std::size_t i = 0; i < senders; ++i) {
      const auto number = static_cast<std::uint16_t>(i);
      REQUIRE(::sendto(clients[i].socket(), reinterpret_cast<const char*>(&number), sizeof number,
                       0, reinterpret_cast<const ::sockaddr*>(&to), sizeof to) == sizeof number);
    }

  std::vector<int> home(senders, -1);
  std::vector<int> count(senders);
  std::vector<std::size_t> here(processors);
  const auto end = iocp::monotonic_clock{}.now() + time::seconds(5);
  std::size_t got = 0;
  while (got < senders * each && iocp::monotonic_clock{}.now() < end) {
    for (std::size_t at = 0; at < processors; ++at)
      for (int number = next_at(sockets[at].socket()); number >= 0;
           number = next_at(sockets[at].socket())) {
        const auto who = static_cast<std::size_t>(number);
        REQUIRE(who < senders);
        if (home[who] < 0) {
          home[who] = static_cast<int>(at);
          ++here[at];
        }
        CHECK_EQ(home[who], static_cast<int>(at));
        ++count[who];
        ++got;
      }
  }
  CHECK_EQ(got, senders * each);
  CHECK(std::ranges::all_of(count, [](int n) { return n == each; }));
  // Without the others the first one would have them all; by chance four times the mean is out of
  // reach.
  if (processors > 4)
    CHECK(std::ranges::max(here) < 4 * senders / processors);
}

TEST_CASE("iocp processor: one that shares its address cannot name a processor") {
  const auto [panicked, text] = vtr::testing::panics_with([] {
    port p;
    (void)iocp::udp_socket::bind(p, loopback<ipv4_endpoint>(),
                                 {.reuse_address = true, .processor = std::uint16_t{0}});
  });
  CHECK(panicked);
  CHECK(text.contains("reuse_address"));
}
