// The simulated twin of the HTTPS example: https_app's server and client exchange over the
// native TCP/IP stack on two simulated hosts, with fixed seeds, loss, duplication and
// reordering. The TLS records cross a lossy link inside TCP; the handshake, both requests
// and close_notify must arrive whole.
//
// Built twice: https_sim (HTTP/1.1) and, with HTTPS_H2, https_h2_sim, where the server
// offers "h2" and "http/1.1" by ALPN and the client asks for "h2": both requests travel as
// HTTP/2 streams inside the TLS records (RFC 9113 3.2).
#include "credentials.hpp"
#include "https_app.hpp"
#ifdef HTTPS_H2
#include "https_h2.hpp"
#endif

#include <vtr/net/testing/sim_network.hpp>

#include <cstdio>
#include <string>
#include <type_traits>
#include <vector>
#include <vtr/io/stream_util.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/random/entropy.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;

namespace {

using network = net::testing::sim_network;
constexpr std::uint16_t https_port = 443;

crypto::hmac_drbg make_drbg(random::seeded_source& s) {
  auto d = crypto::hmac_drbg::instantiate({.entropy = random::entropy_ref(s)});
  VTR_ASSERT(d.has_value());
  return std::move(*d);
}

// The examples' credentials and the deterministic generators of both sides.
struct keys {
  explicit keys(std::uint64_t seed) : ce(seed), se(seed + 1) {}
  random::seeded_source ce, se;
  crypto::hmac_drbg cd = make_drbg(ce), sd = make_drbg(se);
  example::fixed_clock clock;
  std::vector<std::byte> leaf = example::unhex(example::leaf_hex);
  std::vector<std::byte> root = example::unhex(example::root_hex);
  std::span<const std::byte> chain[1] = {leaf};
  https_app::signer key = *https_app::signer::from_private(example::leaf_key());
  x509::certificate anchors[1] = {*x509::parse_trust_anchor(root)};
  https_app::auth_t auth{anchors};
};

task<void> client(net::stack& st, network& n, https_app::slot& sl, buffer_pool& pool,
                  const tls::client_config<https_app::provider, https_app::auth_t>& cfg,
                  std::string_view body, https_app::exchange_result* out, bool* connected,
                  [[maybe_unused]] std::string* alpn) {
  auto s = co_await net::legacy::tcp_connect(st, {net::testing::addr(1), https_port});
  if (!s)
    co_return;
  *connected = true;
#ifdef HTTPS_H2
  co_await https_app::exchange_h2(std::move(*s), sl, n.ex, pool, cfg, "server.test", body, out,
                                  alpn);
#else
  co_await https_app::exchange(std::move(*s), sl, n.ex, pool, cfg, "server.test", body, out);
#endif
}

#ifdef HTTPS_H2
// An HTTP/2 client that opens `streams` POST requests whose bodies never come (HEADERS
// without END_STREAM), then holds the connection until `*release`: each such stream holds
// one of the server's conn_pool buffers, up to max_request_buffers.
task<void> uploader(net::stack& st, network& n, https_app::slot& sl,
                    const tls::client_config<https_app::provider, https_app::auth_t>& cfg,
                    std::uint32_t streams, bool* holding, const bool* release) {
  auto s = co_await net::legacy::tcp_connect(st, {net::testing::addr(1), https_port});
  if (!s)
    co_return;
  using conn_t = tls::client<https_app::provider>;
  conn_t conn(cfg, sl.storage);
  tls::stream_state<conn_t, net::tcp_stream> ts(conn, std::move(*s), sl.spans());
  // Awaited into a local: in `co_await ... && conn.alpn() == "h2"`, GCC 13 and 14 build
  // the right operand's string_views before the await, so the ALPN read was the one from
  // before the handshake (research/gcc-coawait-operands.md).
  const bool shaken = co_await https_app::handshake_ended(ts);
  if (shaken && conn.alpn() == "h2") {
    std::vector<std::byte> out;
    const auto put = [&](std::string_view b) {
      for (const char c : b)
        out.push_back(static_cast<std::byte>(c));
    };
    const auto frame = [&](std::uint8_t type, std::uint8_t flags, std::uint32_t id,
                           std::string_view payload) {
      const auto len = static_cast<std::uint32_t>(payload.size());
      out.push_back(static_cast<std::byte>(len >> 16));
      out.push_back(static_cast<std::byte>(len >> 8));
      out.push_back(static_cast<std::byte>(len));
      out.push_back(static_cast<std::byte>(type));
      out.push_back(static_cast<std::byte>(flags));
      for (int sh = 24; sh >= 0; sh -= 8)
        out.push_back(static_cast<std::byte>(id >> sh));
      put(payload);
    };
    put("PRI * HTTP/2.0\r\n\r\nSM\r\n\r\n");
    frame(4, 0, 0, {}); // SETTINGS
    frame(4, 1, 0, {}); // the ACK of the server's
    // :method POST, :scheme https, :path /, :authority server.test (literal, not indexed)
    const std::string_view head = "\x83\x87\x84\x01\x0bserver.test";
    for (std::uint32_t i = 0; i < streams; ++i)
      frame(1, 4, 1 + 2 * i, head); // HEADERS, END_HEADERS, no END_STREAM
    auto h = https_app::legacy_handle(ts);
    lease l = lease::borrow(std::span(out));
    l.set_region(0, static_cast<std::uint32_t>(out.size()));
    const auto w = co_await io::write_all(h, std::move(l), {}, io::write_option::flush);
    *holding = w.status.has_value();
    while (!*release)
      (void)co_await io::pause_until(n.ex, n.ex.now() + time::milliseconds(10), {});
  }
  ts.close();
  co_await ts.quiesce();
}
#endif

struct outcome {
  bool finished = false, connected = false;
  https_app::exchange_result r;
  std::uint64_t handshakes = 0, connections = 0, h2_connections = 0;
  std::uint64_t retransmissions = 0, out_of_order = 0;
  bool slots_free = false;
  std::string alpn; // what the client's handshake selected (HTTPS_H2)
  std::uint64_t uploads_refused = 0, no_buffer = 0;
  std::uint64_t refused = 0; // the server's ctx.refused
};

// `upload_streams` (HTTPS_H2): first another connection opens that many POST streams whose
// bodies never come and holds them while the client's exchange runs. `hold_slots`: every
// server slot is taken before the client connects (given back at the end).
outcome run(std::uint64_t seed, sim::link_config link, std::size_t body_size,
            [[maybe_unused]] std::uint32_t upload_streams = 0, bool hold_slots = false) {
  // The pools, slots and contexts outlive the network, whose stacks hold leases until
  // they go.
  constexpr std::size_t slot_count = 2;
#ifdef HTTPS_H2
  // The client's HTTP/2 buffers hold a frame of 16384 octets and its header.
  fixed_buffer_pool<32768, 8> client_pool;
#else
  fixed_buffer_pool<16384, 8> client_pool;
#endif
  // The server's, shared by HTTP/1.1 and HTTP/2 (https.cpp's): one per slot and the spare
  // ones an HTTP/2 connection takes for its output and its request bodies.
  constexpr std::size_t spare_buffers = 8;
  fixed_buffer_pool<16384, slot_count + spare_buffers> conn_pool;
  fixed_buffer_pool<4096, 8> resp_pool;
  static https_app::slots<slot_count> server_slots;
  static https_app::slot client_slot;
  [[maybe_unused]] static https_app::slot upload_slot; // HTTPS_H2's uploader
  keys k(seed);
  https_app::server_context ctx{.tls = {.random = k.sd,
                                        .clock = tls::clock_ref(k.clock),
                                        .certificates = k.chain,
                                        .key = k.key},
                                .http = {},
                                .stats = {},
                                .conn_pool = &conn_pool,
                                .resp_pool = &resp_pool};
  tls::client_config<https_app::provider, https_app::auth_t> ccfg{.random = k.cd,
                                                                  .clock = tls::clock_ref(k.clock),
                                                                  .authenticator = k.auth,
                                                                  .server_name = "server.test"};
#ifdef HTTPS_H2
  https_app::h2_server h2;
  https_app::h2_server* h2_ptr = &h2;
  ctx.tls.alpn = https_app::server_alpn_h2;
  ccfg.alpn = https_app::client_alpn_h2;
#else
  https_app::no_h2* h2_ptr = nullptr;
#endif
  io::cancel_source stop;
  outcome out;
  {
    network n(seed, link);
    auto& server = n.add_host(1);
    auto& client_host = n.add_host(2);
    auto l = net::legacy::tcp_listen(server.net, https_port);
    REQUIRE(l.has_value());
    n.ex.spawn(https_app::serve(*l, n.ex, n.ex, server_slots, ctx, stop.token(), h2_ptr));
    https_app::slot* held[slot_count] = {};
    if (hold_slots) {
      for (auto*& one : held)
        one = server_slots.take();
    }
    std::string body(body_size, '\0');
    for (std::size_t i = 0; i < body.size(); ++i)
      body[i] = static_cast<char>('a' + i % 26);
    [[maybe_unused]] bool holding = false, release = false;
#ifdef HTTPS_H2
    if (upload_streams > 0) {
      n.ex.spawn(
          uploader(client_host.net, n, upload_slot, ccfg, upload_streams, &holding, &release));
      // Until the server has taken what the uploader's streams can hold.
      REQUIRE(n.run_until([&] { return holding && h2.stats.requests >= upload_streams; },
                          time::seconds(60)));
      out.uploads_refused = h2.stats.refused_no_buffer;
    }
#endif
    out.finished = n.run(client(client_host.net, n, client_slot, client_pool, ccfg, body, &out.r,
                                &out.connected, &out.alpn),
                         time::seconds(600));
    release = true;
    for (auto* one : held)
      if (one != nullptr)
        one->busy = false;
    // The server sees the client's close_notify and FIN, ends its connection and frees
    // the slot.
    (void)n.run_until([&] { return server_slots.in_use() == 0; }, time::seconds(120));
    out.slots_free = server_slots.in_use() == 0;
    for (const auto* h : {&server, &client_host}) {
      out.retransmissions += h->net.stats().tcp_retransmissions;
      out.out_of_order += h->net.stats().tcp_out_of_order;
    }
    stop.request_cancel();
    (void)n.run_until([&] { return n.ex.stats().live_tasks == 0; }, time::seconds(120));
  }
  out.handshakes = ctx.handshakes;
  out.h2_connections = ctx.h2_connections;
  out.refused = ctx.refused;
#ifdef HTTPS_H2
  out.connections = h2.stats.connections;
  out.no_buffer = h2.stats.no_buffer;
#else
  out.connections = ctx.stats.connections;
#endif
  return out;
}

void check(const outcome& o, std::size_t body_size) {
  CHECK(o.finished);
  CHECK(o.connected);
  CHECK(o.r.handshake);
  CHECK(o.r.ok);
  CHECK_EQ(o.r.first_status, 200);
  CHECK(o.r.first == "hello GET /first 0");
  CHECK_EQ(o.r.second_status, 200);
  CHECK(o.r.second == "hello POST /second " + std::to_string(body_size));
  CHECK(o.r.clean_close);
  CHECK_EQ(o.handshakes, 1u);
  CHECK_EQ(o.connections, 1u);
  CHECK(o.slots_free);
#ifdef HTTPS_H2
  CHECK(o.alpn == "h2"); // RFC 9113 3.2: HTTP/2 over TLS is chosen by ALPN
  CHECK_EQ(o.h2_connections, 1u);
#else
  CHECK_EQ(o.h2_connections, 0u);
#endif
}

} // namespace

TEST_CASE("https-sim: a handshake and two requests on one connection over the native stack") {
  check(run(1, {}, 12), 12);
}

// A body of several TCP segments and records, so loss and reordering hit the TLS records
// in flight; TCP delivers them whole and in order, and TLS opens each.
TEST_CASE("https-sim: the exchange completes under loss, duplication and reordering") {
  std::uint64_t faults = 0;
  for (std::uint64_t seed = 1; seed <= 4; ++seed) {
    sim::link_config link;
    link.loss = 0.05;
    link.duplicate = 0.05;
    link.jitter = time::microseconds(300);
    const auto o = run(300 + seed, link, 12000);
    std::printf("seed %llu: finished %d ok %d, %llu retransmissions, %llu out of order\n",
                static_cast<unsigned long long>(seed), o.finished ? 1 : 0, o.r.ok ? 1 : 0,
                static_cast<unsigned long long>(o.retransmissions),
                static_cast<unsigned long long>(o.out_of_order));
    check(o, 12000);
    faults += o.retransmissions + o.out_of_order;
  }
  CHECK(faults > 4);
}

TEST_CASE("https-sim: a connection with no slot free is closed at once and counted") {
  // The accept loop's policy: no TLS memory for the connection, so it is refused at once
  // (decision 0124), never queued until a slot frees.
  const auto o = run(11, {}, 12, 0, true);
  CHECK(o.finished); // the client's exchange ends: the server closed it
  CHECK(o.connected);
  CHECK(!o.r.handshake);
  CHECK_EQ(o.refused, 1u);
  CHECK_EQ(o.handshakes, 0u);
  CHECK(o.slots_free); // the held slots given back, none leaked
}

#ifdef HTTPS_H2
TEST_CASE("https-sim: a connection holding request bodies leaves a new connection its buffers") {
  // HTTP/1.1 and HTTP/2 share the server's pool, and an HTTP/2 connection takes a buffer
  // per request body it holds, up to max_request_buffers. The uploader asks for more bodies
  // than that and holds them; the pool's spare buffers still leave the next connection its
  // input, output and body buffers, without waiting for one.
  const std::uint32_t most = http2::server_config{}.max_request_buffers;
  const auto o = run(7, {}, 12, most + 2);
  CHECK(o.finished);
  CHECK(o.r.handshake);
  CHECK(o.r.ok);
  CHECK_EQ(o.r.second_status, 200);
  CHECK(o.r.second == "hello POST /second 12");
  CHECK_EQ(o.handshakes, 2u);
  CHECK_EQ(o.connections, 2u);
  CHECK_EQ(o.no_buffer, 0u);
  CHECK_EQ(o.uploads_refused, 2u); // past max_request_buffers: REFUSED_STREAM, retryable
  CHECK(o.slots_free);
}
#endif
