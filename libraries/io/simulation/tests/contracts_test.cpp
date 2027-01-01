// The async-io contract suites run against the simulated implementations.
#include <vtr/allocators/testing/provider_contract.hpp>
#include <vtr/io/testing/clock_contract.hpp>
#include <vtr/io/testing/datagram_contract.hpp>
#include <vtr/io/testing/packet_contract.hpp>
#include <vtr/io/testing/stream_contract.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/random/testing/entropy_contract.hpp>
#include <vtr/sim/devices.hpp>
#include <vtr/sim/memory.hpp>
#include <vtr/testing/testing.hpp>

#include <array>
#include <bit>
#include <coroutine>
#include <cstdio>
#include <cstring>
#include <string_view>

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
  std::size_t buffers_free() const noexcept { return pool.available(); }
  bool run(task<void> t) { return w.run(std::move(t)); }
};

struct datagram_fixture {
  using socket_type = sim::datagram_socket;
  datagram_fixture() : w(3), b(w), net(b, {.refuse_unbound = true}) {}
  sim::world w;
  sim::io_backend b;
  sim::datagram_network net;
  fixed_buffer_pool<2048, 64> pool;
  task<std::pair<sim::datagram_socket, sim::datagram_socket>> open_pair() {
    auto a = sim::datagram_socket::bind(net, {io::ipv4_address::from_octets(10, 0, 0, 1), 0});
    auto c = sim::datagram_socket::bind(net, {io::ipv4_address::from_octets(10, 0, 0, 2), 0});
    co_return std::pair{std::move(a), std::move(c)};
  }
  // The pair, the first having sent to a port nobody is bound to (refuse_unbound).
  task<std::pair<sim::datagram_socket, sim::datagram_socket>> refused_pair() {
    auto pair = co_await open_pair();
    auto out = buffer();
    out.append(1);
    auto sent = co_await pair.first.send_to(std::move(out),
                                            {io::ipv4_address::from_octets(10, 0, 0, 9), 9});
    VTR_ASSERT(sent.status.has_value());
    co_return pair;
  }
  sim::datagram_socket bind_same(const sim::datagram_socket& s) {
    return sim::datagram_socket::bind(net, s.local_endpoint());
  }
  lease buffer() { return pool.try_acquire(); }
  std::size_t buffers_free() const noexcept { return pool.available(); }
  bool run(task<void> t) { return w.run(std::move(t)); }
};

// A second address family (decision 0026): IPv4-mapped IPv6 endpoints (::ffff:a.b.c.d,
// RFC 4291 2.5.5.2), carried over the simulator's IPv4 sockets by an adapter. The datagram
// contract takes the endpoint type from the socket, so it runs unchanged over this; it
// also runs over netstack's udp6_socket (netstack_ipv6_test, "UDP datagram contract").
struct mapped_address {
  std::array<std::uint8_t, 16> bytes{};
  auto operator<=>(const mapped_address&) const = default;
};
class mapped_endpoint {
public:
  using address_type = mapped_address;
  static constexpr std::size_t text_max = 30; // "[::ffff:255.255.255.255]:65535"
  mapped_endpoint() = default;
  explicit mapped_endpoint(io::ipv4_endpoint v4) : port_(v4.port()) {
    a_.bytes[10] = a_.bytes[11] = 0xff;
    for (int i = 0; i < 4; ++i)
      a_.bytes[12 + i] = v4.address().octet(i);
  }
  [[nodiscard]] mapped_address address() const { return a_; }
  [[nodiscard]] std::uint16_t port() const { return port_; }
  [[nodiscard]] io::ipv4_endpoint v4() const {
    return {io::ipv4_address::from_octets(a_.bytes[12], a_.bytes[13], a_.bytes[14], a_.bytes[15]),
            port_};
  }
  auto operator<=>(const mapped_endpoint&) const = default;

private:
  mapped_address a_;
  std::uint16_t port_ = 0;
};
std::size_t format(const mapped_endpoint& e, char* out) {
  char v4[io::ipv4_endpoint::text_max];
  const std::size_t n = io::format(e.v4(), v4);
  std::memcpy(out, "[::ffff:", 8);
  const std::size_t colon = std::string_view(v4, n).find(':');
  std::memcpy(out + 8, v4, colon);
  out[8 + colon] = ']';
  std::memcpy(out + 9 + colon, v4 + colon, n - colon);
  return n + 9;
}
static_assert(io::endpoint<mapped_endpoint>);
static_assert(!std::same_as<mapped_endpoint, io::ipv4_endpoint>);

template <class Inner>
struct mapped_receive {
  Inner inner;
  bool await_ready() { return inner.await_ready(); }
  decltype(auto) await_suspend(std::coroutine_handle<> h) { return inner.await_suspend(h); }
  io::completion<io::datagram_info<mapped_endpoint>> await_resume() {
    auto c = inner.await_resume();
    if (!c.status)
      return {std::unexpected(c.status.error()), std::move(c.buffer)};
    io::datagram_info<mapped_endpoint> info;
    info.size = c.status->size;
    info.source = mapped_endpoint(c.status->source);
    info.destination = mapped_endpoint(io::ipv4_endpoint{c.status->destination, 0}).address();
    info.truncated = c.status->truncated;
    return {info, std::move(c.buffer)};
  }
};

struct mapped_socket {
  using endpoint_type = mapped_endpoint;
  sim::datagram_socket s;
  auto receive_from(lease l, io::cancel_token t = {}) {
    return mapped_receive<decltype(s.receive_from(std::move(l), t))>{
        s.receive_from(std::move(l), t)};
  }
  auto send_to(lease l, mapped_endpoint to, io::cancel_token t = {}) {
    return s.send_to(std::move(l), to.v4(), t);
  }
  [[nodiscard]] mapped_endpoint local_endpoint() const {
    return mapped_endpoint(s.local_endpoint());
  }
  void close() noexcept { s.close(); }
};
static_assert(io::datagram_socket<mapped_socket>);

struct mapped_datagram_fixture {
  using socket_type = mapped_socket;
  datagram_fixture inner;
  task<std::pair<mapped_socket, mapped_socket>> open_pair() {
    auto [a, b] = co_await inner.open_pair();
    co_return std::pair{mapped_socket{std::move(a)}, mapped_socket{std::move(b)}};
  }
  mapped_socket bind_same(const mapped_socket& s) { return mapped_socket{inner.bind_same(s.s)}; }
  task<std::pair<mapped_socket, mapped_socket>> refused_pair() {
    auto [a, b] = co_await inner.refused_pair();
    co_return std::pair{mapped_socket{std::move(a)}, mapped_socket{std::move(b)}};
  }
  lease buffer() { return inner.buffer(); }
  std::size_t buffers_free() const noexcept { return inner.buffers_free(); }
  bool run(task<void> t) { return inner.run(std::move(t)); }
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
  std::size_t buffers_free() const noexcept { return pool.available(); }
  void fail_device() noexcept { dev.fail(); }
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

TEST_CASE("sim: datagram contract over a second address family (mapped IPv6 endpoints)") {
  mapped_datagram_fixture f;
  const auto r = io::testing::run_datagram_contract(f);
  print(r);
  CHECK(r.ok());
}

TEST_CASE("sim: a mapped endpoint formats as [::ffff:a.b.c.d]:port") {
  const mapped_endpoint e({io::ipv4_address::from_octets(10, 0, 0, 2), 5353});
  char out[mapped_endpoint::text_max];
  const std::size_t n = format(e, out);
  CHECK(std::string_view(out, n) == "[::ffff:10.0.0.2]:5353");
}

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
TEST_CASE("sim: stream contract: flush, and a write that shuts down after its data") {
  CHECK(stream_case("write_modes"));
}
TEST_CASE("sim: stream contract: a shutdown write with no data gives EOF") {
  CHECK(stream_case("shutdown_alone"));
}
TEST_CASE("sim: stream contract: an owned write that shuts down gives up its lease") {
  CHECK(stream_case("owned_shutdown"));
}
TEST_CASE("sim: stream contract: gather writes of copied and borrowed ranges arrive in order") {
  CHECK(stream_case("gather_sends"));
}
TEST_CASE("sim: stream contract: gathers ending in a shutdown deliver every byte, then EOF") {
  CHECK(stream_case("gather_shutdown"));
}
TEST_CASE("sim: stream contract: an empty gather with a shutdown still shuts down") {
  CHECK(stream_case("gather_shutdown_empty"));
}
TEST_CASE("sim: stream contract: gathers through a stream without write_gather") {
  CHECK(stream_case("gather_sends_plain"));
  CHECK(stream_case("gather_shutdown_plain"));
}
TEST_CASE("sim: stream contract: an abort gives the peer a reset, not EOF") {
  CHECK(stream_case("abort_resets_peer"));
  CHECK(stream_case("abort_before_read"));
}
TEST_CASE("sim: stream contract: a closed end's reads, writes and shutdown throw state_conflict") {
  CHECK(stream_case("closed_end_throws"));
}
TEST_CASE("sim: stream contract: a read into a full lease and a write after shutdown throw") {
  CHECK(stream_case("misuse_throws"));
}
TEST_CASE("sim: stream contract: a write whose token was requested before it sends nothing") {
  CHECK(stream_case("precanceled_write"));
}
TEST_CASE("sim: stream contract: a read waits through many writes of its own end") {
  CHECK(stream_case("read_through_writes"));
}

namespace {
// sim::stream with a fault: a read that waits ends as canceled, which nobody asked for, once
// its own end has begun more than `patience` writes beside it.
struct impatient_stream {
  sim::stream inner;
  unsigned patience = 0;
  unsigned beside = 0;                  // writes begun since the waiting read began
  io::cancel_source* waiting = nullptr; // the waiting read's; null: none waits

  struct reading {
    impatient_stream* owner;
    io::linked_cancel_source either;
    decltype(std::declval<sim::stream&>().read(lease{}, io::cancel_token{})) inner;
    reading(impatient_stream& from, lease into, io::cancel_token stop)
        : owner(&from), either(stop), inner(from.inner.read(std::move(into), either.token())) {
      from.beside = 0;
      from.waiting = &either.source();
    }
    reading(const reading&) = delete;
    ~reading() { owner->waiting = nullptr; }
    bool await_ready() { return inner.await_ready(); }
    decltype(auto) await_suspend(std::coroutine_handle<> h) { return inner.await_suspend(h); }
    io::completion<std::size_t> await_resume() { return inner.await_resume(); }
  };
  reading read(lease into, io::cancel_token stop = {}) { return {*this, std::move(into), stop}; }
  auto write(lease from, io::cancel_token stop = {}, io::write_mode mode = io::write) {
    if (waiting != nullptr && ++beside > patience)
      waiting->request_cancel();
    return inner.write(std::move(from), stop, mode);
  }
  void shutdown_write() { inner.shutdown_write(); }
  void close() noexcept { inner.close(); }
  void abort() noexcept { inner.abort(); }
};
struct impatient_fixture : stream_fixture {
  using stream_type = impatient_stream;
  explicit impatient_fixture(unsigned writes) : stream_fixture(1, {}), patience(writes) {}
  unsigned patience;
  task<std::pair<impatient_stream, impatient_stream>> connect() {
    auto [a, c] = sim::make_stream_pair(b, cfg);
    co_return std::pair{impatient_stream{std::move(a), patience},
                        impatient_stream{std::move(c), patience}};
  }
};
bool patient_enough(const char* name, unsigned writes) {
  impatient_fixture f(writes);
  return io::testing::run_stream_case(f, name).ok();
}
} // namespace

TEST_CASE("sim: stream contract: a read that many writes of its own end stop is found") {
  CHECK(!patient_enough("read_through_writes", 0));
  CHECK(!patient_enough("read_through_writes", 95));
  CHECK(patient_enough("read_through_writes", 96)); // the adapter itself is no fault
  // No other case has a read that waits so long: they don't see the fault.
  for (const char* name : io::testing::stream_case_names)
    if (std::string_view(name) != "read_through_writes")
      CHECK(patient_enough(name, 95));
}

namespace {
// Reads `s` until EOF or a thrown failure: the bytes, and how it ended.
task<void> read_to_end(sim::stream& s, buffer_pool& pool, std::size_t* bytes, bool* eof,
                       io::error* err) {
  for (;;) {
    io::completion<std::size_t> c{std::unexpected(io::error::io_failure), {}};
    try {
      c = co_await s.read(pool.try_acquire());
    } catch (const vtr::connection_failure& e) {
      *err = e.code();
      co_return;
    }
    if (!c.status) {
      *err = c.status.error();
      co_return;
    }
    if (*c.status == 0) {
      *eof = true;
      co_return;
    }
    *bytes += *c.status;
  }
}
task<void> write_one(sim::stream& s, lease data) {
  (void)co_await io::write_all(s, std::move(data));
}
} // namespace

// The abort case the contract cannot order: the reset has arrived before the peer reads,
// so the peer's reads start after it (the inline path), and still get the data first; the
// reset is thrown (connection_failure), never a value.
TEST_CASE("sim: an abort gives the peer a reset, not EOF, read after it arrived") {
  sim::world w;
  sim::io_backend b(w);
  fixed_buffer_pool<2048, 8> pool;
  auto [a, peer] = sim::make_stream_pair(b);
  auto out = pool.try_acquire();
  std::memcpy(out.append(4).data(), "data", 4);
  REQUIRE(w.run(write_one(a, std::move(out))));
  a.abort();
  w.wait(w.now() + time::milliseconds(10)); // the data and the reset arrive
  std::size_t bytes = 0;
  bool eof = false;
  io::error err{};
  REQUIRE(w.run(read_to_end(peer, pool, &bytes, &eof, &err)));
  CHECK_EQ(bytes, 4u);
  CHECK(!eof);
  CHECK(err == io::error::connection_reset);
}
namespace {
task<void> each_mode(stream_fixture& f, sim::stream& s, bool& done) {
  auto three = f.buffer();
  three.append(3);
  (void)co_await s.write(std::move(three), {}, io::flush);
  (void)co_await s.write(f.buffer(), {}, io::write);
  (void)co_await s.write(f.buffer(), {}, io::flush | io::end);
  done = true;
}
} // namespace

TEST_CASE("sim: the stream records each write's mode") {
  stream_fixture f(1, {});
  auto [a, b] = sim::make_stream_pair(f.b, {});
  bool done = false;
  CHECK(f.run(each_mode(f, a, done)));
  CHECK(done);
  const auto counts = a.write_modes();
  CHECK_EQ(counts.flush, 1u);
  CHECK_EQ(counts.write, 1u);
  CHECK_EQ(counts.ended, 1u);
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
TEST_CASE("sim: datagram contract: binding a bound endpoint throws state_conflict") {
  CHECK(datagram_case("bind_in_use"));
}
TEST_CASE("sim: datagram contract: a closed socket's receives and sends throw state_conflict") {
  CHECK(datagram_case("closed_socket_throws"));
}
TEST_CASE("sim: datagram contract: a port unreachable is a value on the next receive, once") {
  CHECK(datagram_case("icmp_error_is_value"));
}
TEST_CASE("sim: datagram contract: what waits is handed out at once, in its order") {
  CHECK(datagram_case("waiting_at_once"));
}

namespace {
// Sends one datagram to a port nobody is bound to, then receives with a token canceled
// after a millisecond: what that receive completed with.
task<void> send_to_nobody(sim::world& w, sim::datagram_socket& s, fixed_buffer_pool<2048, 64>& pool,
                          io::error* out) {
  auto datagram = pool.try_acquire();
  datagram.append(1);
  (void)co_await s.send_to(std::move(datagram), {io::ipv4_address::from_octets(10, 0, 0, 9), 9});
  io::cancel_source stop;
  w.after(time::milliseconds(1), [&stop] { stop.request_cancel(); });
  auto got = co_await s.receive_from(pool.try_acquire(), stop.token());
  *out = got.status ? io::error{} : got.status.error();
}
} // namespace

TEST_CASE("sim: without refuse_unbound a datagram to nobody is dropped silently") {
  sim::world w(3);
  sim::io_backend b(w);
  sim::datagram_network net(b);
  fixed_buffer_pool<2048, 64> pool;
  auto s = sim::datagram_socket::bind(net, {io::ipv4_address::from_octets(10, 0, 0, 1), 0});
  io::error seen{};
  REQUIRE(w.run(send_to_nobody(w, s, pool, &seen)));
  CHECK(seen == io::error::canceled);
}

namespace {
task<void> send_only(sim::datagram_socket& s, fixed_buffer_pool<2048, 64>& pool) {
  auto datagram = pool.try_acquire();
  datagram.append(1);
  (void)co_await s.send_to(std::move(datagram), {io::ipv4_address::from_octets(10, 0, 0, 9), 9});
}
// One receive, canceled after 1 ms: its code (none for a datagram).
task<void> receive_code(sim::world& w, sim::datagram_socket& s, fixed_buffer_pool<2048, 64>& pool,
                        io::error* out) {
  io::cancel_source stop;
  w.after(time::milliseconds(1), [&stop] { stop.request_cancel(); });
  auto got = co_await s.receive_from(pool.try_acquire(), stop.token());
  *out = got.status ? io::error{} : got.status.error();
}
} // namespace

TEST_CASE("sim: a port unreachable that arrived before the receive is its value, once") {
  sim::world w(3);
  sim::io_backend b(w);
  sim::datagram_network net(b, {.refuse_unbound = true});
  fixed_buffer_pool<2048, 64> pool;
  auto s = sim::datagram_socket::bind(net, {io::ipv4_address::from_octets(10, 0, 0, 1), 0});
  REQUIRE(w.run(send_only(s, pool)));
  for (int i = 0; i < 8 && w.pending_events() > 0; ++i) // the refusal, with nobody receiving
    w.wait(w.now() + time::milliseconds(5));
  REQUIRE(w.pending_events() == 0u);
  io::error first{}, second{};
  REQUIRE(w.run(receive_code(w, s, pool, &first)));
  REQUIRE(w.run(receive_code(w, s, pool, &second)));
  CHECK(first == io::error::connection_refused);
  CHECK(second == io::error::canceled);
  CHECK_EQ(pool.available(), 64u);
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
TEST_CASE("sim: packet contract: an abandoned receive gives its buffer back; receiving goes on") {
  packet_fixture f;
  auto r = io::testing::run_packet_case(f, "abandoned_receive");
  print(r);
  CHECK(r.ok());
}
TEST_CASE("sim: packet contract: a frame the port cannot carry throws invalid_argument") {
  packet_fixture f;
  auto r = io::testing::run_packet_case(f, "transmit_refuses");
  print(r);
  CHECK(r.ok());
}
TEST_CASE("sim: packet contract: an 802.1Q-tagged frame of the MTU is carried whole") {
  packet_fixture f;
  auto r = io::testing::run_packet_case(f, "tagged_frame");
  print(r);
  CHECK(r.ok());
}
TEST_CASE("sim: packet contract: a port takes as many frames as it says it has room for") {
  for (const std::uint32_t places : {3u, 1000u}) {
    packet_fixture f;
    f.seg.config().tx_queue = places;
    auto r = io::testing::run_packet_case(f, "room_is_kept");
    print(r);
    CHECK(r.ok());
  }
}
TEST_CASE("sim: packet contract: a failed port's receives and transmits throw io_failure") {
  packet_fixture f;
  auto r = io::testing::run_packet_case(f, "failed_device_throws");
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

TEST_CASE("sim: a clock that moves at each reading never shows one time twice, nor goes back") {
  sim::world w;
  sim::virtual_clock c(w);
  const auto start = c.now();
  CHECK(c.now() == start); // it stands still unless asked to move
  CHECK_EQ(c.readings(), 2u);
  c.move_at_each_reading(vtr::time::microseconds(1));
  auto last = c.now();
  for (int i = 0; i < 5; ++i) {
    const auto next = c.now();
    CHECK_EQ(next.ns - last.ns, 1000);
    last = next;
  }
  CHECK_EQ(c.readings(), 8u);
  // The world's time passes on it whole, and it does not go back when the steps end.
  w.after(vtr::time::microseconds(2), [] {});
  w.wait(vtr::time::instant::max());
  CHECK_EQ((c.now() - last).ns, 3000);
  c.move_at_each_reading({});
  CHECK_EQ((c.now() - last).ns, 3000);
  CHECK_EQ((c.now() - w.now()).ns, 7000);
  // It passes the contract too.
  c.move_at_each_reading(vtr::time::nanoseconds(1));
  CHECK(io::testing::clock_contract(c, [&](vtr::time::duration d) {
          w.after(d, [] {});
          w.wait(vtr::time::instant::max());
        }) == nullptr);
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

namespace {
// A faulty_provider over 8 MiB mapped in 4 KiB and 2 MiB pages.
struct huge_fixture {
  static constexpr std::size_t bytes = 4 * alloc::huge_page_2m;
  static constexpr std::align_val_t align{2 * alloc::huge_page_2m};
  using mapped =
      alloc::mapped_provider<alloc::span_provider, alloc::page_size_set{4096, alloc::huge_page_2m}>;

  huge_fixture() : memory(static_cast<std::byte*>(::operator new(bytes, align))) {}
  ~huge_fixture() { ::operator delete(memory, align); }
  huge_fixture(const huge_fixture&) = delete;
  huge_fixture& operator=(const huge_fixture&) = delete;

  std::byte* memory;
  alloc::span_provider span{std::span<std::byte>(memory, bytes)};
  mapped inner{span};
  sim::rng rng{5};
  sim::faulty_provider<mapped> faulty{inner, rng};
};
} // namespace

TEST_CASE("sim: faulty provider passes the paging contract, huge requests granted or refused") {
  huge_fixture f;
  auto granted = alloc::testing::paging_contract(f.faulty, alloc::huge_page_2m);
  if (granted.failure)
    vtr::testing::write(granted.failure);
  CHECK(granted.failure == nullptr);
  CHECK_EQ(f.faulty.huge_refusals(), 0u);
  CHECK(f.faulty.decommits() > 0);
  f.faulty.huge_refusal_probability = 1.0;
  f.faulty.refuse_decommit = true;
  auto refused = alloc::testing::paging_contract(f.faulty, alloc::huge_page_2m);
  if (refused.failure)
    vtr::testing::write(refused.failure);
  CHECK(refused.failure == nullptr);
  CHECK(f.faulty.huge_refusals() > 0);
  CHECK_EQ(f.faulty.injected_failures(), 0u);
  CHECK_EQ(f.span.used(), 0u);
}

TEST_CASE("sim: faulty provider refuses huge pages but not the memory, then the memory") {
  huge_fixture f;
  CHECK(!alloc::paging_provider<sim::faulty_provider<alloc::span_provider>>);
  f.faulty.huge_refusal_probability = 1.0;
  auto run = f.faulty.allocate_huge(alloc::huge_page_2m, 4096, alloc::huge_page_2m);
  REQUIRE(run.has_value());
  CHECK_EQ(run->page_bytes, 4096u);
  CHECK_EQ(reinterpret_cast<std::uintptr_t>(run->memory.data()) % alloc::huge_page_2m, 0u);
  CHECK_EQ(f.faulty.huge_refusals(), 1u);
  f.faulty.deallocate(run->memory, 4096);
  f.faulty.huge_refusal_probability = 0.0;
  run = f.faulty.allocate_huge(alloc::huge_page_2m, 4096, alloc::huge_page_2m);
  REQUIRE(run.has_value());
  CHECK_EQ(run->page_bytes, alloc::huge_page_2m);
  f.faulty.deallocate(run->memory, 4096);
  // Two granted: both kinds counted toward fail_after, and both refused past it.
  f.faulty.fail_after = 2;
  run = f.faulty.allocate_huge(alloc::huge_page_2m, 4096, alloc::huge_page_2m);
  REQUIRE(!run.has_value());
  CHECK(run.error() == alloc::alloc_error::out_of_memory);
  f.faulty.huge_refusal_probability = 1.0;
  run = f.faulty.allocate_huge(alloc::huge_page_2m, 4096, alloc::huge_page_2m);
  REQUIRE(!run.has_value());
  CHECK(run.error() == alloc::alloc_error::out_of_memory);
  CHECK_EQ(f.faulty.injected_failures(), 2u);
  CHECK_EQ(f.span.used(), 0u);
}

TEST_CASE("sim: faulty provider counts a decommit and keeps the pages when told to") {
  alignas(4096) static std::byte mem[4 * 4096];
  // A provider that always gives the pages back, so a false is the schedule's.
  struct releasing : alloc::span_provider {
    using span_provider::span_provider;
    [[nodiscard]] alloc::page_size_set page_sizes() const noexcept { return {4096}; }
    std::expected<alloc::backed_run, alloc::alloc_error> allocate_huge(std::size_t, std::size_t,
                                                                       std::size_t) noexcept {
      return std::unexpected(alloc::alloc_error::out_of_memory);
    }
    bool decommit(std::span<std::byte>) noexcept { return true; }
  };
  releasing inner{std::span<std::byte>(mem)};
  sim::rng rng(5);
  sim::faulty_provider<releasing> p(inner, rng);
  auto run = p.allocate(2 * 4096, 4096);
  REQUIRE(run.has_value());
  CHECK(p.decommit(*run));
  p.refuse_decommit = true;
  CHECK(!p.decommit(*run));
  CHECK_EQ(p.decommits(), 2u);
  p.deallocate(*run, 4096);
}

TEST_CASE("sim: faulty allocator refuses after a count, then recovers") {
  sim::faulty_allocator<> pages(1);
  void* a = pages.allocate(4096, 4096);
  void* b = pages.allocate(4096, 4096);
  REQUIRE(a != nullptr);
  REQUIRE(b != nullptr);
  pages.fail_after = 2;
  CHECK(pages.allocate(4096, 4096) == nullptr);
  CHECK(pages.allocate(4096, 4096) == nullptr);
  CHECK_EQ(pages.refusals(), 2u);
  CHECK_EQ(pages.runs_held(), 2u);
  pages.recover();
  void* c = pages.allocate(8192, 4096);
  REQUIRE(c != nullptr);
  CHECK_EQ(pages.pages_held(), 4u);
  pages.fail_after = 2; // counted from the recovery: one run (c) granted already
  void* d = pages.allocate(4096, 4096);
  CHECK(d != nullptr);
  CHECK(pages.allocate(4096, 4096) == nullptr);
  pages.deallocate(d, 4096, 4096);
  pages.deallocate(a, 4096, 4096);
  pages.deallocate(b, 4096, 4096);
  pages.deallocate(c, 8192, 4096);
  CHECK_EQ(pages.runs_held(), 0u);
  CHECK_EQ(pages.pages_held(), 0u);
  CHECK_EQ(pages.refusals(), 3u);
}

TEST_CASE("sim: faulty allocator holds at most its page limit, freeing room as runs return") {
  sim::faulty_allocator<> pages(1);
  pages.page_limit = 3;
  void* a = pages.allocate(8192, 4096); // 2 pages
  REQUIRE(a != nullptr);
  CHECK(pages.allocate(8192, 4096) == nullptr); // 4 > 3
  void* b = pages.allocate(100, 16);            // a part of a page counts as one
  REQUIRE(b != nullptr);
  CHECK_EQ(pages.pages_held(), 3u);
  CHECK(pages.allocate(1, 16) == nullptr);
  pages.deallocate(a, 8192, 4096);
  void* c = pages.allocate(8192, 4096); // room again, with no recover()
  CHECK(c != nullptr);
  pages.deallocate(b, 100, 16);
  pages.deallocate(c, 8192, 4096);
  CHECK_EQ(pages.pages_held(), 0u);
  CHECK_EQ(pages.refusals(), 2u);
}

TEST_CASE("sim: faulty allocator's refusals by probability follow its seed") {
  // The refused indices of 64 page runs at probability p, freeing each granted one.
  const auto schedule = [](std::uint64_t seed, double p) {
    sim::faulty_allocator<> pages(seed);
    pages.failure_probability = p;
    std::uint64_t refused = 0;
    for (int i = 0; i < 64; ++i) {
      void* run = pages.allocate(4096, 4096);
      if (run == nullptr)
        refused |= std::uint64_t{1} << i;
      else
        pages.deallocate(run, 4096, 4096);
    }
    CHECK_EQ(pages.refusals(), static_cast<std::size_t>(std::popcount(refused)));
    CHECK_EQ(pages.runs_held(), 0u);
    return refused;
  };
  const std::uint64_t one = schedule(7, 0.5);
  CHECK(one != 0);
  CHECK(one != ~std::uint64_t{0});
  CHECK_EQ(schedule(7, 0.5), one);
  CHECK(schedule(8, 0.5) != one);
  CHECK_EQ(schedule(7, 0.0), 0u);
  CHECK_EQ(schedule(7, 1.0), ~std::uint64_t{0});
  sim::faulty_allocator<> pages(7);
  pages.failure_probability = 1.0;
  CHECK(pages.allocate(4096, 4096) == nullptr);
  pages.recover(); // the probability too
  void* run = pages.allocate(4096, 4096);
  CHECK(run != nullptr);
  pages.deallocate(run, 4096, 4096);
}

TEST_CASE("sim: a paged pool over a faulty allocator is refused slabs, then grows") {
  sim::faulty_allocator<> pages(1);
  {
    paged_buffer_pool<alloc::allocator_ref<sim::faulty_allocator<>>> pool(2048, pages);
    pages.fail_after = 0;
    CHECK(pool.try_acquire().empty()); // a refusal is an empty lease, as exhaustion is
    CHECK_EQ(pool.stats().acquire_failures, 1u);
    CHECK_EQ(pool.slabs().refusals, 1u);
    pages.recover();
    lease held = pool.try_acquire();
    CHECK(!held.empty());
    CHECK_EQ(pages.runs_held(), 1u);
  }
  CHECK_EQ(pages.runs_held(), 0u); // the pool gave its slab back
}

TEST_CASE("sim: entropy contract and replay") {
  sim::entropy a(11), b(11);
  CHECK(vtr::random::testing::entropy_contract(a) == nullptr);
  CHECK(vtr::random::testing::entropy_contract(b) == nullptr);
  std::byte x[16], y[16];
  CHECK(a.fill(x) && b.fill(y));
  CHECK(std::memcmp(x, y, sizeof x) == 0);
}
