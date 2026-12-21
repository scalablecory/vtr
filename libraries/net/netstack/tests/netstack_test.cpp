#include <vtr/net/testing/sim_network.hpp>

#include <cstddef>
#include <cstring>
#include <sys/wait.h>
#include <unistd.h>
#include <vtr/coro/when_all.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/io/testing/datagram_contract.hpp>
#include <vtr/io/testing/failing.hpp>
#include <vtr/io/testing/source_bound_contract.hpp>
#include <vtr/io/testing/stream_contract.hpp>
#include <vtr/io/waitable_buffer_source.hpp>
#include <vtr/net/device.hpp>
#include <vtr/pools/notifying_buffer_pool.hpp>
#include <vtr/sim/memory.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::time;
using net::testing::addr;
using net::testing::sim_network;

namespace {
net::stack* g_b = nullptr;
void print(const io::testing::report& r) {
  if (!r.ok())
    std::fprintf(stderr, "  contract case '%s' failed: %s (line %d)\n",
                 r.suite_case ? r.suite_case : "?", r.expr, r.line);
}

struct stream_fixture {
  using stream_type = net::tcp_stream;
  explicit stream_fixture(std::uint64_t seed = 1, sim::link_config link = {},
                          std::uint32_t rx_buffer = 8192, std::uint32_t tx_buffer = 8192)
      : n(seed, link) {
    n.tcp_rx_buffer = rx_buffer;
    n.tcp_tx_buffer = tx_buffer;
    n.add_host(1);
    n.add_host(2);
  }
  // Declared first, destroyed last: a closed stream's connection can still hold an owned
  // write's lease (until its bytes are acknowledged) when the test ends.
  fixed_buffer_pool<2048, 512> pool;
  sim_network n;
  std::uint16_t port = 7000;

  static task<void> do_accept(net::tcp_listener& l, net::tcp_stream* out) {
    auto s = co_await l.accept();
    if (!s)
      std::fprintf(stderr, "accept: %s\n", io::to_string(s.error()).data());
    VTR_ASSERT(s.has_value());
    *out = std::move(*s);
  }
  static task<void> do_connect(net::stack& st, io::ipv4_endpoint to, net::tcp_stream* out) {
    io::outcome<net::tcp_stream> s{std::unexpected(io::error::io_failure)};
    try {
      s = co_await st.tcp_connect(to);
    } catch (const vtr::failure& f) {
      s = std::unexpected(f.code());
    }
    if (!s) {
      std::fprintf(stderr, "connect: %s\n", io::to_string(s.error()).data());
      auto& x = st.stats();
      std::fprintf(stderr,
                   "A: tx %llu txdrop %llu nobuf %llu arpreq %llu pend_drop %llu rx %llu rxdrop "
                   "%llu badtcp %llu\n",
                   (unsigned long long)x.tx_frames, (unsigned long long)x.tx_dropped,
                   (unsigned long long)x.no_buffer, (unsigned long long)x.arp_requests,
                   (unsigned long long)x.arp_pending_dropped, (unsigned long long)x.rx_frames,
                   (unsigned long long)x.rx_dropped, (unsigned long long)x.bad_tcp);
      if (g_b) {
        auto& y = g_b->stats();
        std::fprintf(stderr,
                     "B: tx %llu rx %llu rxdrop %llu badip %llu badtcp %llu syndrop %llu rst %llu "
                     "arprep %llu\n",
                     (unsigned long long)y.tx_frames, (unsigned long long)y.rx_frames,
                     (unsigned long long)y.rx_dropped, (unsigned long long)y.bad_ip,
                     (unsigned long long)y.bad_tcp, (unsigned long long)y.tcp_syn_dropped,
                     (unsigned long long)y.tcp_resets_sent, (unsigned long long)y.arp_replies);
      }
    }
    VTR_ASSERT(s.has_value());
    *out = std::move(*s);
  }
  task<std::pair<net::tcp_stream, net::tcp_stream>> connect() {
    auto listener = n.hosts[1]->net.tcp_listen(++port);
    net::tcp_stream a, b;
    co_await when_all(do_accept(listener, &b), do_connect(n.hosts[0]->net, {addr(2), port}, &a));
    co_return std::pair{std::move(a), std::move(b)};
  }
  lease buffer() {
    auto l = pool.try_acquire();
    VTR_ASSERT(!l.empty());
    return l;
  }
  bool run(task<void> t) { return n.run(std::move(t)); }
  std::size_t buffers_free() const noexcept { return pool.available(); }
};

struct datagram_fixture {
  using socket_type = net::udp_socket;
  datagram_fixture() {
    n.add_host(1);
    n.add_host(2);
  }
  fixed_buffer_pool<2048, 64> pool; // first: outlives leases the sockets still hold
  sim_network n;
  task<std::pair<net::udp_socket, net::udp_socket>> open_pair() {
    auto a = n.hosts[0]->net.udp_bind(0);
    auto b = n.hosts[1]->net.udp_bind(0);
    co_return std::pair{std::move(a), std::move(b)};
  }
  // The first is connected to a port of host 2 nobody is bound to and sends there; host 2
  // answers port unreachable. Then the second binds that port, so the pair can talk.
  task<std::pair<net::udp_socket, net::udp_socket>> refused_pair() {
    const io::ipv4_endpoint there{addr(2), 9000};
    auto a = n.hosts[0]->net.udp_connect(there);
    auto out = buffer();
    out.append(1);
    auto sent = co_await a.send_to(std::move(out), there);
    VTR_ASSERT(sent.status.has_value());
    co_await n.ex.sleep_for(milliseconds(50)); // ARP, the datagram, the ICMP error back
    auto b = n.hosts[1]->net.udp_bind(there.port());
    co_return std::pair{std::move(a), std::move(b)};
  }
  net::udp_socket bind_same(const net::udp_socket& s) {
    return n.hosts[0]->net.udp_bind(s.local_endpoint().port());
  }
  lease buffer() { return pool.try_acquire(); }
  bool run(task<void> t) { return n.run(std::move(t)); }
  std::size_t buffers_free() const noexcept { return pool.available(); }
};
} // namespace

namespace {
// One contract case on a fresh simulated network over an ideal link.
bool udp_case(const char* name) {
  datagram_fixture f;
  auto r = io::testing::run_datagram_case(f, name);
  print(r);
  return r.ok();
}
bool tcp_case(const char* name) {
  stream_fixture f;
  auto r = io::testing::run_stream_case(f, name);
  print(r);
  return r.ok();
}
} // namespace

TEST_CASE(
    "netstack: selected source reads share release cancellation close and data drop contract") {
  stream_fixture native;
  auto& executor = native.n.ex;
  using queue_type = io::testing::acquire_queue_policy<exec::executor, exec::schedule_node>;
  queue_type queue{&executor};
  io::buffer_release_signal<queue_type> signal(queue);
  using notify_type = io::testing::release_publication<decltype(signal)>;
  notifying_fixed_buffer_pool<64, 1, notify_type> pool(notify_type{&signal});
  io::waitable_buffer_source<decltype(pool), queue_type> source(pool, signal);
  io::testing::report result;
  CHECK(native.run(io::testing::source_bound_contract(native, source, pool, executor, result)));
  print(result);
  CHECK(result.ok());
  sim::faulty_allocator<> allocator(19);
  allocator.fail_after = 1;
  using allocator_type = alloc::allocator_ref<decltype(allocator)>;
  notifying_paged_buffer_pool<notify_type, allocator_type> paged(16384, notify_type{&signal},
                                                                 allocator_type(allocator));
  auto warm = paged.try_acquire();
  REQUIRE(warm);
  warm.reset();
  io::waitable_buffer_source<decltype(paged), queue_type> paged_source(paged, signal);
  result = {};
  CHECK(native.run(
      io::testing::source_bound_contract(native, paged_source, paged, executor, result)));
  print(result);
  CHECK(result.ok());
}

TEST_CASE("netstack: the configuration's small fields sit in padding") {
  // The SYN-cookie, DAD and flow-share bytes fill the gap alignment leaves before
  // `neighbors`: an IPv4-only stack pays nothing for the IPv6 one (P9R-6). On 64-bit
  // targets, where that gap is 4 bytes.
  using cfg = net::stack_config;
  if constexpr (sizeof(void*) == 8) {
    constexpr std::size_t al = alignof(decltype(cfg::neighbors));
    CHECK_EQ(offsetof(cfg, neighbors), (offsetof(cfg, icmp_error_burst) + 4 + al - 1) / al * al);
    // The durations close the struct, with no padding (the drain limit is the last,
    // decision 0065: 8 bytes, one per stack).
    CHECK_EQ(offsetof(cfg, tcp_orphan_drain_limit),
             offsetof(cfg, reassembly_timeout) + sizeof(time::duration));
    CHECK_EQ(sizeof(cfg), offsetof(cfg, tcp_orphan_drain_limit) + sizeof(time::duration));
  }
}

// The datagram contract over native UDP, one test case per contract case.
TEST_CASE("netstack: UDP datagram contract: a datagram and its reply to the reported source") {
  CHECK(udp_case("roundtrip"));
}
TEST_CASE("netstack: UDP datagram contract: message boundaries are kept") {
  CHECK(udp_case("boundaries"));
}
TEST_CASE("netstack: UDP datagram contract: a datagram larger than the buffer is truncated") {
  CHECK(udp_case("truncation"));
}
TEST_CASE("netstack: UDP datagram contract: a canceled receive returns its buffer") {
  CHECK(udp_case("cancel_receive"));
}
TEST_CASE("netstack: UDP datagram contract: binding a bound port throws state_conflict") {
  CHECK(udp_case("bind_in_use"));
}
TEST_CASE("netstack: UDP datagram contract: a closed socket's receives and sends throw "
          "state_conflict") {
  CHECK(udp_case("closed_socket_throws"));
}
TEST_CASE("netstack: UDP datagram contract: a port unreachable is a value on a connected "
          "socket's next receive, once") {
  CHECK(udp_case("icmp_error_is_value"));
}
namespace {
// What a connected and an unconnected socket saw after each sent to a port of host 2 that
// nobody is bound to.
struct refusal_seen {
  bool connected_error = false, unconnected_error = false;
  io::error unconnected_receive{}, first_send{}, second_send{};
  bool first_send_lease = false;
  std::uint64_t no_port_before = 0, no_port_after_first = 0, no_port_after_second = 0;
};
task<void> refusal_on_send(sim_network& n, refusal_seen* out) {
  fixed_buffer_pool<2048, 4> pool;
  const io::ipv4_endpoint there{addr(2), 9000};
  auto& a = n.hosts[0]->net;
  auto conn = a.udp_connect(there);
  auto any = a.udp_bind(0);
  for (auto* s : {&conn, &any}) {
    auto datagram = pool.try_acquire();
    datagram.append(1);
    (void)co_await s->send_to(std::move(datagram), there);
  }
  co_await n.ex.sleep_for(milliseconds(50));
  out->connected_error = conn.take_error().has_value(); // the record is kept apart
  out->unconnected_error = any.take_error().has_value();
  io::cancel_source stop;
  stop.request_cancel();
  auto r = co_await any.receive_from(pool.try_acquire(), stop.token());
  out->unconnected_receive = r.status ? io::error{} : r.status.error();
  r.buffer.reset();
  const auto& b = n.hosts[1]->net.stats();
  out->no_port_before = b.udp_no_port;
  auto l1 = pool.try_acquire();
  l1.append(1);
  auto s1 = co_await conn.send_to(std::move(l1), there);
  out->first_send = s1.status ? io::error{} : s1.status.error();
  out->first_send_lease = !s1.buffer.empty();
  s1.buffer.reset();
  co_await n.ex.sleep_for(milliseconds(10));
  out->no_port_after_first = b.udp_no_port;
  auto l2 = pool.try_acquire();
  l2.append(1);
  auto s2 = co_await conn.send_to(std::move(l2), there);
  out->second_send = s2.status ? io::error{} : s2.status.error();
  co_await n.ex.sleep_for(milliseconds(10));
  out->no_port_after_second = b.udp_no_port;
}
} // namespace

TEST_CASE("netstack: a connected UDP socket hears its peer's refusal on the next send, once; an "
          "unconnected one only through take_error") {
  sim_network n(31);
  n.add_host(1);
  n.add_host(2);
  refusal_seen seen;
  REQUIRE(n.run(refusal_on_send(n, &seen), seconds(10)));
  CHECK(seen.connected_error);
  CHECK(seen.unconnected_error);
  CHECK(seen.unconnected_receive == io::error::canceled);
  CHECK(seen.first_send == io::error::connection_refused);
  CHECK(seen.first_send_lease);
  CHECK_EQ(seen.no_port_after_first, seen.no_port_before); // the refused send sent nothing
  CHECK(seen.second_send == io::error{});
  CHECK_EQ(seen.no_port_after_second, seen.no_port_before + 1);
}

namespace {
task<void> receive_code(net::udp_socket& s, buffer_pool& pool, io::cancel_token stop,
                        io::error* out, bool* done) {
  auto r = co_await s.receive_from(pool.try_acquire(), stop);
  *out = r.status ? io::error{} : r.status.error();
  *done = true;
}
// A connected socket's receive is pending when its peer refuses the datagram it sends;
// `woken` says whether the receive ended before the cancel 200 ms later.
task<void> refusal_while_receiving(sim_network& n, io::error* out, bool* woken) {
  fixed_buffer_pool<2048, 4> pool;
  auto conn = n.hosts[0]->net.udp_connect({addr(2), 9000});
  io::cancel_source stop;
  bool done = false;
  n.ex.spawn(receive_code(conn, pool, stop.token(), out, &done));
  co_await n.ex.sleep_for(milliseconds(1)); // the receive is pending
  auto datagram = pool.try_acquire();
  datagram.append(1);
  (void)co_await conn.send_to(std::move(datagram), {addr(2), 9000});
  co_await n.ex.sleep_for(milliseconds(200));
  *woken = done;
  stop.request_cancel(); // a receive the refusal did not wake ends here
  while (!done)
    co_await n.ex.sleep_for(milliseconds(1));
}
} // namespace

TEST_CASE("netstack: a receive pending on a connected UDP socket is woken by its peer's "
          "refusal") {
  sim_network n(32);
  n.add_host(1);
  n.add_host(2);
  io::error seen{};
  bool woken = false;
  REQUIRE(n.run(refusal_while_receiving(n, &seen, &woken), seconds(10)));
  CHECK(woken);
  CHECK(seen == io::error::connection_refused);
}

TEST_CASE("netstack: the first datagram to a new neighbour is sent after ARP resolves it") {
  datagram_fixture f;
  auto r = io::testing::run_datagram_case(f, "roundtrip");
  print(r);
  CHECK(r.ok());
  CHECK(f.n.hosts[0]->net.stats().arp_requests >= 1u);
}

// The stream contract over native TCP, one test case per contract case.
TEST_CASE("netstack: TCP stream contract: written bytes arrive intact") {
  CHECK(tcp_case("transfer"));
}
TEST_CASE("netstack: TCP stream contract: a bulk transfer arrives complete and in order") {
  CHECK(tcp_case("bulk"));
}
TEST_CASE("netstack: TCP stream contract: both directions at once") {
  CHECK(tcp_case("full_duplex"));
}
TEST_CASE("netstack: TCP stream contract: sends of owned buffers arrive in order") {
  CHECK(tcp_case("owned_sends"));
}
TEST_CASE("netstack: TCP stream contract: a half close gives EOF; the other direction goes on") {
  CHECK(tcp_case("eof_and_half_close"));
}
TEST_CASE("netstack: TCP stream contract: a canceled read returns its buffer; the stream goes on") {
  CHECK(tcp_case("cancel_pending_read"));
}
TEST_CASE("netstack: TCP stream contract: a read with a canceled token completes canceled") {
  CHECK(tcp_case("precanceled"));
}
TEST_CASE("netstack: TCP stream contract: the peer's close gives EOF or a reset") {
  CHECK(tcp_case("peer_close_gives_eof"));
}
TEST_CASE("netstack: TCP stream contract: flush, and a write that shuts down after its data") {
  CHECK(tcp_case("write_options"));
}
TEST_CASE("netstack: TCP stream contract: a shutdown write with no data gives EOF") {
  CHECK(tcp_case("shutdown_alone"));
}
TEST_CASE("netstack: TCP stream contract: an owned write that shuts down gives up its lease") {
  CHECK(tcp_case("owned_shutdown"));
}
TEST_CASE("netstack: TCP stream contract: gather writes of copied and borrowed ranges arrive in "
          "order") {
  CHECK(tcp_case("gather_sends"));
}
TEST_CASE("netstack: TCP stream contract: gathers ending in a shutdown deliver every byte, then "
          "EOF") {
  CHECK(tcp_case("gather_shutdown"));
}
TEST_CASE("netstack: TCP stream contract: an empty gather with a shutdown still shuts down") {
  CHECK(tcp_case("gather_shutdown_empty"));
}
TEST_CASE("netstack: TCP stream contract: gathers through a stream without write_gather") {
  CHECK(tcp_case("gather_sends_plain"));
  CHECK(tcp_case("gather_shutdown_plain"));
}
TEST_CASE("netstack: TCP stream contract: an abort gives the peer a reset, not EOF") {
  CHECK(tcp_case("abort_resets_peer"));
  CHECK(tcp_case("abort_before_read"));
}
TEST_CASE("netstack: TCP stream contract: a closed end's operations throw closed, the leases "
          "back") {
  CHECK(tcp_case("closed_end_throws"));
}

namespace {
task<void> read_closed(net::tcp_stream& stream, lease buffer, bool& ended) {
  try {
    (void)co_await stream.read(std::move(buffer));
  } catch (const state_conflict& failure) {
    ended = failure.code() == io::error::closed;
  }
}
task<void> write_closed(net::tcp_stream& stream, lease buffer, bool& ended) {
  try {
    (void)co_await stream.write(std::move(buffer));
  } catch (const state_conflict& failure) {
    ended = failure.code() == io::error::closed;
  }
}
task<void> end_local(net::tcp_stream& stream, bool abortive) {
  if (abortive)
    stream.abort();
  else
    stream.close();
  stream.close(); // idempotent while the protocol connection can still be draining
  co_return;
}
task<void> local_pending_read(stream_fixture& f, bool abortive) {
  auto [left, right] = co_await f.connect();
  const auto free = f.buffers_free();
  bool ended = false;
  const auto before = f.n.w.now();
  co_await when_all(read_closed(left, f.buffer(), ended), end_local(left, abortive));
  CHECK(ended);
  CHECK(f.n.w.now() - before < seconds(1)); // no FIN/orphan timer is needed for local completion
  CHECK_EQ(f.buffers_free(), free);
  right.close(); // the peer stayed open until the local operation ended
}
task<void> connect_for_close(stream_fixture& f, net::tcp_stream& left, net::tcp_stream& right) {
  auto pair = co_await f.connect();
  left = std::move(pair.first);
  right = std::move(pair.second);
}
task<void> local_pending_write(stream_fixture& f, bool abortive) {
  auto [left, right] = co_await f.connect();
  auto first = f.buffer();
  std::memset(first.spare().data(), 0x51, 1024);
  first.commit(1024);
  auto written = co_await left.write(std::move(first));
  REQUIRE(written.status.has_value());
  CHECK_EQ(*written.status, 1024u);
  written.buffer.reset();
  const auto* connection = f.n.hosts[0]->net.connection_for(left);
  REQUIRE(connection != nullptr);
  REQUIRE(connection->writable_bytes() == 0);
  const auto free = f.buffers_free();
  auto second = f.buffer();
  second.commit(1);
  bool ended = false;
  co_await when_all(write_closed(left, std::move(second), ended), end_local(left, abortive));
  CHECK(ended);
  CHECK_EQ(f.buffers_free(), free);
  right.close();
}
} // namespace

TEST_CASE("netstack: local close and abort finish a pending empty read while the peer stays open") {
  for (bool abortive : {false, true}) {
    stream_fixture f;
    CHECK(f.run(local_pending_read(f, abortive)));
  }
}
TEST_CASE(
    "netstack: local close and abort return a blocked writer's lease while the peer stays open") {
  for (bool abortive : {false, true}) {
    stream_fixture f(1, {}, 8192, 1024);
    CHECK(f.run(local_pending_write(f, abortive)));
  }
}
TEST_CASE("netstack: queued direct delivery survives cancellation and local close or abort") {
  for (bool abortive : {false, true}) {
    stream_fixture fixture;
    net::tcp_stream left, right;
    REQUIRE(fixture.run(connect_for_close(fixture, left, right)));
    const auto free = fixture.buffers_free();
    {
      io::cancel_source cancel;
      auto receiving = right.read(fixture.buffer(), cancel.token());
      REQUIRE(!receiving.await_ready());
      REQUIRE(receiving.await_suspend(std::noop_coroutine()));
      auto message = fixture.buffer();
      std::memcpy(message.append(5).data(), "hello", 5);
      auto sending = left.write(std::move(message), {}, io::write_option::flush);
      REQUIRE(sending.await_ready());
      auto sent = sending.await_resume();
      REQUIRE(sent.status.has_value());
      sent.buffer.reset();
      auto& receiver = fixture.n.hosts[1]->net;
      const auto before = receiver.stats().tcp_direct_bytes;
      // Drive Ethernet input but never poll either native stack: its reader wake
      // remains queued until after local close/abort and this explicit resume.
      for (unsigned step = 0; step < 64 && receiver.stats().tcp_direct_bytes == before; ++step) {
        fixture.n.ex.run_ready(64);
        fixture.n.w.poll();
        if (fixture.n.w.pending_events() > 0)
          fixture.n.w.wait(fixture.n.w.next_event());
      }
      CHECK_EQ(receiver.stats().tcp_direct_bytes - before, 5u);
      cancel.request_cancel(); // an already completed read keeps its data
      if (abortive)
        right.abort();
      else
        right.close();
      auto received = receiving.await_resume();
      REQUIRE(received.status.has_value());
      CHECK_EQ(*received.status, 5u);
      CHECK_EQ(received.buffer.size(), 5u);
      CHECK(std::memcmp(received.buffer.bytes().data(), "hello", 5) == 0);
      // Remove the queued noop continuation before its operation storage dies.
      receiver.poll();
    }
    CHECK_EQ(fixture.buffers_free(), free);
    left.close();
  }
}

namespace {
void send_flushed(stream_fixture& f, net::tcp_stream& from, std::string_view text) {
  auto message = f.buffer();
  const auto size = static_cast<std::uint32_t>(text.size());
  std::memcpy(message.append(size).data(), text.data(), size);
  auto sending = from.write(std::move(message), {}, io::write_option::flush);
  REQUIRE(sending.await_ready());
  auto sent = sending.await_resume();
  REQUIRE(sent.status.has_value());
  CHECK_EQ(*sent.status, text.size());
}
// Delivers frames without polling either stack, so a woken reader stays queued, until
// `count()` is `want`.
template <class Count>
void deliver_until(stream_fixture& f, std::size_t want, Count count) {
  for (unsigned step = 0; step < 64 && count() != want; ++step) {
    f.n.ex.run_ready(64);
    f.n.w.poll();
    if (f.n.w.pending_events() > 0)
      f.n.w.wait(f.n.w.next_event());
  }
  CHECK_EQ(count(), want);
}
// A read of `right` given "hello" straight into its lease, then " world" in the receive ring
// before it resumes. `room` is the lease's spare bytes; `end` runs just before the resume.
template <class End>
void resume_after_both(stream_fixture& f, net::tcp_stream& left, net::tcp_stream& right,
                       std::uint32_t room, std::string_view want, End end) {
  auto buffer = f.buffer();
  const auto before = static_cast<std::uint32_t>(buffer.tailroom()) - room;
  buffer.append(before);
  auto receiving = right.read(std::move(buffer));
  REQUIRE(!receiving.await_ready());
  REQUIRE(receiving.await_suspend(std::noop_coroutine()));
  auto& receiver = f.n.hosts[1]->net;
  const auto direct = receiver.stats().tcp_direct_bytes;
  send_flushed(f, left, "hello");
  deliver_until(f, 5, [&] { return receiver.stats().tcp_direct_bytes - direct; });
  send_flushed(f, left, " world");
  deliver_until(f, 6, [&] { return receiver.connection_for(right)->readable_bytes(); });
  CHECK_EQ(receiver.stats().tcp_direct_bytes - direct, 5u);
  end();
  auto received = receiving.await_resume();
  REQUIRE(received.status.has_value());
  CHECK_EQ(*received.status, want.size());
  REQUIRE(received.buffer.size() == before + want.size());
  CHECK(std::memcmp(received.buffer.bytes().data() + before, want.data(), want.size()) == 0);
  receiver.poll(); // the queued noop continuation goes before its operation storage does
}
} // namespace

TEST_CASE("netstack: one read takes the bytes in its lease and those in the receive ring") {
  stream_fixture f;
  net::tcp_stream left, right;
  REQUIRE(f.run(connect_for_close(f, left, right)));
  const auto free = f.buffers_free();
  resume_after_both(f, left, right, 1024, "hello world", [] {});
  CHECK_EQ(f.n.hosts[1]->net.connection_for(right)->readable_bytes(), 0u);
  CHECK_EQ(f.buffers_free(), free);
}
TEST_CASE("netstack: a read filled from its lease and the ring leaves the rest in the ring") {
  stream_fixture f;
  net::tcp_stream left, right;
  REQUIRE(f.run(connect_for_close(f, left, right)));
  resume_after_both(f, left, right, 8, "hello wo", [] {});
  auto rest = right.read(f.buffer());
  REQUIRE(rest.await_ready());
  auto received = rest.await_resume();
  REQUIRE(received.status.has_value());
  REQUIRE(*received.status == 3u);
  CHECK(std::memcmp(received.buffer.bytes().data(), "rld", 3) == 0);
}
TEST_CASE("netstack: a read detached before it resumes keeps its lease's bytes, not the ring's") {
  for (bool abortive : {false, true}) {
    stream_fixture f;
    net::tcp_stream left, right;
    REQUIRE(f.run(connect_for_close(f, left, right)));
    const auto free = f.buffers_free();
    resume_after_both(f, left, right, 1024, "hello", [&] {
      if (abortive)
        right.abort();
      else
        right.close();
    });
    CHECK_EQ(f.buffers_free(), free);
    // Closing with bytes unread resets the peer, as an abort does.
    CHECK_EQ(f.n.hosts[1]->net.stats().tcp_aborted, 1u);
  }
}
TEST_CASE("netstack: TCP stream contract: a read into a full lease and a write after shutdown "
          "throw") {
  CHECK(tcp_case("misuse_throws"));
}

namespace {
// Host 1 sends 100 bytes then shuts down, either with the option on the write or with a
// separate shutdown_write(); returns the frames host 1 sent until host 2 read EOF.
task<void> last_write(stream_fixture& f, bool option, std::uint64_t* frames) {
  auto [a, b] = co_await f.connect();
  auto& st = f.n.hosts[0]->net;
  const auto before = st.stats().tx_frames;
  auto out = f.buffer();
  out.append(100);
  if (option) {
    auto w =
        co_await io::write_all(a, std::move(out), {}, io::write_option::flush_and_shutdown_write);
    VTR_ASSERT(w.status.has_value());
  } else {
    auto w = co_await io::write_all(a, std::move(out));
    VTR_ASSERT(w.status.has_value());
    a.shutdown_write();
  }
  auto in = f.buffer();
  std::size_t got = 0;
  for (;;) {
    auto c = co_await b.read(std::move(in));
    in = std::move(c.buffer);
    VTR_ASSERT(c.status.has_value());
    if (*c.status == 0)
      break;
    got += *c.status;
    in.clear();
  }
  VTR_ASSERT(got == 100);
  *frames = st.stats().tx_frames - before;
}
} // namespace

namespace {
// Three one-byte writes with Nagle on; the third with `last`. frames[i]: host 1's frames
// sent by the time write i returned (no ACK can have arrived: the network has not run).
task<void> tinygram_writes(stream_fixture& f, io::write_option last, std::uint64_t* frames) {
  auto [a, b] = co_await f.connect();
  auto& st = f.n.hosts[0]->net;
  const auto before = st.stats().tx_frames;
  for (int i = 0; i < 3; ++i) {
    auto out = f.buffer();
    out.append(1);
    auto w = co_await a.write(std::move(out), {}, i == 2 ? last : io::write_option::none);
    VTR_ASSERT(w.status && *w.status == 1);
    frames[i] = st.stats().tx_frames - before;
  }
}
} // namespace

TEST_CASE("netstack: a flushed write sends what Nagle holds without waiting for an ACK") {
  std::uint64_t none[3]{}, flushed[3]{};
  {
    stream_fixture f;
    REQUIRE(f.run(tinygram_writes(f, io::write_option::none, none)));
  }
  {
    stream_fixture f;
    REQUIRE(f.run(tinygram_writes(f, io::write_option::flush, flushed)));
  }
  CHECK_EQ(none[0], 1u); // the first byte goes (nothing outstanding)
  CHECK_EQ(none[2], 1u); // the next two are held for its ACK
  CHECK_EQ(flushed[0], 1u);
  CHECK_EQ(flushed[1], 1u);
  CHECK_EQ(flushed[2], 2u); // the flush sent both held bytes in one segment
}

TEST_CASE("netstack: a write that shuts down sends its data and FIN in one segment") {
  std::uint64_t with_option = 0, separate = 0;
  {
    stream_fixture f;
    REQUIRE(f.run(last_write(f, true, &with_option)));
  }
  {
    stream_fixture f;
    REQUIRE(f.run(last_write(f, false, &separate)));
  }
  CHECK_EQ(with_option, 1u); // data and FIN together
  CHECK_EQ(separate, 2u);    // the data went at once; the FIN followed on its own
}

TEST_CASE("netstack: TCP counters add up over released and live connections") {
  stream_fixture f;
  auto r = io::testing::run_stream_contract(f);
  print(r);
  REQUIRE(r.ok());
  // TCP counters are summed over released and live connections.
  const auto& s0 = f.n.hosts[0]->net.stats();
  const auto& s1 = f.n.hosts[1]->net.stats();
  CHECK(s0.tcp_closed + s1.tcp_closed > 0u);
  CHECK(s0.tcp_segments_in > 0u);
  CHECK(s0.tcp_segments_out > 0u);
  // Segments reaching a released slot are not a connection's input, so `<=`: at most two per
  // contract case (a closing end's last ACK and FIN).
  CHECK(s1.tcp_segments_in <= s0.tcp_segments_out);
  CHECK(s1.tcp_segments_in + 2 * std::size(io::testing::stream_case_names) > s0.tcp_segments_out);
  // Readers that were waiting took data straight from the segments, not through the ring.
  CHECK(s0.tcp_direct_bytes + s1.tcp_direct_bytes > 0u);
}

TEST_CASE("netstack: native TCP passes the stream contract over a lossy, reordering link") {
  for (std::uint64_t seed : {11u, 12u, 13u}) {
    sim::link_config link;
    link.loss = 0.03;
    link.duplicate = 0.02;
    link.jitter = microseconds(300);
    stream_fixture f(seed, link);
    auto r = io::testing::run_stream_contract(f);
    print(r);
    CHECK(r.ok());
    // Losses show up as retransmissions in the stack's totals.
    const auto& s0 = f.n.hosts[0]->net.stats();
    const auto& s1 = f.n.hosts[1]->net.stats();
    CHECK(s0.tcp_retransmissions + s1.tcp_retransmissions > 0u);
  }
}

namespace {
// One-way bulk transfer: `total` bytes from a to b, then a closes; b reads to EOF.
task<void> bulk_send(stream_fixture& f, net::tcp_stream& s, std::size_t total, std::size_t* sent) {
  while (*sent < total) {
    lease l = f.buffer();
    const auto n = static_cast<std::uint32_t>(std::min<std::size_t>(1400, total - *sent));
    std::memset(l.append(n).data(), 'x', n);
    auto c = co_await io::write_all(s, std::move(l));
    if (!c.status)
      co_return;
    *sent += n;
  }
  (void)s.shutdown_write();
}
task<void> bulk_receive(stream_fixture& f, net::tcp_stream& s, std::size_t* got) {
  for (;;) {
    auto c = co_await s.read(f.buffer());
    if (!c.status || *c.status == 0)
      co_return;
    *got += *c.status;
  }
}
task<void> bulk(stream_fixture& f, std::size_t total, std::size_t* sent, std::size_t* got) {
  auto [a, b] = co_await f.connect();
  co_await when_all(bulk_send(f, a, total, sent), bulk_receive(f, b, got));
}
} // namespace

TEST_CASE("netstack: a bulk transfer completes over delay, jitter, loss, duplication, corruption") {
  // The interop run's last netem row (delay 15 ms 5 ms, loss 1%, duplicate 1%, corrupt
  // 0.5%), which stalled an upload to the image for minutes.
  int stalled = 0;
  for (std::uint64_t seed = 1; seed <= 20; ++seed) {
    sim::link_config link;
    link.latency = milliseconds(10);
    link.jitter = milliseconds(10);
    link.loss = 0.01;
    link.duplicate = 0.01;
    link.corrupt = 0.005;
    // The web app's receive buffer (128 KiB: window scaling) and a sender that fills it.
    stream_fixture f(seed, link, 128 * 1024, 128 * 1024);
    constexpr std::size_t total = 2u << 20;
    std::size_t sent = 0, got = 0;
    const bool done = f.n.run(bulk(f, total, &sent, &got), seconds(900));
    if (!done || got != total) {
      ++stalled;
      std::fprintf(stderr, "  seed %llu: sent %zu, received %zu of %zu\n",
                   static_cast<unsigned long long>(seed), sent, got, total);
    }
  }
  CHECK_EQ(stalled, 0);
}

TEST_CASE("netstack: corrupted frames are rejected by checksums, not delivered") {
  sim::link_config link;
  link.corrupt = 0.05;
  stream_fixture f(21, link);
  auto r = io::testing::run_stream_contract(f);
  print(r);
  CHECK(r.ok());
  auto& s = f.n.hosts[1]->net.stats();
  CHECK(s.bad_ip + s.bad_tcp + s.rx_dropped > 0u);
}

namespace {
// Raw frame injection from a third port on the segment.
struct raw_peer {
  sim::packet_port port;
  fixed_buffer_pool<2048, 32> pool;
  raw_peer(sim::ethernet_segment& seg) : port(seg, {{0x02, 0, 0, 0, 0, 0x99}}) {}
  void send(std::span<const std::byte> f) {
    auto l = pool.try_acquire();
    std::memcpy(l.append(static_cast<std::uint32_t>(f.size())).data(), f.data(), f.size());
    (void)port.try_transmit(std::move(l));
  }
};

std::vector<std::byte> icmp_echo(io::mac_address dst_mac, io::ipv4_address src,
                                 io::ipv4_address dst) {
  std::vector<std::byte> f(14 + 20 + 16);
  ethernet::write(f, {dst_mac, {{0x02, 0, 0, 0, 0, 0x99}}, ethernet::type_ipv4});
  auto icmp = std::span(f).subspan(34);
  icmp[0] = std::byte{8};
  store_be16(icmp.data() + 4, 0x1234);
  store_be16(icmp.data() + 6, 1);
  store_be16(icmp.data() + 2, ip::checksum(icmp));
  ip::header h;
  h.total_length = 36;
  h.protocol = ip::proto::icmp;
  h.source = src;
  h.destination = dst;
  ip::write(std::span(f).subspan(14), h);
  return f;
}
} // namespace

TEST_CASE("netstack: answers ARP and ICMP echo") {
  sim_network n(3);
  auto& h = n.add_host(2);
  raw_peer peer(n.seg);
  // Unresolved: the stack must ARP for the requester before replying.
  auto ping = icmp_echo(h.port.mac(), addr(99), addr(2));
  peer.send(ping);
  REQUIRE(n.run_until([&] { return h.net.stats().icmp_echo == 1; }, seconds(5)));
  n.run_until([] { return false; }, milliseconds(10));
  CHECK_EQ(h.net.stats().arp_requests, 1u); // the reply waits on ARP for 10.0.0.99
  // Answer the ARP: the parked reply goes out.
  std::vector<std::byte> arp(60);
  ethernet::write(arp, {h.port.mac(), peer.port.mac(), ethernet::type_arp});
  ethernet::write_arp(std::span(arp).subspan(14),
                      {ethernet::arp_op::reply, peer.port.mac(), addr(99), h.port.mac(), addr(2)});
  const auto tx_before = h.net.stats().tx_frames;
  peer.send(arp);
  REQUIRE(n.run_until([&] { return h.net.stats().tx_frames > tx_before; }, seconds(1)));
}

TEST_CASE("netstack: an ARP request from a group source address is dropped (IEEE 802.3 3.2.4)") {
  sim_network n(3);
  auto& h = n.add_host(2);
  raw_peer peer(n.seg);
  std::vector<std::byte> req(60);
  const io::mac_address group_src{{0x01, 0x00, 0x5e, 0x00, 0x00, 0x01}};
  ethernet::write(req, {io::mac_address::broadcast(), group_src, ethernet::type_arp});
  ethernet::write_arp(std::span(req).subspan(14),
                      {ethernet::arp_op::request, group_src, addr(98), {}, addr(2)});
  const auto dropped = h.net.stats().rx_dropped, tx = h.net.stats().tx_frames;
  peer.send(req);
  n.run_until([] { return false; }, milliseconds(10));
  CHECK_EQ(h.net.stats().rx_dropped, dropped + 1);
  CHECK_EQ(h.net.stats().tx_frames, tx); // no reply
}

TEST_CASE("netstack: survives hostile frames, and counts what it discards") {
  sim_network n(3);
  auto& h = n.add_host(2);
  raw_peer peer(n.seg);
  // Garbage: random frames of random sizes, all addressed to the host.
  for (int i = 0; i < 2000; ++i) {
    std::vector<std::byte> junk(14 + n.w.random().below(200));
    for (auto& b : junk)
      b = std::byte(static_cast<std::uint8_t>(n.w.random().below(256)));
    ethernet::write(
        junk, {h.port.mac(), peer.port.mac(), i % 2 ? ethernet::type_ipv4 : ethernet::type_arp});
    if (i % 3 == 0 && junk.size() > 34) {
      ip::header ih;
      ih.total_length = static_cast<std::uint16_t>(junk.size() - 14);
      ih.protocol = static_cast<std::uint8_t>(i % 2 ? ip::proto::tcp : ip::proto::udp);
      ih.source = addr(99);
      ih.destination = addr(2);
      ip::write(std::span(junk).subspan(14), ih);
    }
    peer.send(junk);
    if (i % 100 == 99) // the link queues at most 256 frames per port
      n.run_until([] { return false; }, milliseconds(1));
  }
  n.run_until([] { return false; }, seconds(1));
  const auto& s = h.net.stats();
  CHECK(s.rx_frames >= 2000u);
  CHECK(s.bad_ip > 0u);     // discarded datagrams are counted (RFC 1122 3.1) ...
  CHECK(s.rx_dropped > 0u); // ... as are frames dropped before IP
  CHECK_EQ(h.net.connections_in_use(), 0u);
}

namespace {
task<void> zero_window(sim_network& n, bool* ok) {
  auto& a = n.hosts[0]->net;
  auto& b = n.hosts[1]->net;
  auto l = b.tcp_listen(80);
  net::tcp_stream client, server;
  co_await when_all(stream_fixture::do_accept(l, &server),
                    stream_fixture::do_connect(a, {addr(2), 80}, &client));
  // Fill the peer's receive buffer and more; nobody reads for 10 s.
  fixed_buffer_pool<2048, 64> pool;
  std::size_t sent = 0;
  for (int i = 0; i < 6; ++i) {
    auto buf = pool.try_acquire();
    buf.append(1500);
    auto w = co_await io::write_all(client, std::move(buf));
    if (!w.status)
      co_return;
    sent += *w.status;
    if (i == 5) {
      // The receiver's window is now closed; the sender must keep probing, not give up.
      const tcp::connection* k = a.connection_for(client);
      co_await n.ex.sleep_for(seconds(10));
      if (!k || k->send_window() != 0 || k->stats().window_probes < 3 || k->error())
        co_return;
      // Drain the receiver so the remaining writes complete.
      std::size_t got = 0;
      while (got < sent) {
        auto r = co_await server.read(pool.try_acquire());
        if (!r.status || *r.status == 0)
          co_return;
        got += *r.status;
      }
      *ok = true;
      co_return;
    }
  }
}
} // namespace

TEST_CASE("netstack: zero window is held open by persist probes") {
  sim_network n(5);
  n.add_host(1);
  n.add_host(2);
  bool ok = false;
  REQUIRE(n.run(zero_window(n, &ok), seconds(120)));
  CHECK(ok);
}

namespace {
// Sends `total` bytes from host 0 to host 1. `hold_frames`: host 0's transmit pool is
// empty for the first 50 ms of the transfer. Records when the receiver had everything.
task<void> transfer(sim_network& n, std::size_t total, bool hold_frames, instant* done_at,
                    instant* started) {
  auto& a = n.hosts[0]->net;
  auto& b = n.hosts[1]->net;
  auto l = b.tcp_listen(80);
  net::tcp_stream client, server;
  co_await when_all(stream_fixture::do_accept(l, &server),
                    stream_fixture::do_connect(a, {addr(2), 80}, &client));
  std::vector<lease> held;
  if (hold_frames) {
    // The frame pool grows from the host's pages: refused, its free frames are all it has.
    n.hosts[0]->pages.fail_after = 0;
    for (lease f = n.hosts[0]->tx.try_acquire(); !f.empty(); f = n.hosts[0]->tx.try_acquire())
      held.push_back(std::move(f));
  }
  fixed_buffer_pool<2048, 64> pool;
  *started = n.ex.now();
  std::size_t sent = 0;
  while (sent < total) {
    auto buf = pool.try_acquire();
    const auto chunk = static_cast<std::uint32_t>(std::min<std::size_t>(1000, total - sent));
    buf.append(chunk);
    auto w = co_await io::write_all(client, std::move(buf));
    if (!w.status)
      co_return;
    sent += *w.status;
  }
  if (hold_frames) {
    co_await n.ex.sleep_for(milliseconds(50));
    held.clear();
    n.hosts[0]->pages.recover();
  }
  std::size_t got = 0;
  while (got < total) {
    auto r = co_await server.read(pool.try_acquire());
    if (!r.status || *r.status == 0)
      co_return;
    got += *r.status;
  }
  *done_at = n.ex.now();
}
} // namespace

TEST_CASE("netstack: TCP output waits for a frame instead of losing the segment") {
  // With no transmit frame the segment used to be taken from the connection and dropped,
  // so the data waited for the retransmission timer (1 s) and cwnd collapsed.
  sim_network n(6);
  n.add_host(1);
  n.add_host(2);
  instant done = instant::max(), started{};
  REQUIRE(n.run(transfer(n, 4000, true, &done, &started), seconds(30)));
  REQUIRE(done != instant::max());
  const auto& st = n.hosts[0]->net.stats();
  CHECK(st.tcp_output_blocked > 0u);
  CHECK(done - started < milliseconds(200)); // the 50 ms hold, then at once
  CHECK_EQ(st.tcp_rto_expiries, 0u);
  CHECK_EQ(st.tcp_retransmissions, 0u);
}

TEST_CASE("netstack: segments a full device queue refuses go back to the connection") {
  // A device that holds two frames in flight: a burst is refused past the second frame.
  sim::link_config link;
  link.latency = milliseconds(1);
  link.tx_queue = 2;
  sim_network n(7, link);
  n.add_host(1);
  n.add_host(2);
  instant done = instant::max(), started{};
  // Within the receive window: the test reads only after writing everything.
  REQUIRE(n.run(transfer(n, 12000, false, &done, &started), seconds(60)));
  REQUIRE(done != instant::max());
  const auto& st = n.hosts[0]->net.stats();
  CHECK(st.tcp_segments_refused > 0u);
  CHECK(st.tcp_output_blocked > 0u);
  CHECK_EQ(st.tcp_rto_expiries, 0u); // refused segments were resent at the retry, not by RTO
  CHECK(done - started < seconds(1));
}

namespace {
// The code a connect to `to` threw as connection_failure; io_failure if it returned or threw
// another kind.
task<void> failed_connect(net::stack& a, io::ipv4_endpoint to, io::error* out) {
  *out = io::error::io_failure;
  try {
    (void)co_await a.tcp_connect(to);
  } catch (const vtr::connection_failure& f) {
    *out = f.code();
  }
}
} // namespace

TEST_CASE("netstack: connecting to a closed port throws connection_refused") {
  sim_network n(6);
  n.add_host(1);
  n.add_host(2);
  io::error code{};
  REQUIRE(n.run(failed_connect(n.hosts[0]->net, {addr(2), 81}, &code), seconds(10)));
  CHECK(code == io::error::connection_refused);
  CHECK_EQ(n.hosts[0]->net.connections_in_use(), 0u);
}

TEST_CASE("netstack: connecting to a silent host throws timed_out") {
  sim_network n(6);
  n.add_host(1);
  n.add_host(2);
  io::error code{};
  REQUIRE(n.run(failed_connect(n.hosts[0]->net, {addr(77), 80}, &code), seconds(600)));
  CHECK(code == io::error::timed_out);
  CHECK(n.hosts[0]->net.stats().arp_pending_dropped > 0u);
  CHECK_EQ(n.hosts[0]->net.connections_in_use(), 0u);
}

namespace {
task<void> many_connections(sim_network& n, int count, int* done) {
  auto l = n.hosts[1]->net.tcp_listen(90);
  g_b = &n.hosts[1]->net;
  for (int i = 0; i < count; ++i) {
    net::tcp_stream a, b;
    co_await when_all(stream_fixture::do_accept(l, &b),
                      stream_fixture::do_connect(n.hosts[0]->net, {addr(2), 90}, &a));
    a.close();
    b.close();
    ++*done;
  }
}
} // namespace

namespace {
// The server closes without reading what the client sent: the client learns the data was
// lost through a RST (RFC 9293 SHLD-3, RFC 2525 2.17), not an orderly FIN.
task<void> close_with_unread(sim_network& n, io::error* seen) {
  auto l = n.hosts[1]->net.tcp_listen(91);
  net::tcp_stream client, server;
  co_await when_all(stream_fixture::do_accept(l, &server),
                    stream_fixture::do_connect(n.hosts[0]->net, {addr(2), 91}, &client));
  fixed_buffer_pool<2048, 4> pool;
  auto buf = pool.try_acquire();
  buf.append(100);
  (void)co_await io::write_all(client, std::move(buf));
  co_await n.ex.sleep_for(milliseconds(100)); // the data has arrived, unread
  server.close();
  *seen = io::error{};
  try {
    (void)co_await client.read(pool.try_acquire());
  } catch (const vtr::connection_failure& f) {
    *seen = f.code();
  }
}
} // namespace

namespace {
// Error returns of the socket API, and a listener closed with a connection it had not yet
// handed out (the client sees a reset). Runs step `step` only; each is its own test case.
enum api_step { port_in_use, slots_exhausted, bad_datagrams, no_address, closed_backlog };
task<void> api_errors(sim_network& n, api_step step, bool* ok) {
  auto& a = n.hosts[0]->net; // 10.0.0.1, no gateway
  auto& b = n.hosts[1]->net; // 10.0.0.2
  // Ports in use.
  if (step == port_in_use) {
    auto listener = b.tcp_listen(80);
    bool refused = false;
    try {
      (void)b.tcp_listen(80);
    } catch (const vtr::state_conflict& f) {
      refused = f.code() == io::error::address_in_use;
    }
    auto u = b.udp_bind(53);
    bool taken = false;
    net::udp_socket (net::stack::* volatile bind)(std::uint16_t) = &net::stack::udp_bind;
    try {
      (void)(b.*bind)(53);
    } catch (const vtr::state_conflict& f) {
      taken = f.code() == io::error::address_in_use;
    }
    *ok = listener.local_endpoint().port() == 80 && refused && u.local_endpoint().port() == 53 &&
          taken;
  }
  // Listener and UDP slots exhausted: a listener or socket past the limit throws
  // out_of_space.
  if (step == slots_exhausted) {
    std::vector<net::tcp_listener> ls;
    io::error last{};
    for (std::uint16_t p = 1000;
         p < 1000 + static_cast<std::uint16_t>(net::stack_limits{}.listeners) + 1; ++p) {
      try {
        ls.push_back(b.tcp_listen(p));
      } catch (const vtr::out_of_space& f) {
        last = f.code();
        break;
      }
    }
    std::vector<net::udp_socket> us;
    io::error last_udp{};
    for (std::uint16_t p = 2000;
         p < 2000 + static_cast<std::uint16_t>(net::stack_limits{}.udp_sockets) + 1; ++p) {
      try {
        us.push_back(b.udp_bind(p));
      } catch (const vtr::out_of_space& f) {
        last_udp = f.code();
        break;
      }
    }
    *ok = last == io::error::no_space && ls.size() == net::stack_limits{}.listeners &&
          last_udp == io::error::no_space && us.size() == net::stack_limits{}.udp_sockets;
  }
  // Datagrams: too large for the MTU (with dont_fragment) throws invalid_argument, no route
  // off the subnet is a value (concepts.hpp), a closed socket throws state_conflict. Each
  // lease is back in the pool.
  if (step == bad_datagrams) {
    fixed_buffer_pool<2048, 4> pool;
    auto u = a.udp_bind(0);
    u.set_dont_fragment(true);
    auto big = pool.try_acquire();
    big.append(1500);
    io::error too_long{};
    try {
      (void)co_await u.send_to(std::move(big), {addr(2), 9});
    } catch (const vtr::invalid_argument& f) {
      too_long = f.code();
    }
    auto small = pool.try_acquire();
    small.append(10);
    auto r2 =
        co_await u.send_to(std::move(small), {io::ipv4_address::from_octets(192, 168, 9, 9), 9});
    r2.buffer.reset();
    net::udp_socket closed;
    io::error was_closed{};
    try {
      (void)co_await closed.send_to(pool.try_acquire(), {addr(2), 9});
    } catch (const vtr::state_conflict& f) {
      was_closed = f.code();
    }
    *ok = too_long == io::error::message_too_long && !r2.status &&
          r2.status.error() == io::error::network_unreachable && was_closed == io::error::closed &&
          pool.available() == 4;
  }
  // Connecting without an address.
  if (step == no_address) {
    io::error code{};
    co_await failed_connect(n.hosts[2]->net, {addr(2), 80}, &code); // added unconfigured
    *ok = code == io::error::network_unreachable;
  }
  // A listener closed with a completed connection still in its backlog resets it.
  if (step == closed_backlog) {
    auto listener = b.tcp_listen(95);
    auto client = co_await a.tcp_connect({addr(2), 95});
    co_await n.ex.sleep_for(milliseconds(10));
    listener.close();
    fixed_buffer_pool<2048, 2> pool;
    io::error code{};
    try {
      if (client)
        (void)co_await client->read(pool.try_acquire());
    } catch (const vtr::connection_failure& f) {
      code = f.code();
    }
    *ok = client && code == io::error::connection_reset && pool.available() == 2;
  }
}

bool api_case(api_step step) {
  sim_network n(14);
  n.add_host(1);
  n.add_host(2);
  n.add_host(3, false);
  bool ok = false;
  return n.run(api_errors(n, step, &ok), seconds(10)) && ok;
}
} // namespace

TEST_CASE("netstack: binding or listening on a port in use throws address_in_use") {
  CHECK(api_case(port_in_use));
}
TEST_CASE("netstack: a listener or UDP socket past the stack limit throws out_of_space") {
  CHECK(api_case(slots_exhausted));
}
TEST_CASE("netstack: a UDP send too large or on a closed socket throws; off-subnet without a "
          "route is a value") {
  CHECK(api_case(bad_datagrams));
}
TEST_CASE("netstack: connecting without an address fails with network_unreachable") {
  CHECK(api_case(no_address));
}
TEST_CASE("netstack: a closed listener resets the connections in its backlog") {
  CHECK(api_case(closed_backlog));
}

TEST_CASE("netstack: closing with unread data resets the connection") {
  sim_network n(9);
  n.add_host(1);
  n.add_host(2);
  io::error seen{};
  REQUIRE(n.run(close_with_unread(n, &seen), seconds(10)));
  CHECK(seen == io::error::connection_reset);
}

TEST_CASE("netstack: connection slots are recycled (TIME-WAIT reuse)") {
  sim_network n(8);
  n.add_host(1);
  n.add_host(2);
  int done = 0;
  REQUIRE(n.run(many_connections(n, 100, &done), seconds(600)));
  CHECK_EQ(done, 100);
}

TEST_CASE("netstack: ISNs are keyed per stack and advance with the clock (RFC 6528)") {
  sim_network n(3);
  auto& a = n.add_host(1).net;
  auto& b = n.add_host(2).net;
  const io::ipv4_endpoint l{addr(1), 80}, r{addr(9), 40000};
  const tcp::seq a0 = a.isn_for(l, r), b0 = b.isn_for(l, r);
  CHECK(a0 != b0); // different secrets
  CHECK(a.isn_for(l, r) == a0);
  CHECK(a.isn_for(l, {addr(9), 40001}) != a0);
  // 1 ms later the ISN has moved by 250 (4 us ticks).
  n.w.after(milliseconds(1), [] {});
  n.w.wait(instant::max());
  CHECK_EQ(a.isn_for(l, r) - a0, 250);
}

TEST_CASE("netstack: ephemeral ports follow RFC 6056 algorithm 3") {
  sim_network n(4);
  auto& a = n.add_host(1).net;
  auto& b = n.add_host(2).net;
  const io::ipv4_endpoint d1{addr(9), 80}, d2{addr(9), 443};
  const std::uint16_t p1 = a.next_ephemeral_port(d1), p2 = a.next_ephemeral_port(d1);
  CHECK(p1 >= 49152 && p2 >= 49152);
  CHECK_EQ(static_cast<std::uint16_t>(p2 - p1), 1); // the counter, mod the range
  // Another destination starts somewhere unrelated; another stack too.
  const std::uint16_t q = a.next_ephemeral_port(d2), r = b.next_ephemeral_port(d1);
  CHECK(q != static_cast<std::uint16_t>(p2 + 1));
  CHECK(r != p1);
  // A listening port is skipped (RFC 6056 2.2).
  auto listener = a.tcp_listen(static_cast<std::uint16_t>(p2 + 1));
  CHECK_EQ(a.next_ephemeral_port(d1), static_cast<std::uint16_t>(p2 + 2));
}

TEST_CASE("netstack: an open skips a port only where a connection holds its four-tuple") {
  sim_network n(4);
  auto& a = n.add_host(1).net;
  const io::ipv4_endpoint d1{addr(9), 80}, d2{addr(9), 443};
  auto open = a.tcp_connect(d1); // SYN-SENT: it holds its four-tuple until it ends
  REQUIRE(!open.await_ready());
  std::uint16_t held = 0;
  a.for_each_connection(
      [&](const auto&, io::ipv4_endpoint local, io::ipv4_endpoint) { held = local.port(); });
  REQUIRE(held >= 49152);
  // Once round the range: the counter comes back to the held port, which an open to d1
  // skips.
  for (int i = 0; i < 16383; ++i)
    (void)a.next_ephemeral_port(d1);
  CHECK_EQ(a.next_ephemeral_port(d1), static_cast<std::uint16_t>(held == 65535 ? 49152 : held + 1));
  // An open to another destination may take it (RFC 6056 algorithm 3).
  bool shared = false;
  for (int i = 0; i < 16384 && !shared; ++i)
    shared = a.next_ephemeral_port(d2) == held;
  CHECK(shared);
}

TEST_CASE("netstack: an open skips a port a UDP socket or a listener is bound to, and takes "
          "it once that closes") {
  sim_network n(4);
  auto& a = n.add_host(1).net;
  const io::ipv4_endpoint d{addr(9), 80};
  const auto after = [](std::uint16_t p, int steps) {
    for (int i = 0; i < steps; ++i)
      p = static_cast<std::uint16_t>(p == 65535 ? 49152 : p + 1);
    return p;
  };
  // Each call tries the port after the one before (RFC 6056 algorithm 3's counter).
  const std::uint16_t first = a.next_ephemeral_port(d);
  auto socket = a.udp_bind(after(first, 1));
  CHECK_EQ(a.next_ephemeral_port(d), after(first, 2));
  auto listener = a.tcp_listen(after(first, 3));
  CHECK_EQ(a.next_ephemeral_port(d), after(first, 4));
  { // UDP's ports and TCP's are apart: each binds where the other is bound
    auto tcp_too = a.tcp_listen(after(first, 1));
    auto udp_too = a.udp_bind(after(first, 3));
  }
  socket.close();
  listener.close();
  bool udp_free = false, listen_free = false;
  for (int i = 0; i < 16384; ++i) {
    const std::uint16_t p = a.next_ephemeral_port(d);
    udp_free |= p == after(first, 1);
    listen_free |= p == after(first, 3);
  }
  CHECK(udp_free);
  CHECK(listen_free);
}

namespace {
// A device whose receive fails at once with `err`, thrown as a converted device throws it
// (decision 0096): a stopped device's state_conflict (closed), a failed one's io_failure.
using failing_device = io::testing::failing_packet_device;

// Runs a receive loop over a failing device for 10 virtual seconds in a forked child
// bounded by an alarm (a loop that never suspends fails the test, not hangs it). The
// child exits 0 if `ok(device, stack, loop done)` holds.
template <class Ok>
void failing_device_case(io::error err, Ok ok) {
  const ::pid_t pid = ::fork();
  REQUIRE(pid >= 0);
  if (pid == 0) {
    ::alarm(20);
    sim_network n(1);
    auto& h = n.add_host(2);
    failing_device d{err};
    fixed_buffer_pool<2048, 4> rx;
    io::cancel_source stop;
    bool done = false;
    auto loop = [](net::stack& s, failing_device& dev, buffer_pool& pool, io::cancel_token t,
                   bool* finished) -> task<void> {
      co_await net::receive_loop(s, dev, pool, t);
      *finished = true;
    };
    n.ex.spawn(loop(h.net, d, rx, stop.token(), &done));
    (void)n.run_until([&] { return n.ex.now() >= instant{seconds(10).ns}; });
    const bool good = ok(d, h.net, done);
    stop.request_cancel();
    (void)n.run_until([&] { return done; }, seconds(5));
    vtr::testing::exit_child(good && done ? 0 : 1);
  }
  int status = 0;
  REQUIRE(::waitpid(pid, &status, 0) == pid);
  CHECK(!WIFSIGNALED(status)); // SIGALRM: the receive loop spun
  CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
}
} // namespace

TEST_CASE("netstack: a receive loop ends when its device is closed (a thrown state_conflict)") {
  failing_device_case(io::error::closed, [](failing_device& d, net::stack&, bool done) {
    return done && d.receives == 1;
  });
}

TEST_CASE("netstack: a failing device is retried at 1 ms doubling to 1 s, not spun on") {
  failing_device_case(io::error::io_failure, [](failing_device& d, net::stack& s, bool done) {
    // 1, 2, 4 ... 512 ms (10 retries in the first second), then one a second: about 20.
    return !done && d.receives >= 15 && d.receives <= 25 && s.stats().device_errors == d.receives;
  });
}

TEST_CASE("netstack: a removed device's io_failure is retried too, not taken for a close") {
  failing_device_case(io::error::not_connected, [](failing_device& d, net::stack&, bool done) {
    return !done && d.receives >= 15 && d.receives <= 25;
  });
}

TEST_CASE("netstack: a device's thrown transmit failure is a dropped frame, not a terminate") {
  sim_network n(1);
  auto& h = n.add_host(2);
  failing_device d;
  net::attach_device(h.net, d);
  auto socket = h.net.udp_bind(0);
  fixed_buffer_pool<2048, 2> pool;
  auto send = [](net::udp_socket& s, lease out) -> task<void> {
    out.append(8);
    (void)co_await s.send_to(std::move(out), {addr(9), 9});
  };
  const auto dropped = h.net.stats().tx_dropped;
  for (io::error err : {io::error::io_failure, io::error::invalid_argument}) {
    d.err = err;
    n.ex.spawn(send(socket, pool.try_acquire()));
    (void)n.run_until([&] { return n.ex.now() >= instant{seconds(1).ns}; });
  }
  CHECK(d.transmits >= 2u);
  CHECK_EQ(h.net.stats().tx_dropped - dropped, d.transmits);
}

// The stack secret has no default: forgetting it does not compile.
static_assert(!std::is_default_constructible_v<net::stack_config>);
