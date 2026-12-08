// The async-io contract suites run against the simulated implementations.
#include <vtr/allocators/testing/provider_contract.hpp>
#include <vtr/io/testing/clock_contract.hpp>
#include <vtr/io/testing/datagram_contract.hpp>
#include <vtr/io/testing/packet_contract.hpp>
#include <vtr/io/testing/stream_contract.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/random/testing/entropy_contract.hpp>
#include <vtr/sim/devices.hpp>
#include <vtr/sim/memory.hpp>
#include <vtr/testing/testing.hpp>

#include <cstdio>

using namespace vtr;

namespace {

void print(const io::testing::report& r) {
  if (!r.ok())
    std::fprintf(stderr, "  contract case '%s' failed: %s (line %d)\n",
                 r.suite_case ? r.suite_case : "?", r.expr, r.line);
}

struct stream_fixture {
  using stream_type = sim::stream;
  explicit stream_fixture(std::uint64_t seed, sim::stream_config c) : w(seed), b(w), cfg(c) {}
  sim::world w;
  sim::io_backend b;
  fixed_buffer_pool<2048, 512> pool;
  sim::stream_config cfg;
  task<std::pair<sim::stream, sim::stream>> connect() { co_return sim::make_stream_pair(b, cfg); }
  lease buffer() {
    auto l = pool.try_acquire();
    VTR_ASSERT(!l.empty());
    return l;
  }
  bool run(task<void> t) { return w.run(std::move(t)); }
};

struct datagram_fixture {
  using socket_type = sim::datagram_socket;
  datagram_fixture() : w(3), b(w), net(b) {}
  sim::world w;
  sim::io_backend b;
  sim::datagram_network net;
  fixed_buffer_pool<2048, 64> pool;
  task<std::pair<sim::datagram_socket, sim::datagram_socket>> open_pair() {
    auto a = sim::datagram_socket::bind(net, {io::ipv4_address::from_octets(10, 0, 0, 1), 0});
    auto c = sim::datagram_socket::bind(net, {io::ipv4_address::from_octets(10, 0, 0, 2), 0});
    co_return std::pair{std::move(*a), std::move(*c)};
  }
  lease buffer() { return pool.try_acquire(); }
  bool run(task<void> t) { return w.run(std::move(t)); }
};

struct packet_fixture {
  using device_type = sim::packet_port;
  packet_fixture()
      : w(4), b(w), seg(b), dev(seg, {{0x02, 0, 0, 0, 0, 1}}), peer(seg, {{0x02, 0, 0, 0, 0, 2}}) {}
  sim::world w;
  sim::io_backend b;
  sim::ethernet_segment seg;
  sim::packet_port dev;
  sim::packet_port peer;
  fixed_buffer_pool<2048, 64> pool;
  sim::packet_port& device() { return dev; }
  task<void> inject(std::span<const std::byte> frame) {
    auto l = pool.try_acquire();
    std::memcpy(l.append(static_cast<std::uint32_t>(frame.size())).data(), frame.data(),
                frame.size());
    (void)peer.try_transmit(std::move(l));
    co_return;
  }
  task<std::size_t> capture(std::span<std::byte> out) {
    auto c = co_await peer.receive(pool.try_acquire());
    std::size_t n = c.status ? *c.status : 0;
    std::memcpy(out.data(), c.buffer.bytes().data(), n);
    co_return n;
  }
  lease buffer() { return pool.try_acquire(); }
  bool run(task<void> t) { return w.run(std::move(t)); }
};

} // namespace

namespace {
// One stream contract case on a fresh fixture over an ideal link.
bool stream_case(const char* name) {
  stream_fixture f(1, {});
  auto r = io::testing::run_stream_case(f, name);
  print(r);
  return r.ok();
}
bool datagram_case(const char* name) {
  datagram_fixture f;
  auto r = io::testing::run_datagram_case(f, name);
  print(r);
  return r.ok();
}
} // namespace

// The stream contract over an ideal link, one test case per contract case.
TEST_CASE("sim: stream contract: written bytes arrive intact") { CHECK(stream_case("transfer")); }
TEST_CASE("sim: stream contract: a bulk transfer arrives complete and in order") {
  CHECK(stream_case("bulk"));
}
TEST_CASE("sim: stream contract: both directions at once") { CHECK(stream_case("full_duplex")); }
TEST_CASE("sim: stream contract: sends of owned buffers arrive in order") {
  CHECK(stream_case("owned_sends"));
}
TEST_CASE("sim: stream contract: a half close gives EOF; the other direction goes on") {
  CHECK(stream_case("eof_and_half_close"));
}
TEST_CASE("sim: stream contract: a canceled read returns its buffer; the stream goes on") {
  CHECK(stream_case("cancel_pending_read"));
}
TEST_CASE("sim: stream contract: a read with a canceled token completes canceled") {
  CHECK(stream_case("precanceled"));
}
TEST_CASE("sim: stream contract: the peer's close gives EOF or a reset") {
  CHECK(stream_case("peer_close_gives_eof"));
}
TEST_CASE("sim: stream contract: an unknown case name is reported, not passed") {
  stream_fixture f(1, {});
  CHECK(!io::testing::run_stream_case(f, "no such case").ok());
}

TEST_CASE("sim: stream contract, chunked deliveries and partial writes") {
  for (std::uint64_t seed = 1; seed <= 5; ++seed) {
    stream_fixture f(seed, {vtr::time::microseconds(300), 700, 0.3});
    auto r = io::testing::run_stream_contract(f);
    print(r);
    CHECK(r.ok());
  }
}

// The datagram contract, one test case per contract case.
TEST_CASE("sim: datagram contract: a datagram and its reply to the reported source") {
  CHECK(datagram_case("roundtrip"));
}
TEST_CASE("sim: datagram contract: message boundaries are kept") {
  CHECK(datagram_case("boundaries"));
}
TEST_CASE("sim: datagram contract: a datagram larger than the buffer is truncated, and says so") {
  CHECK(datagram_case("truncation"));
}
TEST_CASE("sim: datagram contract: a canceled receive returns its buffer") {
  CHECK(datagram_case("cancel_receive"));
}
TEST_CASE("sim: datagram contract: an unknown case name is reported, not passed") {
  datagram_fixture f;
  CHECK(!io::testing::run_datagram_case(f, "no such case").ok());
}

// The packet contract, one test case per contract case.
TEST_CASE("sim: packet contract: a unicast address and an MTU of at least 1500") {
  packet_fixture f;
  auto r = io::testing::run_packet_case(f, "identity");
  print(r);
  CHECK(r.ok());
}
TEST_CASE("sim: packet contract: transmitted frames reach the link unchanged") {
  packet_fixture f;
  auto r = io::testing::run_packet_case(f, "transmit");
  print(r);
  CHECK(r.ok());
}
TEST_CASE("sim: packet contract: frames from the link are received unchanged") {
  packet_fixture f;
  auto r = io::testing::run_packet_case(f, "receive");
  print(r);
  CHECK(r.ok());
}
TEST_CASE("sim: packet contract: a canceled receive returns its buffer; receiving goes on") {
  packet_fixture f;
  auto r = io::testing::run_packet_case(f, "cancel_receive");
  print(r);
  CHECK(r.ok());
}
TEST_CASE("sim: packet contract: an unknown case name is reported, not passed") {
  packet_fixture f;
  CHECK(!io::testing::run_packet_case(f, "no such case").ok());
}

TEST_CASE("sim: virtual clock contract") {
  sim::world w;
  sim::virtual_clock c(w);
  const char* r = io::testing::clock_contract(c, [&](vtr::time::duration d) {
    w.after(d, [] {});
    w.wait(vtr::time::instant::max());
  });
  CHECK(r == nullptr);
}

TEST_CASE("sim: faulty provider passes the contract and injects failures") {
  alignas(4096) static std::byte mem[64 * 1024];
  alloc::span_provider inner(mem);
  sim::rng rng(5);
  sim::faulty_provider<alloc::span_provider> p(inner, rng);
  auto r = alloc::testing::provider_contract(p);
  CHECK(r.failure == nullptr);
  p.fail_after = 0;
  CHECK(!p.allocate(64, 8).has_value());
  CHECK_EQ(p.injected_failures(), 1u);
}

TEST_CASE("sim: entropy contract and replay") {
  sim::entropy a(11), b(11);
  CHECK(vtr::random::testing::entropy_contract(a) == nullptr);
  CHECK(vtr::random::testing::entropy_contract(b) == nullptr);
  std::byte x[16], y[16];
  CHECK(a.fill(x) && b.fill(y));
  CHECK(std::memcmp(x, y, sizeof x) == 0);
}
