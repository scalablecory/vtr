// io_uring's IPv6 sockets (net6.hpp) against the async-io stream and datagram contract
// suites over ::1, and over IPv4 through the dual-stack sockets (mapped addresses), as the
// native stack's tcp6 and udp6 sockets pass them; then the dual-stack behaviour the native
// stack's listener has: IPv4 peers seen mapped, the port taken in both families. Driven by a
// plain loop on the ring, as uring_test.
#include <vtr/coro/detached.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/io/testing/datagram_contract.hpp>
#include <vtr/io/testing/socket_source_contract.hpp>
#include <vtr/io/testing/stream_contract.hpp>
#include <vtr/io/testing/stream_source_contract.hpp>
#include <vtr/io/testing/thrown.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/uring/legacy.hpp>
#include <vtr/uring/net6.hpp>

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <net/if.h>
#include <sched.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <unistd.h>
#include <utility>

using namespace vtr;

namespace {

void print(const io::testing::report& r) {
  if (!r.ok())
    std::fprintf(stderr, "  contract case '%s' failed: %s (line %d)\n", r.suite_case, r.expr,
                 r.line);
}

// Runs `t` to completion with nothing but the ring (mirrored in uring_test.cpp's drive:
// change both).
bool drive(uring::ring& r, task<void> t, time::duration limit = time::seconds(20)) {
  struct hook_t : detached_hook {
    bool done = false;
  } hook;
  hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
  start_detached(std::move(t), &hook);
  const auto end = uring::monotonic_clock{}.now() + limit;
  while (!hook.done) {
    if (uring::monotonic_clock{}.now() > end)
      return false;
    r.wait(uring::monotonic_clock{}.now() + time::milliseconds(100));
  }
  return true;
}

const io::ipv4_address loopback4 = io::ipv4_address::from_octets(127, 0, 0, 1);
const io::ipv6_address loopback6 = io::ipv6_address::loopback();
const io::ipv6_address mapped_loopback = io::ipv6_address::mapped(loopback4);

// Which way the contract's sockets talk: IPv6 over ::1, or IPv4 through the dual-stack
// sockets (a listener on the unspecified address reached at ::ffff:127.0.0.1; UDP sockets
// bound to the mapped loopback).
enum class family : std::uint8_t { v6, mapped };

struct stream6_fixture {
  using stream_type = uring::tcp6_stream;
  uring::ring owner;
  fixed_buffer_pool<2048, 512> pool;
  family fam;
  explicit stream6_fixture(family f) : fam(f) { VTR_ASSERT(owner.init().has_value()); }

  static task<void> do_accept(uring::tcp6_listener& listener, uring::tcp6_stream* out) {
    auto s = co_await listener.accept();
    VTR_ASSERT(s.has_value());
    *out = std::move(*s);
  }
  static task<void> do_connect(uring::ring& r, io::ipv6_endpoint ep, uring::tcp6_stream* out) {
    auto s = co_await uring::connect(r, ep);
    VTR_ASSERT(s.has_value());
    *out = std::move(*s);
  }
  task<std::pair<uring::tcp6_stream, uring::tcp6_stream>> connect() {
    const bool v6 = fam == family::v6;
    auto listener =
        uring::tcp6_listener::listen(owner, {v6 ? loopback6 : io::ipv6_address::any(), 0});
    const io::ipv6_endpoint to{v6 ? loopback6 : mapped_loopback, listener.local_endpoint().port()};
    uring::tcp6_stream a, b;
    co_await when_all(do_accept(listener, &b), do_connect(owner, to, &a));
    co_return std::pair{std::move(a), std::move(b)};
  }
  lease buffer() {
    auto fresh = pool.try_acquire();
    VTR_ASSERT(!fresh.empty());
    return fresh;
  }
  bool run(task<void> t) { return drive(owner, std::move(t)); }
  std::size_t buffers_free() const noexcept { return pool.available(); }
};

struct datagram6_fixture {
  using socket_type = uring::udp6_socket;
  uring::ring owner;
  fixed_buffer_pool<2048, 64> pool;
  family fam;
  explicit datagram6_fixture(family f) : fam(f) { VTR_ASSERT(owner.init().has_value()); }
  io::ipv6_address address() const noexcept {
    return fam == family::v6 ? loopback6 : mapped_loopback;
  }
  task<std::pair<uring::udp6_socket, uring::udp6_socket>> open_pair() {
    auto a = uring::udp6_socket::bind(owner, {address(), 0});
    auto b = uring::udp6_socket::bind(owner, {address(), 0});
    co_return std::pair{std::move(a), std::move(b)};
  }
  // The pair, the first having sent to a port nobody is bound to: with IPV6_RECVERR (and
  // IP_RECVERR, for the IPv4 path of a mapped destination) the kernel reports the port
  // unreachable on an unconnected socket, as its next receive's ECONNREFUSED.
  task<std::pair<uring::udp6_socket, uring::udp6_socket>> refused_pair() {
    auto [a, b] = co_await open_pair();
    const int on = 1;
    VTR_ASSERT(::setsockopt(a.fd(), IPPROTO_IPV6, IPV6_RECVERR, &on, sizeof on) == 0);
    if (fam == family::mapped)
      VTR_ASSERT(::setsockopt(a.fd(), IPPROTO_IP, IP_RECVERR, &on, sizeof on) == 0);
    io::ipv6_endpoint nobody{};
    {
      auto gone = uring::udp6_socket::bind(owner, {address(), 0});
      nobody = gone.local_endpoint();
    }
    auto out = buffer();
    out.append(1);
    auto sent = co_await a.send_to(std::move(out), nobody);
    VTR_ASSERT(sent.status.has_value());
    co_return std::pair{std::move(a), std::move(b)};
  }
  uring::udp6_socket bind_same(const uring::udp6_socket& s) {
    return uring::udp6_socket::bind(owner, s.local_endpoint());
  }
  lease buffer() { return pool.try_acquire(); }
  bool run(task<void> t) { return drive(owner, std::move(t)); }
  std::size_t buffers_free() const noexcept { return pool.available(); }
};

// The source of fresh dual-stack sockets a DNS resolver takes (`uring::udp6_socket_source`),
// answered by a peer on ::1 or, for `mapped`, on 127.0.0.1 named by its mapped address.
struct socket_source6_fixture {
  using source_type = uring::udp6_socket_source;
  uring::ring owner;
  fixed_buffer_pool<2048, 64> pool;
  source_type src{&owner};
  uring::udp6_socket peer_sock;
  explicit socket_source6_fixture(family f) {
    VTR_ASSERT(owner.init().has_value());
    peer_sock = uring::udp6_socket::bind(owner, {f == family::v6 ? loopback6 : mapped_loopback, 0});
  }
  source_type& source() { return src; }
  uring::udp6_socket& peer() { return peer_sock; }
  io::ipv6_endpoint peer_endpoint() const { return peer_sock.local_endpoint(); }
  lease buffer() { return pool.try_acquire(); }
  bool run(task<void> t) { return drive(owner, std::move(t)); }
};

// The dual-stack TCP connections a DNS connector takes (`uring::tcp6_stream_source`): a
// listener on the unspecified address, reached at ::1 or at ::ffff:127.0.0.1, and a port
// whose listener was closed.
struct stream_source6_fixture {
  using source_type = uring::tcp6_stream_source;
  uring::ring owner;
  fixed_buffer_pool<2048, 64> pool;
  source_type src{&owner};
  uring::tcp6_listener listening;
  io::ipv6_address to;
  std::uint16_t closed = 0;
  explicit stream_source6_fixture(family f) : to(f == family::v6 ? loopback6 : mapped_loopback) {
    VTR_ASSERT(owner.init().has_value());
    listening = uring::tcp6_listener::listen(owner, {io::ipv6_address::any(), 0});
    closed =
        uring::tcp6_listener::listen(owner, {io::ipv6_address::any(), 0}).local_endpoint().port();
  }
  source_type& source() { return src; }
  uring::tcp6_listener& listener() { return listening; }
  io::ipv6_endpoint listener_endpoint() const { return {to, listening.local_endpoint().port()}; }
  io::ipv6_endpoint closed_endpoint() const { return {to, closed}; }
  lease buffer() { return pool.try_acquire(); }
  bool run(task<void> t) { return drive(owner, std::move(t)); }
};

bool socket_source6_case(family f, const char* name) {
  socket_source6_fixture fixture(f);
  auto r = io::testing::run_socket_source_case(fixture, name);
  print(r);
  return r.ok();
}
bool stream_source6_case(family f, const char* name) {
  stream_source6_fixture fixture(f);
  auto r = io::testing::run_stream_source_case(fixture, name);
  print(r);
  return r.ok() && fixture.owner.table().in_use() == 0;
}

// The whole stream contract over `f`; it must leave no operation in flight.
bool stream_contract(family f) {
  stream6_fixture fixture(f);
  auto r = io::testing::run_stream_contract(fixture);
  print(r);
  return r.ok() && fixture.owner.table().in_use() == 0;
}
bool udp6_case(family f, const char* name) {
  datagram6_fixture fixture(f);
  auto r = io::testing::run_datagram_case(fixture, name);
  print(r);
  return r.ok();
}
} // namespace

// The socket and stream source contracts (`uring::udp6_socket_source` and
// `tcp6_stream_source`, a dual-stack resolver's sockets and a dual-stack connector's
// connections), over ::1 and over IPv4 at mapped addresses.
TEST_CASE("uring-ipv6: socket source contract: two sockets at once, each on its own port") {
  CHECK(socket_source6_case(family::v6, "fresh"));
  CHECK(socket_source6_case(family::mapped, "fresh"));
}
TEST_CASE("uring-ipv6: socket source contract: successive ports follow no stride") {
  CHECK(socket_source6_case(family::v6, "unpredictable"));
}
TEST_CASE("uring-ipv6: stream source contract: a connection carries bytes both ways") {
  CHECK(stream_source6_case(family::v6, "connects"));
  CHECK(stream_source6_case(family::mapped, "connects"));
}
TEST_CASE("uring-ipv6: stream source contract: a port nobody listens on refuses") {
  CHECK(stream_source6_case(family::v6, "refused"));
  CHECK(stream_source6_case(family::mapped, "refused"));
}
TEST_CASE("uring-ipv6: stream source contract: a canceled token gives no stream") {
  CHECK(stream_source6_case(family::v6, "cancels"));
}

TEST_CASE("uring-ipv6: TCP over ::1 passes the stream contract") {
  CHECK(stream_contract(family::v6));
}
TEST_CASE("uring-ipv6: TCP from IPv4 to a dual-stack listener passes the stream contract") {
  CHECK(stream_contract(family::mapped));
}

// The datagram contract over ::1, one test case per contract case.
TEST_CASE("uring-ipv6: UDP datagram contract: a datagram and its reply to the reported source") {
  CHECK(udp6_case(family::v6, "roundtrip"));
}
TEST_CASE("uring-ipv6: UDP datagram contract: message boundaries are kept") {
  CHECK(udp6_case(family::v6, "boundaries"));
}
TEST_CASE("uring-ipv6: UDP datagram contract: a datagram larger than the buffer is truncated") {
  CHECK(udp6_case(family::v6, "truncation"));
}
TEST_CASE("uring-ipv6: UDP datagram contract: a canceled receive returns its buffer") {
  CHECK(udp6_case(family::v6, "cancel_receive"));
}
TEST_CASE("uring-ipv6: UDP datagram contract: binding a bound endpoint throws state_conflict") {
  CHECK(udp6_case(family::v6, "bind_in_use"));
}
TEST_CASE("uring-ipv6: UDP datagram contract: a closed socket's receives and sends throw "
          "state_conflict") {
  CHECK(udp6_case(family::v6, "closed_socket_throws"));
}
TEST_CASE("uring-ipv6: UDP datagram contract: a port unreachable is a value on the next "
          "receive, once") {
  CHECK(udp6_case(family::v6, "icmp_error_is_value"));
}
TEST_CASE("uring-ipv6: UDP datagram contract: what waits is handed out at once, in its order") {
  CHECK(udp6_case(family::v6, "waiting_at_once"));
}
TEST_CASE("uring-ipv6: UDP datagram contract: several sends at once each answer for themselves") {
  CHECK(udp6_case(family::v6, "sends_together"));
}
TEST_CASE("uring-ipv6: UDP datagram contract: a socket that never fragments goes on as before") {
  CHECK(udp6_case(family::v6, "never_fragment"));
}
TEST_CASE("uring-ipv6: UDP over IPv4 through dual-stack sockets passes the datagram contract") {
  datagram6_fixture fixture(family::mapped);
  auto r = io::testing::run_datagram_contract(fixture);
  print(r);
  CHECK(r.ok());
}

namespace {
// What a dual-stack exchange saw.
struct seen6 {
  bool done = false;
  io::ipv6_endpoint accepted_peer;  // the listener's stream's peer
  io::ipv6_endpoint accepted_local; // and its local end
  io::ipv4_endpoint client_local;   // the IPv4 client's own end
};
task<void> accept6(uring::tcp6_listener& listener, seen6* out) {
  auto s = co_await listener.accept();
  VTR_ASSERT(s.has_value());
  out->accepted_peer = s->peer_endpoint();
  out->accepted_local = s->local_endpoint();
}
task<void> connect4(uring::ring& r, io::ipv4_endpoint to, seen6* out) {
  auto s = co_await uring::connect(r, to);
  VTR_ASSERT(s.has_value());
  ::sockaddr_in a{};
  ::socklen_t n = sizeof a;
  ::getsockname(s->fd(), reinterpret_cast<::sockaddr*>(&a), &n);
  out->client_local = uring::from_sockaddr(a);
}
task<void> dual_stack_accept(uring::ring& r, seen6* out) {
  auto listener = uring::tcp6_listener::listen(r, {io::ipv6_address::any(), 0});
  co_await when_all(accept6(listener, out),
                    connect4(r, {loopback4, listener.local_endpoint().port()}, out));
  out->done = true;
}
} // namespace

TEST_CASE("uring-ipv6: an IPv4 client reaches a tcp6 listener and is seen mapped") {
  uring::ring r;
  REQUIRE(r.init().has_value());
  seen6 seen;
  REQUIRE(drive(r, dual_stack_accept(r, &seen)));
  REQUIRE(seen.done);
  CHECK(seen.accepted_peer.is_v4());
  CHECK(seen.accepted_peer.v4() == seen.client_local);
  CHECK(seen.accepted_local.address() == mapped_loopback);
}

TEST_CASE("uring-ipv6: a tcp6 listener on the unspecified address takes the port from IPv4 "
          "too") {
  uring::ring r;
  REQUIRE(r.init().has_value());
  auto listener = uring::tcp6_listener::listen(r, {io::ipv6_address::any(), 0});
  const auto port = listener.local_endpoint().port();
  CHECK(listener.local_endpoint().address().is_any());
  CHECK(port != 0u);
  bool refused = false;
  try {
    (void)uring::tcp_listener::listen(r, {io::ipv4_address::any(), port});
  } catch (const vtr::state_conflict& e) {
    refused = e.code() == io::error::address_in_use;
  }
  CHECK(refused);
  // Bound to ::1 it serves that address alone: the IPv4 port stays free.
  auto only6 = uring::tcp6_listener::listen(r, {loopback6, 0});
  auto v4 =
      uring::tcp_listener::listen(r, {io::ipv4_address::any(), only6.local_endpoint().port()});
  CHECK(v4.local_endpoint().port() == only6.local_endpoint().port());
}

namespace {
struct datagram_seen {
  bool done = false;
  io::datagram_info<io::ipv6_endpoint> info;
};
task<void> receive6(uring::udp6_socket& s, buffer_pool& pool, datagram_seen* out) {
  auto c = co_await s.receive_from(pool.try_acquire());
  VTR_ASSERT(c.status.has_value());
  out->info = *c.status;
  out->done = true;
}
task<void> send4(uring::udp_socket& s, buffer_pool& pool, io::ipv4_endpoint to) {
  auto b = pool.try_acquire();
  b.append(3);
  auto sent = co_await s.send_to(std::move(b), to);
  VTR_ASSERT(sent.status.has_value());
}
task<void> send6(uring::udp6_socket& s, buffer_pool& pool, io::ipv6_endpoint to) {
  auto b = pool.try_acquire();
  b.append(3);
  auto sent = co_await s.send_to(std::move(b), to);
  VTR_ASSERT(sent.status.has_value());
}
// Both tasks, the receive first.
task<void> exchange(task<void> receive, task<void> send) {
  co_await when_all(std::move(receive), std::move(send));
}
} // namespace

TEST_CASE("uring-ipv6: IPv4 datagrams reach a udp6 socket with mapped source and "
          "destination") {
  uring::ring r;
  REQUIRE(r.init().has_value());
  fixed_buffer_pool<2048, 4> pool;
  auto rx = uring::udp6_socket::bind(r, {io::ipv6_address::any(), 0});
  auto tx = uring::udp_socket::bind(r, {loopback4, 0});
  datagram_seen seen;
  REQUIRE(drive(r, exchange(receive6(rx, pool, &seen),
                            send4(tx, pool, {loopback4, rx.local_endpoint().port()}))));
  REQUIRE(seen.done);
  CHECK_EQ(seen.info.size, 3u);
  CHECK(seen.info.source == io::ipv6_endpoint(tx.local_endpoint()));
  CHECK(seen.info.destination == mapped_loopback);
}

TEST_CASE("uring-ipv6: a udp6 socket reports an IPv6 datagram's destination") {
  uring::ring r;
  REQUIRE(r.init().has_value());
  fixed_buffer_pool<2048, 4> pool;
  auto rx = uring::udp6_socket::bind(r, {io::ipv6_address::any(), 0});
  auto tx = uring::udp6_socket::bind(r, {loopback6, 0});
  datagram_seen seen;
  REQUIRE(drive(r, exchange(receive6(rx, pool, &seen),
                            send6(tx, pool, {loopback6, rx.local_endpoint().port()}))));
  REQUIRE(seen.done);
  CHECK(seen.info.source == tx.local_endpoint());
  CHECK(seen.info.destination == loopback6);
}

namespace {
task<void> refused6(uring::ring& r, io::ipv6_endpoint to, io::testing::thrown* out) {
  try {
    (void)co_await uring::connect(r, to);
  } catch (const vtr::failure& f) {
    *out = io::testing::kind_of(f);
  }
}
} // namespace

TEST_CASE("uring-ipv6: a connect to a port nobody listens on throws connection_failure") {
  uring::ring r;
  REQUIRE(r.init().has_value());
  std::uint16_t port = 0;
  {
    auto gone = uring::tcp6_listener::listen(r, {loopback6, 0});
    port = gone.local_endpoint().port();
  }
  auto got = io::testing::thrown::io_failure;
  REQUIRE(drive(r, refused6(r, {loopback6, port}, &got)));
  CHECK(got == io::testing::thrown::connection_failure);
}

TEST_CASE("uring-ipv6: the legacy forms listen and bind over IPv6") {
  uring::ring r;
  REQUIRE(r.init().has_value());
  auto listener = uring::legacy::listen(r, io::ipv6_endpoint{loopback6, 0});
  REQUIRE(listener.has_value());
  auto again = uring::legacy::listen(r, listener->local_endpoint());
  REQUIRE(!again.has_value());
  CHECK(again.error() == io::error::address_in_use);
  auto s = uring::legacy::bind(r, io::ipv6_endpoint{loopback6, 0});
  REQUIRE(s.has_value());
  CHECK(s->local_endpoint().address() == loopback6);
}

namespace {
task<void> mapped_pair(stream6_fixture& f, bool* out_mapped) {
  auto [a, b] = co_await f.connect();
  *out_mapped = b.peer_endpoint().is_v4();
}

// In a child process: a network namespace of its own (an unprivileged user namespace),
// loopback up and net.ipv6.bindv6only set, so a socket left at the system's default would
// be IPv6-only. Then IPv4 must still pass through the dual-stack sockets: an IPv4 client
// to a tcp6 listener on the unspecified address, a tcp6 connect to a mapped address, and
// udp6 sockets bound to the mapped loopback. The child's exit status: 0 they did, 1 not,
// 77 no namespace here.
int v4_through_dual_stack_under_bindv6only() {
  if (::unshare(CLONE_NEWUSER | CLONE_NEWNET) != 0)
    return 77;
  const int ctl = ::socket(AF_INET, SOCK_DGRAM, 0);
  ::ifreq lo{};
  std::strncpy(lo.ifr_name, "lo", sizeof lo.ifr_name - 1);
  if (ctl < 0 || ::ioctl(ctl, SIOCGIFFLAGS, &lo) != 0)
    return 77;
  lo.ifr_flags = static_cast<short>(lo.ifr_flags | IFF_UP);
  if (::ioctl(ctl, SIOCSIFFLAGS, &lo) != 0)
    return 77;
  ::close(ctl);
  const int sysctl = ::open("/proc/sys/net/ipv6/bindv6only", O_WRONLY | O_CLOEXEC);
  if (sysctl < 0 || ::write(sysctl, "1", 1) != 1)
    return 77;
  ::close(sysctl);
  uring::ring r;
  if (!r.init())
    return 77;
  seen6 seen;
  bool mapped = false;
  try {
    if (!drive(r, dual_stack_accept(r, &seen), time::seconds(5)) || !seen.accepted_peer.is_v4())
      return 1;
    stream6_fixture streams(family::mapped);
    if (!streams.run(mapped_pair(streams, &mapped)) || !mapped)
      return 1;
  } catch (const vtr::failure&) {
    return 1;
  }
  return udp6_case(family::mapped, "roundtrip") ? 0 : 1;
}
} // namespace

TEST_CASE("uring-ipv6: sockets are dual-stack even where the system's default is IPv6-only") {
  const pid_t child = ::fork();
  REQUIRE(child >= 0);
  if (child == 0)
    ::_exit(v4_through_dual_stack_under_bindv6only());
  int status = 0;
  REQUIRE(::waitpid(child, &status, 0) == child);
  REQUIRE(WIFEXITED(status));
  if (WEXITSTATUS(status) == 77)
    SKIP("no unprivileged network namespace here");
  CHECK_EQ(WEXITSTATUS(status), 0);
}
