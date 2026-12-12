// The simulated twin of the HTTPS example: https_app's server and client exchange over the
// native TCP/IP stack on two simulated hosts, with fixed seeds, loss, duplication and
// reordering. The TLS records cross a lossy link inside TCP; the handshake, both requests
// and close_notify must arrive whole.
#include "credentials.hpp"
#include "https_app.hpp"
#include "sim_network.hpp"

#include <cstdio>
#include <string>
#include <vtr/random/entropy.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;

namespace {

using network = net::testing::basic_sim_network<1024>;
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
                  std::string_view body, https_app::exchange_result* out, bool* connected) {
  auto s = co_await st.tcp_connect({net::testing::addr(1), https_port});
  if (!s)
    co_return;
  *connected = true;
  co_await https_app::exchange(std::move(*s), sl, n.ex, pool, cfg, "server.test", body, out);
}

struct outcome {
  bool finished = false, connected = false;
  https_app::exchange_result r;
  std::uint64_t handshakes = 0, connections = 0;
  std::uint64_t retransmissions = 0, out_of_order = 0;
  bool slots_free = false;
};

outcome run(std::uint64_t seed, sim::link_config link, std::size_t body_size) {
  // The pools, slots and contexts outlive the network, whose stacks hold leases until
  // they go.
  fixed_buffer_pool<16384, 8> client_pool, conn_pool;
  fixed_buffer_pool<4096, 8> resp_pool;
  static https_app::slots<2> server_slots;
  static https_app::slot client_slot;
  keys k(seed);
  https_app::server_context ctx{.tls = {.random = k.sd,
                                        .clock = tls::clock_ref(k.clock),
                                        .certificates = k.chain,
                                        .key = k.key},
                                .http = {},
                                .stats = {},
                                .conn_pool = &conn_pool,
                                .resp_pool = &resp_pool};
  const tls::client_config<https_app::provider, https_app::auth_t> ccfg{
      .random = k.cd,
      .clock = tls::clock_ref(k.clock),
      .authenticator = k.auth,
      .server_name = "server.test"};
  io::cancel_source stop;
  outcome out;
  {
    network n(seed, link);
    auto& server = n.add_host(1);
    auto& client_host = n.add_host(2);
    auto l = server.net.tcp_listen(https_port);
    REQUIRE(l.has_value());
    n.ex.spawn(https_app::serve(*l, n.ex, n.ex, server_slots, ctx, stop.token()));
    std::string body(body_size, '\0');
    for (std::size_t i = 0; i < body.size(); ++i)
      body[i] = static_cast<char>('a' + i % 26);
    out.finished = n.run(
        client(client_host.net, n, client_slot, client_pool, ccfg, body, &out.r, &out.connected),
        time::seconds(600));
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
  out.connections = ctx.stats.connections;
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
