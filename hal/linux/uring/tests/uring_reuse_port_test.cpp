// Several UDP sockets on one port (udp_options::reuse_port, udp6_options::reuse_port): who gets in
// beside whom, and that each sender stays with one of the sockets. What the kernel promises here,
// a server with a socket for each core rests on.
#include <array>
#include <cstddef>
#include <cstring>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#include <vtr/testing/testing.hpp>
#include <vtr/uring/net.hpp>
#include <vtr/uring/net6.hpp>
#include <vtr/uring/ring.hpp>

using namespace vtr;

namespace {

constexpr io::ipv4_address loopback = io::ipv4_address::from_octets(127, 0, 0, 1);

struct over_ipv4 {
  using socket_type = uring::udp_socket;
  using options_type = uring::udp_options;
  static io::ipv4_endpoint at(std::uint16_t port) { return {loopback, port}; }
};
struct over_ipv6 {
  using socket_type = uring::udp6_socket;
  using options_type = uring::udp6_options;
  // Any address, as a server's: IPv4 clients come here too.
  static io::ipv6_endpoint at(std::uint16_t port) { return {io::ipv6_address::any(), port}; }
};

// Whether the port could not be had, since another socket has it. Binds through a volatile
// pointer, or the compiler might leave the throw path out.
template <class Family>
bool refused(uring::ring& ring, std::uint16_t port, bool reuse_port) {
  using socket = typename Family::socket_type;
  auto (*volatile bind)(uring::ring&, decltype(Family::at(0)), bool) =
      +[](uring::ring& on, decltype(Family::at(0)) at, bool reuse) {
        return socket::bind(on, at, {.reuse_port = reuse});
      };
  try {
    (void)bind(ring, Family::at(port), reuse_port);
  } catch (const vtr::state_conflict& e) {
    return e.code() == io::error::address_in_use;
  }
  return false;
}

template <class Family>
void all_have_the_option() {
  uring::ring ring;
  REQUIRE(ring.init().has_value());
  using socket = typename Family::socket_type;
  {
    const auto first = socket::bind(ring, Family::at(0), {.reuse_port = true});
    const std::uint16_t port = first.local_endpoint().port();
    CHECK(!refused<Family>(ring, port, true));
    CHECK(refused<Family>(ring, port, false)); // how a server finds out that another one runs
  }
  const auto alone = socket::bind(ring, Family::at(0));
  CHECK(refused<Family>(ring, alone.local_endpoint().port(), true));
}

// What the sockets get of `senders` IPv4 clients, each of which sends three datagrams with its
// number in them.
template <class Family>
void each_sender_stays() {
  constexpr std::size_t senders = 64;
  constexpr int each = 3;
  uring::ring ring;
  REQUIRE(ring.init().has_value());
  using socket = typename Family::socket_type;
  std::array<socket, 2> sockets{};
  sockets[0] = socket::bind(ring, Family::at(0), {.reuse_port = true});
  const std::uint16_t port = sockets[0].local_endpoint().port();
  sockets[1] = socket::bind(ring, Family::at(port), {.reuse_port = true});

  ::sockaddr_in to{};
  to.sin_family = AF_INET;
  to.sin_port = htons(port);
  to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  std::array<int, senders> clients{};
  for (int& client : clients) {
    client = ::socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    REQUIRE(client >= 0);
    REQUIRE(::connect(client, reinterpret_cast<const ::sockaddr*>(&to), sizeof to) == 0);
  }
  for (int turn = 0; turn < each; ++turn)
    for (std::size_t i = 0; i < senders; ++i) {
      const auto number = static_cast<unsigned char>(i);
      REQUIRE(::send(clients[i], &number, 1, 0) == 1);
    }
  for (const int client : clients)
    ::close(client);

  // Over loopback a datagram is at its socket when send() returns.
  std::array<std::array<int, senders>, 2> came{};
  std::array<int, 2> sum{};
  for (std::size_t which = 0; which < 2; ++which) {
    unsigned char number = 0;
    while (::recv(sockets[which].fd(), &number, 1, MSG_DONTWAIT) == 1) {
      REQUIRE(number < senders);
      ++came[which][number];
      ++sum[which];
    }
  }
  for (std::size_t i = 0; i < senders; ++i) {
    CHECK_EQ(came[0][i] + came[1][i], each);
    CHECK(came[0][i] == 0 || came[1][i] == 0);
  }
  // All at one socket: once in 2^63 runs.
  CHECK(sum[0] != 0);
  CHECK(sum[1] != 0);
}

} // namespace

TEST_CASE("uring reuse_port: two UDP sockets share a port only if both have the option") {
  all_have_the_option<over_ipv4>();
}
TEST_CASE("uring reuse_port: two dual-stack UDP sockets share a port only if both have it") {
  all_have_the_option<over_ipv6>();
}
TEST_CASE("uring reuse_port: each sender's datagrams come to one of the sockets") {
  each_sender_stays<over_ipv4>();
}
TEST_CASE("uring reuse_port: each IPv4 sender's come to one of the dual-stack sockets") {
  each_sender_stays<over_ipv6>();
}
