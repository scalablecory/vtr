// io_uring backend against the async-io contract suites, over loopback. Driven by a plain
// loop (no executor), which also demonstrates that uring does not need the executor.
#include <vtr/coro/detached.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/io/testing/clock_contract.hpp>
#include <vtr/io/testing/datagram_contract.hpp>
#include <vtr/io/testing/stream_contract.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/uring/net.hpp>

#include <cerrno>
#include <cstdio>
#include <ctime>
#include <utility>

using namespace vtr;

namespace {

void print(const io::testing::report& r) {
  if (!r.ok())
    std::fprintf(stderr, "  contract case '%s' failed: %s (line %d)\n", r.suite_case, r.expr,
                 r.line);
}

// Runs `t` to completion with nothing but the ring.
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
    VTR_ASSERT(l.has_value());
    uring::tcp_stream a, b;
    co_await when_all(do_accept(*l, &b), do_connect(r, l->local_endpoint(), &a));
    co_return std::pair{std::move(a), std::move(b)};
  }
  lease buffer() {
    auto l = pool.try_acquire();
    VTR_ASSERT(!l.empty());
    return l;
  }
  bool run(task<void> t) { return drive(r, std::move(t)); }
};

struct datagram_fixture {
  using socket_type = uring::udp_socket;
  uring::ring r;
  fixed_buffer_pool<2048, 64> pool;
  datagram_fixture() { VTR_ASSERT(r.init().has_value()); }
  task<std::pair<uring::udp_socket, uring::udp_socket>> open_pair() {
    auto a = uring::udp_socket::bind(r, {loopback, 0});
    auto b = uring::udp_socket::bind(r, {loopback, 0});
    VTR_ASSERT(a && b);
    co_return std::pair{std::move(*a), std::move(*b)};
  }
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

TEST_CASE("uring: TCP passes the stream contract") {
  stream_fixture f;
  auto r = io::testing::run_stream_contract(f);
  print(r);
  CHECK(r.ok());
  CHECK_EQ(f.r.table().in_use(), 0u);
}

TEST_CASE("uring: UDP passes the datagram contract") {
  datagram_fixture f;
  auto r = io::testing::run_datagram_contract(f);
  print(r);
  CHECK(r.ok());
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
  REQUIRE(s.has_value());
  {
    auto t = read_forever(*s, pool.try_acquire());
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
