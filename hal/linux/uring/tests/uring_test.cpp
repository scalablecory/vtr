// io_uring backend against the async-io contract suites, over loopback. Driven by a plain
// loop (no executor), which also demonstrates that uring does not need the executor.
#include <vtr/coro/detached.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/io/testing/clock_contract.hpp>
#include <vtr/io/testing/datagram_contract.hpp>
#include <vtr/io/testing/socket_source_contract.hpp>
#include <vtr/io/testing/stream_contract.hpp>
#include <vtr/io/testing/stream_source_contract.hpp>
#include <vtr/io/testing/write_level_contract.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/uring/doorbell.hpp>
#include <vtr/uring/net.hpp>

#include <chrono>
#include <thread>

#include <cerrno>
#include <csignal>
#include <cstdio>
#include <ctime>
#include <fcntl.h>
#include <netinet/tcp.h>
#include <string>
#include <sys/ioctl.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <unistd.h>
#include <utility>
#include <vector>
#include <vtr/allocators/pages.hpp>

using namespace vtr;

namespace {

void print(const io::testing::report& r) {
  if (!r.ok())
    std::fprintf(stderr, "  contract case '%s' failed: %s (line %d)\n", r.suite_case, r.expr,
                 r.line);
}

// Runs `t` to completion with nothing but the ring (mirrored in uring_ipv6_test.cpp's
// drive: change both).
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

const io::ipv4_address loopback = io::ipv4_address::from_octets(127, 0, 0, 1);

struct stream_fixture {
  using stream_type = uring::tcp_stream;
  uring::ring r;
  fixed_buffer_pool<2048, 512> pool;
  stream_fixture() { VTR_ASSERT(r.init().has_value()); }

  static task<void> do_accept(uring::tcp_listener& l, uring::tcp_stream* out) {
    auto s = co_await l.accept();
    VTR_ASSERT(s.has_value());
    *out = std::move(*s);
  }
  static task<void> do_connect(uring::ring& r, io::ipv4_endpoint ep, uring::tcp_stream* out) {
    auto s = co_await uring::connect(r, ep);
    VTR_ASSERT(s.has_value());
    *out = std::move(*s);
  }
  task<std::pair<uring::tcp_stream, uring::tcp_stream>> connect() {
    auto l = uring::tcp_listener::listen(r, {loopback, 0});
    uring::tcp_stream a, b;
    co_await when_all(do_accept(l, &b), do_connect(r, l.local_endpoint(), &a));
    a.set_zero_copy(zero_copy);
    b.set_zero_copy(zero_copy);
    if (small_buffers) {
      // Loopback otherwise takes a 256 KiB send whole, so a send that must loop
      // (MSG_WAITALL) would pass without looping (M3 review: the gather's MSG_WAITALL).
      const int small = 4096;
      for (const int fd : {a.fd(), b.fd()}) {
        VTR_ASSERT(::setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &small, sizeof small) == 0);
        VTR_ASSERT(::setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &small, sizeof small) == 0);
      }
    }
    co_return std::pair{std::move(a), std::move(b)};
  }
  lease buffer() {
    auto l = pool.try_acquire();
    VTR_ASSERT(!l.empty());
    return l;
  }
  bool run(task<void> t) { return drive(r, std::move(t)); }
  std::size_t buffers_free() const noexcept { return pool.available(); }
  bool zero_copy = false;     // owned writes as IORING_OP_SEND_ZC
  bool small_buffers = false; // 4 KiB socket buffers: large sends are taken in parts
};

struct datagram_fixture {
  using socket_type = uring::udp_socket;
  uring::ring r;
  fixed_buffer_pool<2048, 64> pool;
  datagram_fixture() { VTR_ASSERT(r.init().has_value()); }
  task<std::pair<uring::udp_socket, uring::udp_socket>> open_pair() {
    auto a = uring::udp_socket::bind(r, {loopback, 0});
    auto b = uring::udp_socket::bind(r, {loopback, 0});
    co_return std::pair{std::move(a), std::move(b)};
  }
  // The pair, the first having sent to a loopback port nobody is bound to. With IP_RECVERR
  // the kernel reports the port unreachable on an unbound socket too (ip(7)): its next
  // receive returns ECONNREFUSED.
  task<std::pair<uring::udp_socket, uring::udp_socket>> refused_pair() {
    auto [a, b] = co_await open_pair();
    const int on = 1;
    VTR_ASSERT(::setsockopt(a.fd(), IPPROTO_IP, IP_RECVERR, &on, sizeof on) == 0);
    io::ipv4_endpoint nobody{};
    {
      auto gone = uring::udp_socket::bind(r, {loopback, 0});
      nobody = gone.local_endpoint();
    }
    auto out = buffer();
    out.append(1);
    auto sent = co_await a.send_to(std::move(out), nobody);
    VTR_ASSERT(sent.status.has_value());
    co_return std::pair{std::move(a), std::move(b)};
  }
  uring::udp_socket bind_same(const uring::udp_socket& s) {
    return uring::udp_socket::bind(r, s.local_endpoint());
  }
  lease buffer() { return pool.try_acquire(); }
  bool run(task<void> t) { return drive(r, std::move(t)); }
  std::size_t buffers_free() const noexcept { return pool.available(); }
};

// The source of fresh sockets a DNS resolver takes (`uring::udp_socket_source`), answered by a
// peer on loopback.
struct socket_source_fixture {
  using source_type = uring::udp_socket_source;
  uring::ring r;
  fixed_buffer_pool<2048, 64> pool;
  source_type src{&r};
  uring::udp_socket peer_sock;
  socket_source_fixture() {
    VTR_ASSERT(r.init().has_value());
    peer_sock = uring::udp_socket::bind(r, {loopback, 0});
  }
  source_type& source() { return src; }
  uring::udp_socket& peer() { return peer_sock; }
  io::ipv4_endpoint peer_endpoint() const { return peer_sock.local_endpoint(); }
  lease buffer() { return pool.try_acquire(); }
  bool run(task<void> t) { return drive(r, std::move(t)); }
};

// The source of TCP connections a DNS resolver takes after a truncated answer
// (`uring::tcp_stream_source`): a listener on loopback, and a loopback port whose listener
// was closed (nobody listens there).
struct stream_source_fixture {
  using source_type = uring::tcp_stream_source;
  uring::ring r;
  fixed_buffer_pool<2048, 64> pool;
  source_type src{&r};
  uring::tcp_listener l;
  io::ipv4_endpoint closed{};
  stream_source_fixture() {
    VTR_ASSERT(r.init().has_value());
    l = uring::tcp_listener::listen(r, {loopback, 0});
    closed = uring::tcp_listener::listen(r, {loopback, 0}).local_endpoint();
  }
  source_type& source() { return src; }
  uring::tcp_listener& listener() { return l; }
  io::ipv4_endpoint listener_endpoint() const { return l.local_endpoint(); }
  io::ipv4_endpoint closed_endpoint() const { return closed; }
  lease buffer() { return pool.try_acquire(); }
  bool run(task<void> t) { return drive(r, std::move(t)); }
};

} // namespace

TEST_CASE("uring: ring setup reports features") {
  uring::ring r;
  auto ok = r.init();
  REQUIRE(ok.has_value());
  CHECK(r.op_supported(IORING_OP_RECVMSG));
  std::fprintf(stderr, "  setup flags %#x, features %#x\n", r.setup_flags(), r.features());
}

namespace {
// One stream contract case over kernel TCP on a fresh ring; it must leave no operation
// in flight.
bool tcp_case(const char* name) {
  stream_fixture f;
  auto r = io::testing::run_stream_case(f, name);
  print(r);
  return r.ok() && f.r.table().in_use() == 0;
}
bool udp_case(const char* name) {
  datagram_fixture f;
  auto r = io::testing::run_datagram_case(f, name);
  print(r);
  return r.ok();
}
} // namespace

// The stream contract over TCP, one test case per contract case.
TEST_CASE("uring: TCP stream contract: written bytes arrive intact") {
  CHECK(tcp_case("transfer"));
}
TEST_CASE("uring: TCP stream contract: a bulk transfer arrives complete and in order") {
  CHECK(tcp_case("bulk"));
}
TEST_CASE("uring: TCP stream contract: both directions at once") { CHECK(tcp_case("full_duplex")); }
TEST_CASE("uring: TCP stream contract: sends of owned buffers arrive in order") {
  CHECK(tcp_case("owned_sends"));
}
TEST_CASE("uring: TCP stream contract: a half close gives EOF; the other direction goes on") {
  CHECK(tcp_case("eof_and_half_close"));
}
TEST_CASE("uring: TCP stream contract: a canceled read returns its buffer; the stream goes on") {
  CHECK(tcp_case("cancel_pending_read"));
}
TEST_CASE("uring: TCP stream contract: a read with a canceled token completes canceled") {
  CHECK(tcp_case("precanceled"));
}
TEST_CASE("uring: TCP stream contract: the peer's close gives EOF or a reset") {
  CHECK(tcp_case("peer_close_gives_eof"));
}
TEST_CASE("uring: TCP stream contract: flush, and a write that shuts down after its data") {
  CHECK(tcp_case("write_modes"));
}
TEST_CASE("uring: TCP stream contract: a shutdown write with no data gives EOF") {
  CHECK(tcp_case("shutdown_alone"));
}
TEST_CASE("uring: TCP stream contract: an owned write that shuts down gives up its lease") {
  CHECK(tcp_case("owned_shutdown"));
}
TEST_CASE("uring: TCP stream contract: gather writes of copied and borrowed ranges arrive in "
          "order") {
  CHECK(tcp_case("gather_sends"));
}
TEST_CASE("uring: TCP stream contract: gathers ending in a shutdown deliver every byte, then "
          "EOF") {
  CHECK(tcp_case("gather_shutdown"));
}
TEST_CASE("uring: TCP stream contract: an empty gather with a shutdown still shuts down") {
  CHECK(tcp_case("gather_shutdown_empty"));
}
TEST_CASE("uring: TCP stream contract: a closed end's operations throw closed, the leases "
          "back") {
  CHECK(tcp_case("closed_end_throws"));
}
TEST_CASE("uring: TCP stream contract: a read into a full lease and a write after shutdown "
          "throw") {
  CHECK(tcp_case("misuse_throws"));
}
TEST_CASE("uring: TCP stream contract: a write whose token was requested before it sends "
          "nothing") {
  CHECK(tcp_case("precanceled_write"));
}
TEST_CASE("uring: TCP stream contract: a read waits through many writes of its own end") {
  CHECK(tcp_case("read_through_writes"));
  stream_fixture small; // and the writes wait, each for room
  small.small_buffers = true;
  const auto r = io::testing::run_stream_case(small, "read_through_writes");
  print(r);
  CHECK(r.ok());
}
TEST_CASE("uring: with 4 KiB socket buffers, sends that shut down deliver every byte, then EOF") {
  // A send linked to its shutdown must take all of its bytes (MSG_WAITALL): a short send
  // would fail the write, or shut down with data unsent.
  for (const char* name : {"gather_shutdown", "write_modes", "owned_shutdown", "bulk"}) {
    stream_fixture f;
    f.small_buffers = true;
    auto r = io::testing::run_stream_case(f, name);
    print(r);
    CHECK(r.ok());
  }
}
namespace {
task<void> big_owned_write(uring::tcp_stream& s, std::span<std::byte> store, io::write_mode o,
                           io::testing::report& r) {
  for (std::size_t j = 0; j < store.size(); ++j)
    store[j] = static_cast<std::byte>((23 + j) * 2654435761u >> 24);
  auto l = lease::borrow(store);
  l.commit(static_cast<std::uint32_t>(store.size()));
  auto c = co_await s.write_owned(std::move(l), {}, o);
  VTR_CONTRACT(r, c.status && *c.status == store.size());
}
task<void> big_owned_case(stream_fixture& f, io::write_mode o, io::testing::report& r) {
  auto [a, b] = co_await f.connect();
  static std::byte store[256 * 1024];
  if (o.ends())
    co_await when_all(big_owned_write(a, store, o, r),
                      io::testing::stream_cases::bulk_reader_eof(f, b, sizeof store, 23, r));
  else
    co_await when_all(big_owned_write(a, store, o, r),
                      io::testing::stream_cases::bulk_reader(f, b, sizeof store, 23, r));
}
} // namespace

TEST_CASE("uring: with 4 KiB socket buffers, a 256 KiB owned send is taken whole") {
  // write_owned sends the whole region (MSG_WAITALL), with and without a linked shutdown.
  for (const io::write_mode o : {io::write_mode(io::write), io::flush | io::end}) {
    stream_fixture f;
    f.small_buffers = true;
    io::testing::report r;
    REQUIRE(f.run(big_owned_case(f, o, r)));
    print(r);
    CHECK(r.ok());
  }
}
TEST_CASE("uring: TCP stream contract: gathers through a stream without write_gather") {
  CHECK(tcp_case("gather_sends_plain"));
  CHECK(tcp_case("gather_shutdown_plain"));
}
TEST_CASE("uring: TCP stream contract: an abort gives the peer a reset, not EOF") {
  CHECK(tcp_case("abort_resets_peer"));
  CHECK(tcp_case("abort_before_read"));
}

// The datagram contract over UDP, one test case per contract case.
TEST_CASE("uring: UDP datagram contract: a datagram and its reply to the reported source") {
  CHECK(udp_case("roundtrip"));
}
TEST_CASE("uring: UDP datagram contract: message boundaries are kept") {
  CHECK(udp_case("boundaries"));
}
TEST_CASE("uring: UDP datagram contract: a datagram larger than the buffer is truncated") {
  CHECK(udp_case("truncation"));
}
TEST_CASE("uring: UDP datagram contract: a canceled receive returns its buffer") {
  CHECK(udp_case("cancel_receive"));
}
TEST_CASE("uring: UDP datagram contract: binding a bound endpoint throws state_conflict") {
  CHECK(udp_case("bind_in_use"));
}
TEST_CASE("uring: UDP datagram contract: a closed socket's receives and sends throw "
          "state_conflict") {
  CHECK(udp_case("closed_socket_throws"));
}
TEST_CASE("uring: UDP datagram contract: a port unreachable is a value on the next receive, "
          "once") {
  CHECK(udp_case("icmp_error_is_value"));
}
TEST_CASE("uring: UDP datagram contract: what waits is handed out at once, in its order") {
  CHECK(udp_case("waiting_at_once"));
}
TEST_CASE("uring: UDP datagram contract: several sends at once each answer for themselves") {
  CHECK(udp_case("sends_together"));
}
TEST_CASE("uring: UDP datagram contract: a socket that never fragments goes on as before") {
  CHECK(udp_case("never_fragment"));
}

namespace {
bool source_case(const char* name) {
  socket_source_fixture f;
  auto r = io::testing::run_socket_source_case(f, name);
  print(r);
  return r.ok();
}
} // namespace

// The socket source contract (`uring::udp_socket_source`, a DNS resolver's sockets).
TEST_CASE("uring: socket source contract: two sockets at once, each on its own port") {
  CHECK(source_case("fresh"));
}
TEST_CASE("uring: socket source contract: successive ports follow no stride") {
  CHECK(source_case("unpredictable"));
}

namespace {
bool stream_source_case(const char* name) {
  stream_source_fixture f;
  auto r = io::testing::run_stream_source_case(f, name);
  print(r);
  return r.ok() && f.r.table().in_use() == 0;
}
} // namespace

// The stream source contract (`uring::tcp_stream_source`, a DNS resolver's TCP retry).
TEST_CASE("uring: stream source contract: a connection carries bytes both ways") {
  CHECK(stream_source_case("connects"));
}
TEST_CASE("uring: stream source contract: a port nobody listens on refuses") {
  CHECK(stream_source_case("refused"));
}
TEST_CASE("uring: stream source contract: a canceled token gives no stream") {
  CHECK(stream_source_case("cancels"));
}

TEST_CASE("uring: monotonic clock passes the clock contract") {
  uring::monotonic_clock c;
  const char* r = io::testing::clock_contract(c, [](time::duration d) {
    ::timespec ts{0, static_cast<long>(d.ns)};
    ::nanosleep(&ts, nullptr);
  });
  CHECK(r == nullptr);
}

namespace {
task<void> read_forever(uring::udp_socket& s, lease l) {
  (void)co_await s.receive_from(std::move(l));
}
} // namespace

TEST_CASE("uring: abandoned receive keeps its buffer until the kernel lets go") {
  uring::ring r;
  REQUIRE(r.init().has_value());
  fixed_buffer_pool<2048, 4> pool;
  auto s = uring::udp_socket::bind(r, {loopback, 0});
  {
    auto t = read_forever(s, pool.try_acquire());
    t.handle().resume(); // suspended with the receive in the kernel
    r.poll();
    CHECK_EQ(pool.available(), 3u);
  } // coroutine destroyed; the ring cancels the operation
  CHECK_EQ(pool.available(), 3u); // still owned until the cancel completes
  for (int i = 0; i < 100 && pool.available() != 4u; ++i)
    r.wait(uring::monotonic_clock{}.now() + time::milliseconds(10));
  CHECK_EQ(pool.available(), 4u);
  CHECK_EQ(r.table().in_use(), 0u);
  CHECK_EQ(r.table().stats().abandoned, 1u);
}

namespace {
task<void> send_bytes(uring::udp_socket& from, io::ipv4_endpoint to, lease datagram) {
  (void)co_await from.send_to(std::move(datagram), to);
}
} // namespace

// What quic's driver rests on when its serve is destroyed with sends on their way.
TEST_CASE("uring: UDP sends that are destroyed before the kernel saw them keep their buffers "
          "until it has answered") {
  uring::ring r;
  REQUIRE(r.init().has_value());
  constexpr std::size_t count = 4;
  fixed_buffer_pool<2048, count> pool;
  auto from = uring::udp_socket::bind(r, {loopback, 0});
  auto to = uring::udp_socket::bind(r, {loopback, 0});
  {
    std::vector<task<void>> sends;
    for (std::size_t i = 0; i < count; ++i) {
      auto datagram = pool.try_acquire();
      for (std::byte& octet : datagram.append(100))
        octet = static_cast<std::byte>(i + 1);
      sends.push_back(send_bytes(from, to.local_endpoint(), std::move(datagram)));
      sends.back().handle().resume(); // queued in the ring, and not submitted
    }
  } // the coroutines are destroyed
  CHECK_EQ(pool.available(), 0u);
  CHECK_EQ(r.table().stats().abandoned, count);
  for (int i = 0; i < 100 && r.table().in_use() != 0; ++i)
    r.wait(uring::monotonic_clock{}.now() + time::milliseconds(10));
  CHECK_EQ(pool.available(), count);
  // Each went with its bytes, or was taken back in time.
  std::array<std::byte, 200> room{};
  std::array<io::waiting_datagram<io::ipv4_endpoint>, 1> came{{{.room = room}}};
  while (to.receive_waiting(came) == 1) {
    CHECK_EQ(came[0].size, 100u);
    for (std::size_t i = 1; i < 100; ++i)
      CHECK(room[i] == room[0]);
  }
}

namespace {
task<void> receive_once(uring::udp_socket& s, lease l, bool* done) {
  auto c = co_await s.receive_from(std::move(l));
  *done = c.status.has_value();
}
} // namespace

TEST_CASE("uring: poll enters the kernel only when completions wait for it") {
  // With an operation in flight, poll() entered the kernel on every pass (to run deferred
  // task work) whether or not any was pending: a system call per executor loop pass.
  uring::ring r;
  REQUIRE(r.init().has_value());
  fixed_buffer_pool<2048, 2> pool;
  auto s = uring::udp_socket::bind(r, {loopback, 0});
  bool done = false;
  auto t = receive_once(s, pool.try_acquire(), &done);
  t.handle().resume(); // the receive is submitted with the next poll
  r.poll();
  const std::uint64_t before = r.stats().enters;
  for (int i = 0; i < 100; ++i)
    r.poll();
  CHECK(r.stats().enters - before < 10); // was 100
  // A datagram arrives: poll() alone must see that the completion waits and post it.
  const int tx = ::socket(AF_INET, SOCK_DGRAM, 0);
  REQUIRE(tx >= 0);
  ::sockaddr_in a{};
  a.sin_family = AF_INET;
  a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  a.sin_port = htons(s.local_endpoint().port());
  REQUIRE(::sendto(tx, "x", 1, 0, reinterpret_cast<::sockaddr*>(&a), sizeof a) == 1);
  for (int i = 0; i < 1000 && !done; ++i) {
    r.poll();
    ::usleep(1000);
  }
  CHECK(done);
  ::close(tx);
}

namespace {
int nodelay_of(int fd) {
  int v = -1;
  ::socklen_t len = sizeof v;
  ::getsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &v, &len);
  return v;
}
task<void> connect_with(uring::ring& r, io::ipv4_endpoint ep, uring::tcp_options o,
                        uring::tcp_stream* out) {
  auto s = co_await uring::connect(r, ep, {}, o);
  VTR_ASSERT(s.has_value());
  *out = std::move(*s);
}
task<void> connect_pair(uring::ring& r, uring::tcp_options o, int* accepted, int* connected) {
  auto l = uring::tcp_listener::listen(r, {loopback, 0}, 16, o);
  uring::tcp_stream a, b;
  co_await when_all(stream_fixture::do_accept(l, &b), connect_with(r, l.local_endpoint(), o, &a));
  *accepted = nodelay_of(b.fd());
  *connected = nodelay_of(a.fd());
}
} // namespace

TEST_CASE("uring: TCP_NODELAY is the application's choice, off by default") {
  // Accept and connect leave the kernel's default (Nagle on) as it is.
  uring::ring r;
  REQUIRE(r.init().has_value());
  int acc = -1, con = -1;
  REQUIRE(drive(r, connect_pair(r, {}, &acc, &con)));
  CHECK_EQ(acc, 0);
  CHECK_EQ(con, 0);
  REQUIRE(drive(r, connect_pair(r, {.nodelay = true}, &acc, &con)));
  CHECK(acc != 0); // inherited from the listener
  CHECK(con != 0);
}

TEST_CASE("uring: a wildcard-bound UDP socket reports INADDR_ANY, not loopback") {
  uring::ring r;
  REQUIRE(r.init().has_value());
  auto s = uring::udp_socket::bind(r, {io::ipv4_address::any(), 0});
  const auto ep = s.local_endpoint();
  CHECK(ep.address().is_any());
  CHECK(ep.port() != 0u);
}

namespace {
task<void> send_byte(uring::udp_socket& s, buffer_pool& pool, io::ipv4_endpoint to) {
  auto b = pool.try_acquire();
  b.append(1);
  (void)co_await s.send_to(std::move(b), to);
}
// The TTL of the next datagram on a plain socket with IP_RECVTTL, or -1.
int received_ttl(int fd) {
  std::byte data[16];
  alignas(::cmsghdr) std::byte control[64];
  ::iovec iov{data, sizeof data};
  ::msghdr m{};
  m.msg_iov = &iov;
  m.msg_iovlen = 1;
  m.msg_control = control;
  m.msg_controllen = sizeof control;
  if (::recvmsg(fd, &m, MSG_DONTWAIT) < 0)
    return -1;
  for (auto* c = CMSG_FIRSTHDR(&m); c; c = CMSG_NXTHDR(&m, c))
    if (c->cmsg_level == IPPROTO_IP && c->cmsg_type == IP_TTL) {
      int ttl = 0;
      std::memcpy(&ttl, CMSG_DATA(c), sizeof ttl);
      return ttl;
    }
  return -1;
}
} // namespace

TEST_CASE("uring: set_ttl sets the IP TTL of what a UDP socket sends") {
  const int rx = ::socket(AF_INET, SOCK_DGRAM, 0);
  REQUIRE(rx >= 0);
  const int on = 1;
  ::setsockopt(rx, IPPROTO_IP, IP_RECVTTL, &on, sizeof on);
  ::sockaddr_in a{};
  a.sin_family = AF_INET;
  a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  ::socklen_t len = sizeof a;
  REQUIRE(::bind(rx, reinterpret_cast<::sockaddr*>(&a), sizeof a) == 0);
  ::getsockname(rx, reinterpret_cast<::sockaddr*>(&a), &len);
  const io::ipv4_endpoint to{loopback, ntohs(a.sin_port)};

  uring::ring r;
  REQUIRE(r.init().has_value());
  auto s = uring::udp_socket::bind(r, {loopback, 0});
  fixed_buffer_pool<64, 2> pool;
  s.set_ttl(255);
  REQUIRE(drive(r, send_byte(s, pool, to)));
  CHECK_EQ(received_ttl(rx), 255);
  s.set_ttl(0); // back to the route's default (64 on Linux)
  REQUIRE(drive(r, send_byte(s, pool, to)));
  CHECK_EQ(received_ttl(rx), 64);
  ::close(rx);
  s.close();
  void (uring::udp_socket::* volatile set)(std::uint8_t) = &uring::udp_socket::set_ttl;
  bool closed = false;
  try {
    (s.*set)(1);
  } catch (const vtr::state_conflict& e) {
    closed = e.code() == io::error::closed;
  }
  CHECK(closed); // a closed socket's TTL throws, as its operations do
}

namespace {
std::size_t open_fds() {
  std::size_t n = 0;
  for (int fd = 0; fd < 1024; ++fd)
    if (::fcntl(fd, F_GETFD) >= 0)
      ++n;
  return n;
}
} // namespace

namespace {
// What bind threw: its kind's name and code, or "none".
struct bind_outcome {
  const char* kind = "none";
  io::error code{};
};
bind_outcome try_bind(uring::ring& r, io::ipv4_endpoint ep, const uring::udp_options& o) {
  uring::udp_socket (*volatile bind)(uring::ring&, io::ipv4_endpoint, const uring::udp_options&) =
      &uring::udp_socket::bind;
  bind_outcome out;
  try {
    (void)bind(r, ep, o);
  } catch (const vtr::invalid_argument& e) {
    out = {"invalid_argument", e.code()};
  } catch (const vtr::state_conflict& e) {
    out = {"state_conflict", e.code()};
  } catch (const vtr::io_failure& e) {
    out = {"io_failure", e.code()};
  }
  return out;
}
} // namespace

TEST_CASE("uring: a socket option that fails fails the bind and closes the socket") {
  uring::ring r;
  REQUIRE(r.init().has_value());
  const std::size_t before = open_fds();
  uring::udp_options o;
  o.multicast_group = io::ipv4_address::from_octets(224, 0, 0, 251);
  o.multicast_interface = io::ipv4_address::from_octets(192, 0, 2, 1); // on no interface
  const auto seen = try_bind(r, {io::ipv4_address::any(), 0}, o);
  CHECK(std::string_view(seen.kind) != "none");
  CHECK_EQ(open_fds(), before);
}

TEST_CASE("uring: binding an address not ours throws invalid_argument (address_unavailable)") {
  uring::ring r;
  REQUIRE(r.init().has_value());
  const std::size_t before = open_fds();
  const auto seen = try_bind(r, {io::ipv4_address::from_octets(192, 0, 2, 1), 0}, {});
  CHECK(std::string_view(seen.kind) == "invalid_argument");
  CHECK(seen.code == io::error::address_unavailable);
  CHECK_EQ(open_fds(), before);
}

namespace {
task<void> send_status(uring::udp_socket& s, lease datagram, io::ipv4_endpoint to,
                       const char** kind, io::error* code) {
  try {
    auto c = co_await s.send_to(std::move(datagram), to);
    *kind = "value";
    *code = c.status ? io::error{} : c.status.error();
  } catch (const vtr::invalid_argument& e) {
    *kind = "invalid_argument";
    *code = e.code();
  }
}
} // namespace

TEST_CASE("uring: a datagram larger than UDP carries throws invalid_argument (message_too_long), "
          "the lease back") {
  uring::ring r;
  REQUIRE(r.init().has_value());
  auto s = uring::udp_socket::bind(r, {loopback, 0});
  static std::byte big[70000];
  auto datagram = lease::borrow(big);
  datagram.commit(sizeof big);
  const char* kind = "none";
  io::error code{};
  REQUIRE(drive(r, send_status(s, std::move(datagram), s.local_endpoint(), &kind, &code)));
  CHECK(std::string_view(kind) == "invalid_argument");
  CHECK(code == io::error::message_too_long);
  CHECK_EQ(r.table().in_use(), 0u);
}

TEST_CASE("uring: kernel errno values map to io::error") {
  using vtr::io::error;
  const std::pair<int, error> cases[] = {{ECONNRESET, error::connection_reset},
                                         {EPIPE, error::connection_reset},
                                         {ECONNREFUSED, error::connection_refused},
                                         {ECONNABORTED, error::connection_aborted},
                                         {ETIMEDOUT, error::timed_out},
                                         {ETIME, error::timed_out},
                                         {ENOTCONN, error::not_connected},
                                         {EISCONN, error::already_connected},
                                         {EADDRINUSE, error::address_in_use},
                                         {EADDRNOTAVAIL, error::address_unavailable},
                                         {ENETUNREACH, error::network_unreachable},
                                         {EHOSTUNREACH, error::host_unreachable},
                                         {ENOBUFS, error::no_buffer_space},
                                         {ENOMEM, error::no_buffer_space},
                                         {EAGAIN, error::no_buffer_space},
                                         {EMSGSIZE, error::message_too_long},
                                         {EINVAL, error::invalid_argument},
                                         {EBADF, error::closed},
                                         {EOPNOTSUPP, error::unsupported},
                                         {ECANCELED, error::canceled},
                                         {EIO, error::io_failure}};
  for (const auto& [e, want] : cases) {
    if (vtr::uring::from_errno(e) != want)
      std::fprintf(stderr, "  errno %d -> %s\n", e,
                   vtr::io::to_string(vtr::uring::from_errno(e)).data());
    CHECK(vtr::uring::from_errno(e) == want);
  }
}

namespace {
// io_uring_enter fault injection: submissions fail with `err` (`times` times, or always if
// negative); every other call is made for real.
struct enter_faults {
  int err = -EBUSY;
  int times = -1;
  unsigned submit_calls = 0;
  static int hook(void* ctx, unsigned to_submit, unsigned) noexcept {
    auto* f = static_cast<enter_faults*>(ctx);
    if (to_submit == 0)
      return uring::ring::enter_passthrough;
    ++f->submit_calls;
    if (f->times == 0)
      return uring::ring::enter_passthrough;
    if (f->times > 0)
      --f->times;
    return f->err;
  }
};
// A NOP whose completion matches no operation (user_data 0 is never a live op id).
bool queue_stale_nop(uring::ring& r) {
  ::io_uring_sqe* e = r.sqe();
  if (!e)
    return false;
  e->opcode = IORING_OP_NOP;
  return true;
}
} // namespace

TEST_CASE("uring: a deferred submission is neither reaped inside flush nor retried in a spin") {
  uring::ring r;
  REQUIRE(r.init(8).has_value());
  REQUIRE(queue_stale_nop(r));
  r.flush(); // completes at once: a CQE waits to be reaped
  const auto cqes = r.stats().cqes;
  REQUIRE(queue_stale_nop(r));
  enter_faults f{-EBUSY, 3};
  r.set_enter_hook(&enter_faults::hook, &f);
  r.flush();
  CHECK_EQ(f.submit_calls, 1u);   // one attempt, then left for the next poll
  CHECK_EQ(r.stats().cqes, cqes); // nothing reaped (no coroutine resumed) inside flush
  CHECK_EQ(r.stats().submits_deferred, 1u);
  r.set_enter_hook(nullptr, nullptr);
  for (int i = 0; i < 100 && r.stats().cqes < cqes + 2; ++i)
    r.wait(uring::monotonic_clock{}.now() + time::milliseconds(10));
  CHECK_EQ(r.stats().cqes, cqes + 2);
}

namespace {
// A value's code, or the code of the state_conflict thrown (closed under it).
task<void> receive_status(uring::udp_socket& s, lease l, io::error* err) {
  try {
    auto r = co_await s.receive_from(std::move(l));
    *err = r.status ? io::error{} : r.status.error();
  } catch (const vtr::state_conflict& e) {
    *err = e.code();
  }
}
} // namespace

TEST_CASE("uring: close cancels its own operations when the cancel's submission is deferred, "
          "and no new socket takes the number meanwhile") {
  // A cancel by descriptor number queued at close, its submission failed (EBUSY), would be
  // resolved by the kernel later, against whatever socket had taken the number then.
  uring::ring r;
  REQUIRE(r.init(8).has_value());
  fixed_buffer_pool<2048, 4> pool;
  auto a = uring::udp_socket::bind(r, {loopback, 0});
  const int number = a.fd();
  io::error ea = io::error::io_failure, eb = io::error::io_failure;
  auto ta = receive_status(a, pool.try_acquire(), &ea);
  ta.handle().resume();
  r.poll(); // the receive is in the kernel
  enter_faults f{-EBUSY, 1};
  r.set_enter_hook(&enter_faults::hook, &f);
  a.close(); // its cancel is queued, not submitted
  r.set_enter_hook(nullptr, nullptr);
  auto b = uring::udp_socket::bind(r, {loopback, 0});
  CHECK(b.fd() != number); // held until the old receive's terminal completion (close_fd)
  auto tb = receive_status(b, pool.try_acquire(), &eb);
  tb.handle().resume();
  for (int i = 0; i < 50 && !ta.handle().done(); ++i)
    r.wait(uring::monotonic_clock{}.now() + time::milliseconds(10));
  CHECK(ta.handle().done()); // the old socket's receive ended, closed under it
  CHECK(ea == io::error::closed);
  CHECK(!tb.handle().done()); // the new socket's is untouched
  b.close();
  for (int i = 0; i < 50 && !tb.handle().done(); ++i)
    r.wait(uring::monotonic_clock{}.now() + time::milliseconds(10));
}

TEST_CASE("uring: a cancel that finds the submission queue full is sent later") {
  uring::ring r;
  REQUIRE(r.init(8).has_value());
  fixed_buffer_pool<2048, 4> pool;
  auto s = uring::udp_socket::bind(r, {loopback, 0});
  enter_faults f; // every submission fails with EBUSY: the SQ fills
  {
    auto t = read_forever(s, pool.try_acquire());
    t.handle().resume(); // the receive is in the kernel and never completes on its own
    r.poll();
    REQUIRE(pool.available() == 3u);
    r.set_enter_hook(&enter_faults::hook, &f);
    while (queue_stale_nop(r)) {
    }
  } // the coroutine is destroyed: its receive must be canceled, with no SQE free
  CHECK_EQ(r.stats().cancels_deferred, 1u);
  r.set_enter_hook(nullptr, nullptr);
  for (int i = 0; i < 100 && pool.available() != 4u; ++i)
    r.wait(uring::monotonic_clock{}.now() + time::milliseconds(10));
  CHECK_EQ(pool.available(), 4u);
  CHECK_EQ(r.table().in_use(), 0u);
}

namespace {
task<void> receive_once(uring::udp_socket& s, lease l, io::error* err) {
  auto r = co_await s.receive_from(std::move(l));
  *err = r.status ? io::error{} : r.status.error();
}
} // namespace

// Page runs from the system pages until `allowed` of them were taken; then refused.
struct limited_pages {
  int allowed = 0;
  int taken = 0;
  static void* take(void* ctx, std::size_t bytes) noexcept {
    auto* self = static_cast<limited_pages*>(ctx);
    if (self->taken == self->allowed)
      return nullptr;
    ++self->taken;
    return alloc::pages::allocate(bytes);
  }
  static void give(void* ctx, void* memory, std::size_t bytes) noexcept {
    --static_cast<limited_pages*>(ctx)->taken;
    alloc::pages::deallocate(memory, bytes);
  }
  io::op_page_source source() noexcept { return {this, &take, &give}; }
};

TEST_CASE("uring: operations in flight grow the ring's table past one chunk") {
  // A ring has no size of its own (decision 0124): more receives than one chunk of slots
  // holds are all in the kernel at once.
  uring::ring r;
  REQUIRE(r.init(8).has_value());
  constexpr std::uint32_t n = uring::ring::table_type::per_chunk + 2;
  static fixed_buffer_pool<64, n> pool;
  auto s = uring::udp_socket::bind(r, {loopback, 0});
  {
    std::vector<task<void>> receives;
    std::vector<io::error> e(n, io::error::io_failure);
    for (std::uint32_t i = 0; i < n; ++i) {
      receives.push_back(receive_once(s, pool.try_acquire(), &e[i]));
      receives.back().handle().resume();
    }
    CHECK_EQ(r.table().in_use(), std::size_t{n});
    CHECK_EQ(r.table().chunks_held(), 2u);
    CHECK_EQ(r.table().stats().exhausted, 0u);
  } // abandoned; their receives are canceled
  for (int i = 0; i < 100 && pool.available() != n; ++i)
    r.wait(uring::monotonic_clock{}.now() + time::milliseconds(10));
  CHECK_EQ(pool.available(), std::size_t{n});
  CHECK_EQ(r.table().chunks_held(), 1u); // the spare
}

TEST_CASE("uring: an operation that cannot get a slot's memory fails at once") {
  // Three page runs: the table's directory, its first chunk, the descriptors' table.
  limited_pages pages{.allowed = 3};
  {
    uring::ring r(pages.source());
    REQUIRE(r.init(8).has_value());
    constexpr std::uint32_t n = uring::ring::table_type::per_chunk;
    static fixed_buffer_pool<64, n + 1> pool;
    auto s = uring::udp_socket::bind(r, {loopback, 0});
    std::vector<io::error> e(n + 1, io::error::io_failure);
    {
      std::vector<task<void>> receives;
      for (std::uint32_t i = 0; i <= n; ++i) {
        receives.push_back(receive_once(s, pool.try_acquire(), &e[i]));
        receives.back().handle().resume();
      }
      // The last found no slot and no chunk: it failed at once and kept its buffer.
      CHECK(receives.back().handle().done());
      CHECK(e[n] == io::error::no_buffer_space);
      CHECK_EQ(r.table().in_use(), std::size_t{n});
      CHECK_EQ(r.table().stats().exhausted, 1u);
      CHECK_EQ(pool.available(), 1u);
    }
    for (int i = 0; i < 100 && pool.available() != n + 1; ++i)
      r.wait(uring::monotonic_clock{}.now() + time::milliseconds(10));
    CHECK_EQ(pool.available(), std::size_t{n + 1});
  }
  CHECK_EQ(pages.taken, 0); // the ring gave back every run
}

namespace {
void on_alarm(int) {}
} // namespace

TEST_CASE("uring: wait with nothing in flight blocks until a signal instead of returning") {
  uring::ring r;
  REQUIRE(r.init().has_value());
  struct ::sigaction sa{}, old{};
  sa.sa_handler = &on_alarm; // no SA_RESTART: the wait returns on the signal
  ::sigaction(SIGALRM, &sa, &old);
  ::itimerval it{};
  it.it_value.tv_usec = 100'000;
  ::setitimer(ITIMER_REAL, &it, nullptr);
  const auto start = uring::monotonic_clock{}.now();
  r.wait(time::instant::max());
  const auto waited = uring::monotonic_clock{}.now() - start;
  ::sigaction(SIGALRM, &old, nullptr);
  CHECK(waited >= time::milliseconds(80)); // it returned at once before: callers spun
}

namespace {
// A connected pair on `r`, for tests that need a ring set up their own way.
task<void> pair_on(uring::ring& r, uring::tcp_stream* a, uring::tcp_stream* b) {
  auto l = uring::tcp_listener::listen(r, {loopback, 0});
  co_await when_all(stream_fixture::do_accept(l, b),
                    stream_fixture::do_connect(r, l.local_endpoint(), a));
}
struct write_result {
  bool done = false;
  io::result<std::size_t> status = std::unexpected(io::error::io_failure);
  bool lease_back = false; // a value's lease came back in the completion
  bool thrown = false;     // the status is the code a failure threw
};
task<void> shutdown_write_status(uring::tcp_stream& s, lease l, write_result* out,
                                 io::write_mode mode = io::flush | io::end) {
  try {
    auto c = co_await s.write(std::move(l), {}, mode);
    out->status = c.status;
    out->lease_back = !c.buffer.empty();
  } catch (const vtr::failure& f) {
    out->status = std::unexpected(f.code());
    out->thrown = true;
  }
  out->done = true;
}
task<void> read_all(uring::tcp_stream& s, lease l, std::size_t* got, bool* eof) {
  try {
    for (;;) {
      auto c = co_await s.read(std::move(l));
      l = std::move(c.buffer);
      if (!c.status || *c.status == 0) {
        *eof = c.status.has_value();
        co_return;
      }
      *got += *c.status;
      l.clear();
    }
  } catch (const vtr::connection_failure&) { // a reset: no end of stream
  }
}
} // namespace

TEST_CASE("uring: a shutdown write needs two SQEs: with one free it fails, nothing sent, "
          "and the stream stays writable") {
  uring::ring r;
  REQUIRE(r.init(8).has_value());
  fixed_buffer_pool<2048, 4> pool;
  uring::tcp_stream a, b;
  REQUIRE(drive(r, pair_on(r, &a, &b)));
  enter_faults f; // submissions fail: the queued NOPs stay in the SQ
  r.set_enter_hook(&enter_faults::hook, &f);
  for (int i = 0; i < 7; ++i)
    REQUIRE(queue_stale_nop(r)); // one SQE left of eight
  write_result w;
  auto l = pool.try_acquire();
  l.append(10);
  auto t = shutdown_write_status(a, std::move(l), &w);
  t.handle().resume();
  CHECK(w.done); // failed at submission, without suspending
  CHECK(!w.status && w.status.error() == io::error::no_buffer_space);
  CHECK(w.lease_back);
  CHECK_EQ(r.table().in_use(), 0u);
  r.set_enter_hook(nullptr, nullptr);
  r.flush();
  // Nothing was submitted, so the stream is still writable (as the native stack's): the
  // shutdown write goes through now, and after it writes are refused.
  write_result again;
  auto l2 = pool.try_acquire();
  l2.append(1);
  REQUIRE(drive(r, shutdown_write_status(a, std::move(l2), &again)));
  CHECK(again.done);
  CHECK(again.status.has_value() && *again.status == 1u);
  write_result third;
  auto l3 = pool.try_acquire();
  l3.append(1);
  auto t3 = shutdown_write_status(a, std::move(l3), &third);
  t3.handle().resume();
  CHECK(third.done);
  CHECK(third.thrown); // state_conflict (closed): decision 0096 R10
  CHECK(!third.status && third.status.error() == io::error::closed);
}

TEST_CASE("uring: a shutdown write to a reset peer fails, and the shutdown is canceled") {
  uring::ring r;
  REQUIRE(r.init().has_value());
  fixed_buffer_pool<2048, 4> pool;
  uring::tcp_stream a, b;
  REQUIRE(drive(r, pair_on(r, &a, &b)));
  const ::linger lg{1, 0}; // close with RST
  REQUIRE(::setsockopt(b.fd(), SOL_SOCKET, SO_LINGER, &lg, sizeof lg) == 0);
  b.close();
  // The RST has arrived once a first send reports it (a send into a reset socket fails).
  write_result w;
  auto l = pool.try_acquire();
  l.append(100);
  REQUIRE(drive(r, shutdown_write_status(a, std::move(l), &w)));
  CHECK(!w.status.has_value());
  if (!w.status)
    CHECK(w.status.error() == io::error::connection_reset);
  CHECK(w.thrown);                  // connection_failure, the lease back in its pool (below)
  CHECK_EQ(r.table().in_use(), 0u); // both completions reaped, the slot released
  CHECK_EQ(pool.available(), 4u);
}

namespace {
// Reads once; what it gave, or the code that it threw.
task<void> reads_once(uring::tcp_stream& s, lease into, io::result<std::size_t>& out) {
  try {
    auto got = co_await s.read(std::move(into));
    out = got.status;
  } catch (const vtr::failure& f) {
    out = std::unexpected(f.code());
  }
}
} // namespace

TEST_CASE("uring: a reset that a write heard of first is no end for who reads") {
  for (const io::write_mode mode : {io::write_mode(io::write), io::flush | io::end}) {
    uring::ring r;
    REQUIRE(r.init().has_value());
    fixed_buffer_pool<2048, 4> pool;
    uring::tcp_stream a, b;
    REQUIRE(drive(r, pair_on(r, &a, &b)));
    const int number = a.fd();
    b.abort(); // nothing of it is in the ring: closed, and the reset sent, in the call
    write_result written;
    auto late = pool.try_acquire();
    late.append(100);
    REQUIRE(drive(r, shutdown_write_status(a, std::move(late), &written, mode)));
    CHECK(!written.status && written.status.error() == io::error::connection_reset);
    for (int i = 0; i < 2; ++i) {
      io::result<std::size_t> got;
      REQUIRE(drive(r, reads_once(a, pool.try_acquire(), got)));
      CHECK(!got && got.error() == io::error::connection_reset);
    }
    // The next socket with the number ends as it ends.
    a.close();
    REQUIRE(drive(r, pair_on(r, &a, &b)));
    CHECK(a.fd() == number || b.fd() == number);
    (a.fd() == number ? b : a).shutdown_write();
    io::result<std::size_t> got = 1;
    REQUIRE(drive(r, reads_once(a.fd() == number ? a : b, pool.try_acquire(), got)));
    CHECK(got && *got == 0);
  }
}

TEST_CASE("uring: an abandoned shutdown write is reclaimed after both completions") {
  uring::ring r;
  REQUIRE(r.init().has_value());
  fixed_buffer_pool<2048, 4> pool;
  uring::tcp_stream a, b;
  REQUIRE(drive(r, pair_on(r, &a, &b)));
  {
    write_result w;
    auto l = pool.try_acquire();
    std::memset(l.append(64).data(), 'x', 64);
    auto t = shutdown_write_status(a, std::move(l), &w);
    t.handle().resume(); // submitted, not yet reaped
    CHECK(!w.done);
  } // the coroutine (and its awaiter) is destroyed with the pair in flight
  for (int i = 0; i < 100 && r.table().in_use() != 0; ++i)
    r.wait(uring::monotonic_clock{}.now() + time::milliseconds(10));
  CHECK_EQ(r.table().in_use(), 0u);
  CHECK_EQ(pool.available(), 4u);
  // The peer reads whatever was sent, then EOF if the shutdown ran before the cancel, or
  // nothing more: either way the reader finishes or is still waiting, never corrupted.
  std::size_t got = 0;
  bool eof = false;
  auto rt = read_all(b, pool.try_acquire(), &got, &eof);
  rt.handle().resume();
  for (int i = 0; i < 20 && !rt.handle().done(); ++i)
    r.wait(uring::monotonic_clock{}.now() + time::milliseconds(10));
  CHECK(got == 0u || got == 64u);
  if (rt.handle().done())
    CHECK(eof == (got == 64u));
  b.close();
  for (int i = 0; i < 50 && !rt.handle().done(); ++i)
    r.wait(uring::monotonic_clock{}.now() + time::milliseconds(10));
}

namespace {
task<void> wait_bell(uring::doorbell& d, io::cancel_token t, io::result<std::size_t>* out) {
  auto c = co_await d.wait(t);
  *out = c.status;
}
} // namespace

TEST_CASE("uring: a doorbell rung from another thread wakes the ring's owner") {
  uring::ring r;
  REQUIRE(r.init().has_value());
  auto d = uring::doorbell::open(r);
  REQUIRE(d.has_value());
  // Rung while the owner sleeps in wait(): it wakes.
  io::result<std::size_t> got = std::unexpected(io::error::io_failure);
  std::thread other([&] {
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    d->ring();
  });
  const auto start = uring::monotonic_clock{}.now();
  REQUIRE(drive(r, wait_bell(*d, {}, &got), time::seconds(5)));
  other.join();
  CHECK(got.has_value());
  CHECK((uring::monotonic_clock{}.now() - start) >= time::milliseconds(40));
  // Rung three times before the wait: not lost, and one wait takes them all.
  d->ring();
  d->ring();
  d->ring();
  REQUIRE(drive(r, wait_bell(*d, {}, &got), time::seconds(5)));
  CHECK(got.has_value());
  CHECK_EQ(d->rings(), 3u); // the status is the bytes read; the count is rings()
  // Nothing pending now: a wait is canceled by its token, not completed.
  io::cancel_source src;
  src.request_cancel();
  REQUIRE(drive(r, wait_bell(*d, src.token(), &got), time::seconds(5)));
  CHECK(!got && got.error() == io::error::canceled);
  CHECK_EQ(r.table().in_use(), 0u);
}

TEST_CASE("uring: the whole stream contract passes with zero-copy owned sends") {
  stream_fixture f;
  f.zero_copy = true;
  auto r = io::testing::run_stream_contract(f);
  print(r);
  CHECK(r.ok());
  CHECK_EQ(f.r.table().in_use(), 0u); // every send's notification came, every slot freed
  CHECK_EQ(f.pool.available(), 512u);
  // Each send completed with its notification, not its first CQE: no completion arrived
  // for a slot already done (the lease was not released while the kernel still read it).
  CHECK_EQ(f.r.table().stats().stale_completions, 0u);
  if (f.r.op_supported(IORING_OP_SEND_ZC))
    CHECK(f.r.stats().zero_copy_sends > 0u);
  else
    std::printf("  IORING_OP_SEND_ZC unsupported here: ordinary sends (the fallback)\n");
}

namespace {
// What the kernel was given shows at the peer's socket, over loopback in the same moment.
struct level_fixture : stream_fixture {
  std::uint64_t told(uring::tcp_stream&, uring::tcp_stream& peer) {
    int waiting = 0;
    VTR_ASSERT(::ioctl(peer.fd(), FIONREAD, &waiting) == 0);
    return static_cast<std::uint64_t>(waiting);
  }
};
} // namespace

TEST_CASE("uring: the write levels' contract, but io::more goes with the ring's next poll") {
  static constexpr io::testing::later_case later[] = {{"more_is_held", "0293 step 5"}};
  level_fixture levels;
  const auto result = io::testing::run_write_level_contract(levels, later);
  print(result);
  CHECK(result.ok());
}

namespace {
task<void> owned_send(uring::tcp_stream& s, lease l, bool* done) {
  (void)co_await s.write_owned(std::move(l));
  *done = true;
}
task<void> connect_pair(stream_fixture& f, std::pair<uring::tcp_stream, uring::tcp_stream>* out) {
  *out = co_await f.connect();
}
} // namespace

TEST_CASE("uring: an abandoned zero-copy send is reclaimed after its notification") {
  stream_fixture f;
  f.zero_copy = true;
  std::pair<uring::tcp_stream, uring::tcp_stream> p;
  REQUIRE(f.run(connect_pair(f, &p)));
  {
    bool done = false;
    lease l = f.buffer();
    std::memset(l.append(2000).data(), 'z', 2000);
    auto t = owned_send(p.first, std::move(l), &done);
    t.handle().resume(); // submitted, not reaped
  } // destroyed in flight
  for (int i = 0; i < 100 && f.r.table().in_use() != 0; ++i)
    f.r.wait(uring::monotonic_clock{}.now() + time::milliseconds(10));
  CHECK_EQ(f.r.table().in_use(), 0u);
  CHECK_EQ(f.pool.available(), 512u); // the lease went back once the kernel let go of it
}

namespace {
struct zc_send_state {
  bool done = false;
  io::result<std::size_t> status = std::unexpected(io::error::io_failure);
  bool lease_back = false;
  bool threw = false;
};
task<void> owned_send_until(uring::tcp_stream& s, lease l, io::cancel_token t, zc_send_state* st) {
  try {
    auto c = co_await s.write_owned(std::move(l), t);
    st->status = c.status;
    st->lease_back = !c.buffer.empty();
  } catch (const vtr::failure& e) { // a canceled send must not throw, even when cut short
    st->status = std::unexpected(e.code());
    st->threw = true;
  }
  st->done = true;
}
task<void> read_into(uring::tcp_stream& s, stream_fixture& f, bool* eof) {
  auto c = co_await s.read(f.buffer());
  *eof = !c.status || *c.status == 0;
}
} // namespace

TEST_CASE("uring: a zero-copy send canceled while the peer does not read completes at once") {
  // The peer's window is closed, so the kernel cannot transmit, and the send's
  // notification (the kernel letting go of the buffer) waits for the peer. The caller must
  // not: it gets its result at the send's own completion, and the ring keeps the lease
  // until the notification (phase 7 review).
  stream_fixture f;
  f.zero_copy = true;
  std::pair<uring::tcp_stream, uring::tcp_stream> p;
  REQUIRE(f.run(connect_pair(f, &p)));
  if (!f.r.op_supported(IORING_OP_SEND_ZC))
    SKIP("IORING_OP_SEND_ZC unsupported by this kernel");
  const int small = 4096;
  REQUIRE(::setsockopt(p.first.fd(), SOL_SOCKET, SO_SNDBUF, &small, sizeof small) == 0);
  REQUIRE(::setsockopt(p.second.fd(), SOL_SOCKET, SO_RCVBUF, &small, sizeof small) == 0);
  // Owned sends one after another until one stalls (the windows full).
  zc_send_state st;
  std::optional<io::cancel_source> stop;
  std::optional<task<void>> stalled;
  for (int i = 0; i < 400 && !stalled; ++i) {
    lease l = f.buffer();
    std::memset(l.append(2000).data(), 'z', 2000);
    st = {};
    stop.emplace();
    auto t = owned_send_until(p.first, std::move(l), stop->token(), &st);
    t.handle().resume();
    const auto until = uring::monotonic_clock{}.now() + time::milliseconds(300);
    while (!st.done && uring::monotonic_clock{}.now() < until)
      f.r.wait(until);
    if (!st.done)
      stalled.emplace(std::move(t));
  }
  REQUIRE(stalled.has_value());
  stop->request_cancel();
  const auto until = uring::monotonic_clock{}.now() + time::seconds(2);
  while (!st.done && uring::monotonic_clock{}.now() < until)
    f.r.wait(until);
  CHECK(st.done); // resumed without the peer reading
  CHECK(!st.threw);
  REQUIRE(!st.status.has_value()); // canceled, whether cut short or not: a value
  CHECK(st.status.error() == io::error::canceled);
  CHECK(!st.lease_back); // the kernel may still read it: the ring keeps it
  CHECK(f.r.table().in_use() > 0u);
  CHECK(f.pool.available() < 512u);
  // The peer reads; the data is acknowledged; every notification comes and every lease
  // goes back.
  p.first.close();
  bool eof = false;
  for (int i = 0; i < 2000 && !eof; ++i)
    REQUIRE(f.run(read_into(p.second, f, &eof)));
  for (int i = 0; i < 100 && f.r.table().in_use() != 0; ++i)
    f.r.wait(uring::monotonic_clock{}.now() + time::milliseconds(10));
  CHECK_EQ(f.r.table().in_use(), 0u);
  CHECK_EQ(f.pool.available(), 512u);
}

namespace {
// Listens without reuse_port, through a volatile pointer (tests.md: the throw path).
uring::tcp_listener plain_listen(uring::ring& r, io::ipv4_endpoint ep) {
  return uring::tcp_listener::listen(r, ep, 16);
}
uring::tcp_listener (*volatile plain_listen_ptr)(uring::ring&, io::ipv4_endpoint) = &plain_listen;
} // namespace

TEST_CASE("uring: listeners with reuse_port share a port; without it the second throws "
          "address_in_use") {
  uring::ring r;
  REQUIRE(r.init().has_value());
  uring::tcp_options o;
  o.reuse_port = true;
  auto a = uring::tcp_listener::listen(r, {loopback, 0}, 16, o);
  auto b = uring::tcp_listener::listen(r, a.local_endpoint(), 16, o);
  CHECK_EQ(b.local_endpoint().port(), a.local_endpoint().port());
  bool refused = false;
  try {
    (void)plain_listen_ptr(r, a.local_endpoint());
  } catch (const vtr::state_conflict& e) {
    refused = e.code() == io::error::address_in_use;
  }
  CHECK(refused);
}

TEST_CASE("uring: a persistent submission error panics instead of spinning") {
  // The child's panic message goes to a pipe the parent checks, not to the test's output,
  // where it read as a failure of whatever case had failed before it.
  int out[2];
  REQUIRE(::pipe(out) == 0);
  const ::pid_t pid = ::fork();
  REQUIRE(pid >= 0);
  if (pid == 0) {
    ::close(out[0]);
    ::dup2(out[1], STDERR_FILENO);
    ::alarm(5); // a spin is killed by SIGALRM, not reported as the expected abort
    uring::ring r;
    if (!r.init(8))
      vtr::testing::exit_child(2);
    enter_faults f{-EBADF};
    r.set_enter_hook(&enter_faults::hook, &f);
    (void)queue_stale_nop(r);
    r.flush();
    vtr::testing::exit_child(0);
  }
  ::close(out[1]);
  std::string said;
  char chunk[256];
  for (::ssize_t n; (n = ::read(out[0], chunk, sizeof chunk)) > 0;)
    said.append(chunk, static_cast<std::size_t>(n));
  ::close(out[0]);
  int status = 0;
  REQUIRE(::waitpid(pid, &status, 0) == pid);
  CHECK(WIFSIGNALED(status));
  CHECK_EQ(WIFSIGNALED(status) ? WTERMSIG(status) : 0, SIGABRT);
  CHECK(said.find("io_uring_enter failed: errno 9") != std::string::npos);
}
