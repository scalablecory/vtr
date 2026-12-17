// The TLS build's twin's scenarios (twin.hpp, VTR_WEB_APP_SIM_HTTPS: m1_sim_https): both
// ports through the link faults, a flood on either port, and the M4 reviews' findings.
#include "twin.hpp"

#ifndef VTR_WEB_APP_SIM_HTTPS
#error "https.cpp is the TLS build's twin (m1_sim_https): build it with VTR_WEB_APP_SIM_HTTPS"
#endif

using namespace m1_sim;

namespace {
void report_https(const sim_world& w, const char* name) {
  const auto& b = w.app->tls->server.budget();
  const auto& s = w.app->tls->server.stats();
  std::fprintf(stderr,
               "  %s: https sessions ok %llu, failed %llu, refused %llu, gave up %llu; served "
               "%u of %u; handshakes %llu (failed %llu); peak plain %u, tls %u; refused "
               "plain %llu, tls %llu\n",
               name, static_cast<unsigned long long>(w.sh.tls_ok),
               static_cast<unsigned long long>(w.sh.tls_failed),
               static_cast<unsigned long long>(w.sh.tls_refused),
               static_cast<unsigned long long>(w.sh.tls_gave_up), w.tls_clients_served(),
               w.tls_clients_total(), static_cast<unsigned long long>(s.handshakes),
               static_cast<unsigned long long>(s.handshake_failures), b.peak[0], b.peak[1],
               static_cast<unsigned long long>(b.refused[0]),
               static_cast<unsigned long long>(b.refused[1]));
}

// Both ports at once through the link faults: the plain clients on port 80 and the HTTPS
// clients on 443 are all served, DHCP renews and mDNS answers, with a link flap mid-way.
// Each row is its own test case (and ctest test), as the plain twin's; no vouched row.
void https_fault_matrix(fault f) {
  const fault_row r = fault_matrix_row(f);
  const auto i = static_cast<std::uint64_t>(f);
  world_cfg c;
  c.seed = 41 + i - (f > fault::vouched ? 1 : 0); // the seeds of the rows run together
  c.link = r.link;
  c.lease_seconds = 300;
  c.clients = {minutes(3), minutes(10), instant{seconds(60).ns}};
  sim_world w(c);
  w.start();
  w.run_for(minutes(12));
  w.flap(seconds(30));
  w.run_for(minutes(12));
  w.report(r.name);
  report_https(w, r.name);
  const auto& b = w.app->tls->server.budget();
  CHECK_EQ(w.spins, 0u);
  CHECK(w.app->dhcp->current() == dhcp::state::bound);
  CHECK(w.server_stats.renewals >= 5u);
  CHECK(w.sh.resolved >= 3u);
  CHECK_EQ(w.sh.wrong_answers, 0u);
  CHECK_EQ(w.clients_served(), w.clients_total());
  CHECK_EQ(w.sh.gave_up, 0u);
  CHECK_EQ(w.tls_clients_served(), w.tls_clients_total());
  CHECK_EQ(w.sh.tls_gave_up, 0u);
  CHECK(w.app->tls->server.stats().handshakes >= w.sh.tls_ok);
  CHECK(b.peak[0] + b.peak[1] > 0u);
  CHECK_EQ(w.app->a->frame_storage.fallbacks(), 0u);
  CHECK_EQ(w.app->link_events, 2u);
}
} // namespace

TEST_CASE("m1-sim https fault matrix: clean link") { https_fault_matrix(fault::clean); }
TEST_CASE("m1-sim https fault matrix: loss") { https_fault_matrix(fault::loss); }
TEST_CASE("m1-sim https fault matrix: duplication") { https_fault_matrix(fault::duplicate); }
TEST_CASE("m1-sim https fault matrix: corruption") { https_fault_matrix(fault::corrupt); }
TEST_CASE("m1-sim https fault matrix: jitter") { https_fault_matrix(fault::jitter); }
TEST_CASE("m1-sim https fault matrix: every fault") { https_fault_matrix(fault::all); }

// The budget: a flood of silent connections on one port holds at most total - reserve
// (24) of the 32 connections, and the other port's clients are all served meanwhile;
// then the same the other way round. /stats reports both listeners.
TEST_CASE("m1-sim https: a flood on either port does not starve the other") {
  world_cfg c;
  c.seed = 51;
  c.attacker_hosts = 2;
  c.lease_seconds = 3600;
  c.resolve_every = seconds(30); // the clients start once the resolver has the address
  c.clients = {minutes(1), minutes(3), instant{seconds(30).ns}};
  // 200 plain clients (150 under ASan) and 40 HTTPS ones. Each flood: two minutes, long
  // enough to hold its share and be refused past it; 30 silent connections (26 under
  // ASan: each one past the 24 is refused and reopened five times a second, the flood's
  // cost), with two minutes between and four before (one and two under ASan).
  c.clients_per_host = sanitized ? 15 : 20;
  const duration flood = minutes(2);
  const unsigned hogs = sanitized ? 26 : 30;
  const duration rest = sanitized ? minutes(1) : minutes(2);
  sim_world w(c);
  w.start();
  w.run_for(sanitized ? minutes(2) : minutes(4));
  const auto& b = w.app->tls->server.budget();
  const unsigned plain_before = w.clients_served(), tls_before = w.tls_clients_served();

  // Port 443 flooded: `hogs` silent connections (more than it may hold), re-opened as the
  // handshake deadline or the budget closes them; the HTTPS clients rest, the plain ones
  // carry on.
  w.sh.tls_paused = true;
  const auto ok0 = w.sh.ok, failed0 = w.sh.failed, refused0 = w.sh.refused;
  w.start_hogs(443, hogs);
  w.run_for(flood);
  const unsigned tls_held = b.active[1];
  const auto plain_ok = w.sh.ok - ok0;
  const auto plain_failed = w.sh.failed - failed0 + w.sh.refused - refused0;
  const auto tls_refused = b.refused[1];
  w.stop_hogs();
  w.sh.tls_paused = false;
  w.run_for(rest);

  // Port 80 flooded: the plain clients rest, the HTTPS ones carry on.
  w.sh.paused = true;
  const auto tok0 = w.sh.tls_ok, tfailed0 = w.sh.tls_failed + w.sh.tls_refused;
  const auto plain_refused0 = b.refused[0];
  w.start_hogs(80, hogs);
  w.run_for(flood);
  const unsigned plain_held = b.active[0];
  const auto tls_ok = w.sh.tls_ok - tok0;
  const auto tls_failed = w.sh.tls_failed + w.sh.tls_refused - tfailed0;
  const auto plain_refused = b.refused[0] - plain_refused0;
  w.stop_hogs();
  w.sh.paused = false;
  w.run_for(rest);

  std::string stats;
  w.n->ex.spawn(fetch(*w.n, w.n->hosts[2]->net, *w.client_pools[0], addr(50), "/stats", stats));
  w.run_for(seconds(5));
  w.report("flood");
  report_https(w, "flood");
  std::fprintf(stderr,
               "  443 flooded: %u TLS held, plain ok %llu failed %llu; 80 flooded: %u plain "
               "held, https ok %llu failed %llu; hogs opened %llu\n",
               tls_held, static_cast<unsigned long long>(plain_ok),
               static_cast<unsigned long long>(plain_failed), plain_held,
               static_cast<unsigned long long>(tls_ok), static_cast<unsigned long long>(tls_failed),
               static_cast<unsigned long long>(w.hogs_opened));
  CHECK(plain_before > 0u);
  CHECK(tls_before > 0u);
  // The flood took all it may, and no more.
  CHECK_EQ(tls_held, web_app::max_https_connections);
  CHECK_EQ(plain_held, web_app::max_http_connections - web_app::listener_reserve);
  CHECK_EQ(b.peak[1], web_app::max_https_connections);
  CHECK(b.peak[0] <= web_app::max_http_connections - web_app::listener_reserve);
  CHECK(tls_refused > 0u);
  CHECK(plain_refused > 0u);
  // The other port was served throughout.
  CHECK(plain_ok > 100u);
  CHECK_EQ(plain_failed, 0u);
  CHECK(tls_ok > 20u);
  CHECK_EQ(tls_failed, 0u);
  CHECK_EQ(w.sh.gave_up, 0u);
  CHECK_EQ(w.sh.tls_gave_up, 0u);
  CHECK_EQ(w.spins, 0u);
  CHECK_EQ(w.app->a->frame_storage.fallbacks(), 0u);
  CHECK_EQ(w.app->tls->server.slots_in_use(), 0u);
  for (const char* key : {"\nhttps.handshakes ", "\nhttps.tls_peak 24 peak\n",
                          "\nhttps.plain_refused ", "\nhttps.slots_in_use "})
    CHECK(stats.find(key) != stats.npos);
}

// --- the M4 review's findings (plan/reviews/2026-12-12-m4-web-app-https.md) --------------
namespace {
// A peer that completes the handshake and then vanishes: its host stops receiving at once,
// before the server's FIN (a refusal, or the handshake deadline) can arrive, so nothing the
// server sends it is acknowledged again.
task<void> vanishing_peer(network& n, network::host_type& h, io::ipv4_address server,
                          std::uint16_t port, unsigned* opened, io::cancel_token stop) {
  auto s = co_await net::legacy::tcp_connect(h.net, {server, port}, stop);
  if (!s)
    co_return;
  ++*opened;
  h.stop.request_cancel(); // deaf from now on
  (void)co_await n.ex.sleep_for(hours(1), stop);
}
task<void> browse_once(network& n, net::stack& st, const char* type, std::uint16_t port,
                       int* result) {
  auto sock = st.udp_bind(0);
  fixed_buffer_pool<2048, 4> pool;
  *result = co_await browse(n, sock, pool, 0x4242, type, port) ? 1 : 0;
}
} // namespace

// Review M4R-1: peers that complete the handshake on one port and then stop acknowledging.
// Every connection the server closes (refused over the budget, or at the handshake deadline
// or idle timeout) waits in FIN-WAIT-1 for an ACK that never comes; 56 of them filled the
// native stack's table of 48 and took the other port down for about 5.5 minutes. The stack
// now resets such closed connections when the table is full (decision 0064), so the other
// port is served throughout: 443 against 80, then 80 against 443.
TEST_CASE("m1-sim https: peers that vanish after the handshake on one port do not take the "
          "other's connections") {
  constexpr unsigned wave = 56; // more than the table's 48
  world_cfg c;
  c.seed = 51;
  c.attacker_hosts = 2 * wave; // each goes deaf after its one connection
  c.lease_seconds = 3600;
  c.resolve_every = seconds(30);
  c.clients = {minutes(1), minutes(3), instant{seconds(30).ns}};
  c.clients_per_host = 20; // 200 plain clients, 40 HTTPS ones
  // Each port's measured window: two minutes with the table full of the other's peers.
  const duration window = minutes(2);
  sim_world w(c);
  w.sh.tls_paused = true; // the HTTPS clients start with their port's window
  w.start();
  w.run_for(minutes(4));
  const auto server = w.app->st->interface().address;
  unsigned opened[2]{};
  io::cancel_source peers;
  auto vanish = [&](unsigned first, std::uint16_t port, unsigned* count) {
    for (unsigned i = first; i < first + wave; ++i) {
      w.n->ex.spawn(vanishing_peer(*w.n, *w.n->hosts[2 + client_hosts + i], server, port, count,
                                   peers.token()));
      w.run_for(milliseconds(200));
    }
  };

  // 443: the HTTPS clients rest, the plain ones carry on.
  vanish(0, 443, &opened[0]);
  w.run_for(seconds(30)); // past the handshake deadline: every one is closed by the server
  const auto ok0 = w.sh.ok, failed0 = w.sh.failed + w.sh.refused;
  w.run_for(window);
  const auto plain_ok = w.sh.ok - ok0;
  const auto plain_failed = w.sh.failed + w.sh.refused - failed0;
  const auto reset_443 = w.app->st->stats().tcp_orphans_reset;
  w.report_connections();
  w.sh.tls_paused = false;

  // 80: the plain clients rest, the HTTPS ones carry on.
  w.sh.paused = true;
  w.run_for(minutes(1));
  vanish(wave, 80, &opened[1]);
  w.run_for(seconds(90)); // past HTTP's idle timeout
  const auto tok0 = w.sh.tls_ok, tfailed0 = w.sh.tls_failed + w.sh.tls_refused;
  w.run_for(window);
  const auto tls_ok = w.sh.tls_ok - tok0;
  const auto tls_failed = w.sh.tls_failed + w.sh.tls_refused - tfailed0;
  w.sh.paused = false;
  peers.request_cancel();
  w.run_for(seconds(5));
  const auto& ns = w.app->st->stats();
  std::fprintf(stderr,
               "  vanishing peers: 443 opened %u, plain ok %llu failed %llu (orphans reset %llu); "
               "80 opened %u, https ok %llu failed %llu (orphans reset %llu); table %zu of %zu\n",
               opened[0], static_cast<unsigned long long>(plain_ok),
               static_cast<unsigned long long>(plain_failed),
               static_cast<unsigned long long>(reset_443), opened[1],
               static_cast<unsigned long long>(tls_ok), static_cast<unsigned long long>(tls_failed),
               static_cast<unsigned long long>(ns.tcp_orphans_reset),
               w.app->st->connections_in_use(), native_limits.connections);
  report_https(w, "vanishing peers");
  CHECK(opened[0] >= wave - 8); // the last few may meet a full table and a cookie
  CHECK(opened[1] >= wave - 8);
  CHECK(plain_ok > 100u);
  CHECK_EQ(plain_failed, 0u);
  CHECK(tls_ok > 20u);
  CHECK_EQ(tls_failed, 0u);
  CHECK(reset_443 > 0u); // the table did fill, and the closed connections made way
  CHECK(ns.tcp_orphans_reset > reset_443);
  CHECK_EQ(w.spins, 0u);
}

// --- the M4 re-review's findings (plan/reviews/2026-12-12-m4-rereview.md) ------------------
namespace {
// Reads what the server sends a few bytes at a time (its host's receive buffer is tiny, so
// the window it advertises is too), once a second, acknowledging as it reads: a slow but
// live reader. Ends at the server's FIN or reset.
task<void> read_slowly(network& n, net::legacy::tcp_stream s, buffer_pool& pool,
                       io::cancel_token stop) {
  for (;;) {
    if (!co_await n.ex.sleep_for(seconds(1), stop))
      break;
    auto c = co_await s.read(pool.try_acquire(), stop);
    if (!c.status || *c.status == 0)
      break;
  }
  s.close();
}
// Review M4RR-1: a TLS peer that sends a ClientHello and reads the server's first flight
// slowly (read_slowly). The server closes it at the handshake deadline with most of the
// flight unsent. It opens another every 10 s and keeps reading the old ones.
task<void> slow_tls_peer(network& n, net::stack& st, buffer_pool& pool, client_slot& sl,
                         const tls_client_config& cfg, io::ipv4_address server, unsigned* opened,
                         io::cancel_token stop, io::cancel_token stop_reading) {
  while (!stop.requested()) {
    if (auto s = co_await net::legacy::tcp_connect(st, {server, 443}, stop)) {
      tls::client<web_app::tls_provider> conn(cfg, sl.storage);
      const auto hello = conn.start(sl.out);
      lease l = pool.try_acquire();
      if (hello && !l.empty()) {
        std::memcpy(l.append(static_cast<std::uint32_t>(*hello)).data(), sl.out.data(), *hello);
        if ((co_await s->write(std::move(l), stop)).status) {
          ++*opened;
          n.ex.spawn(read_slowly(n, std::move(*s), pool, stop_reading));
        }
      }
    }
    if (!co_await n.ex.sleep_for(seconds(10), stop))
      co_return;
  }
}
} // namespace

// Review M4RR-1: 48 TLS peers (the table's size) with a 32-byte receive buffer, each opening
// a connection every 10 s and reading slowly. Every connection the server closes at the
// handshake deadline drains its flight at about 32 bytes a second for a minute; before the
// drain limit (decision 0065) those closed connections kept the native table full and both
// ports refused new clients. Now one closed longer than native_orphan_drain_limit ago is
// reset when the table needs its slot: plain clients are served throughout the attack, and
// both ports afterwards.
TEST_CASE("m1-sim https: peers that read the server's flight slowly after it closes do not "
          "take the table") {
  constexpr unsigned peers_n = 48;
  world_cfg c;
  c.seed = 53;
  c.attacker_hosts = peers_n;
  c.attacker_rx_buffer = 32;
  c.lease_seconds = 3600;
  c.resolve_every = seconds(30);
  c.clients = {minutes(1), minutes(3), instant{seconds(30).ns}};
  // 500 plain clients and 60 HTTPS ones; the attack measured for 30 s after 30 s of
  // closes and drains, and both ports for 90 s after it, from two minutes in. Under ASan
  // 1,200 plain and 80 HTTPS clients (the same sessions in shorter windows), from 40 s
  // in, 15 s and 15 s of attack and 45 s after.
  c.clients_per_host = sanitized ? 120 : 50;
  c.tls_clients_per_host = sanitized ? 8 : 6;
  const duration start = sanitized ? seconds(40) : minutes(2);
  const duration settle = sanitized ? seconds(15) : seconds(30);
  const unsigned attacked_seconds = sanitized ? 15 : 30;
  const duration after = sanitized ? seconds(45) : seconds(90);
  sim_world w(c);
  // Port 443 under attack; the HTTPS clients rest until it ends (the budget refuses them
  // while the attackers hold its TLS share: the flood tests cover that), the plain ones
  // carry on.
  w.sh.tls_paused = true;
  w.start();
  w.run_for(start);
  const auto server = w.app->st->interface().address;
  unsigned opened = 0;
  io::cancel_source attack, readers;
  std::vector<std::unique_ptr<client_slot>> slots;
  for (unsigned i = 0; i < peers_n; ++i) {
    slots.push_back(std::make_unique<client_slot>());
    w.n->ex.spawn(slow_tls_peer(*w.n, w.n->hosts[2 + client_hosts + i]->net, *w.attacker_pools[i],
                                *slots.back(), w.tls_side->cfg, server, &opened, attack.token(),
                                readers.token()));
    w.run_for(milliseconds(200));
  }
  w.run_for(settle); // the first closes, and their drains, are under way
  const auto ok0 = w.sh.ok, failed0 = w.sh.failed + w.sh.refused;
  std::size_t table_attacked = 0; // the most the table held, sampled every second
  for (unsigned s = 0; s < attacked_seconds; ++s) {
    w.run_for(seconds(1));
    table_attacked = std::max(table_attacked, w.app->st->connections_in_use());
  }
  const auto plain_ok = w.sh.ok - ok0;
  const auto plain_failed = w.sh.failed + w.sh.refused - failed0;
  // The attackers stop opening connections but keep reading the old ones; both ports serve.
  attack.request_cancel();
  w.sh.tls_paused = false;
  w.run_for(seconds(10));
  const auto aok0 = w.sh.ok, afailed0 = w.sh.failed + w.sh.refused;
  const auto tok0 = w.sh.tls_ok, tfailed0 = w.sh.tls_failed + w.sh.tls_refused;
  w.run_for(after);
  const auto after_ok = w.sh.ok - aok0, after_failed = w.sh.failed + w.sh.refused - afailed0;
  const auto tls_ok = w.sh.tls_ok - tok0;
  const auto tls_failed = w.sh.tls_failed + w.sh.tls_refused - tfailed0;
  readers.request_cancel();
  w.run_for(seconds(5));
  const auto& ns = w.app->st->stats();
  std::fprintf(stderr,
               "  slow readers: opened %u; under attack plain ok %llu failed %llu, table %zu; "
               "after: plain ok %llu failed %llu, https ok %llu failed %llu; orphans reset %llu\n",
               opened, static_cast<unsigned long long>(plain_ok),
               static_cast<unsigned long long>(plain_failed), table_attacked,
               static_cast<unsigned long long>(after_ok),
               static_cast<unsigned long long>(after_failed),
               static_cast<unsigned long long>(tls_ok), static_cast<unsigned long long>(tls_failed),
               static_cast<unsigned long long>(ns.tcp_orphans_reset));
  report_https(w, "slow readers");
  CHECK(opened > peers_n);
  CHECK_EQ(table_attacked, native_limits.connections); // the attack did fill the table
  CHECK(plain_ok > 100u);
  CHECK_EQ(plain_failed, 0u);
  CHECK(after_ok > 100u);
  CHECK_EQ(after_failed, 0u);
  CHECK(tls_ok > 20u);
  CHECK_EQ(tls_failed, 0u);
  CHECK(ns.tcp_orphans_reset > 0u); // the table did fill, and the slow drains made way
  CHECK_EQ(w.spins, 0u);
}

namespace {
// One GET on port 80; *result: 1 a response read to the end, 2 the read failed (a reset).
task<void> probe_reject(network& n, net::stack& st, buffer_pool& pool, io::ipv4_address server,
                        int* result, std::string* got) {
  io::cancel_source src;
  exec::executor::deadline dl(n.ex, src, n.ex.now() + seconds(10));
  auto s = co_await net::legacy::tcp_connect(st, {server, 80}, src.token());
  if (!s) {
    *result = 3;
    co_return;
  }
  static constexpr std::string_view req = "GET / HTTP/1.1\r\nHost: vtr.local\r\n\r\n";
  lease l = pool.try_acquire();
  std::memcpy(l.append(static_cast<std::uint32_t>(req.size())).data(), req.data(), req.size());
  (void)co_await io::write_all(*s, std::move(l), src.token());
  for (;;) {
    auto c = co_await s->read(pool.try_acquire(), src.token());
    if (!c.status) {
      *result = 2;
      co_return;
    }
    if (*c.status == 0)
      break;
    got->append(reinterpret_cast<const char*>(c.buffer.bytes().data()), c.buffer.size());
  }
  *result = 1;
}
} // namespace

// Review M4R-2: the TLS builds' accept loop closes a rejected plain connection gracefully
// (server_config::lingering_rejections, as http::serve does), so a client whose request
// has already arrived reads its 503 instead of a reset (RFC 9293 3.10.4).
TEST_CASE("m1-sim https: a plain client over the budget gets its 503, not a reset") {
  world_cfg c;
  c.seed = 51;
  c.attacker_hosts = 2;
  c.resolve_every = seconds(30);
  c.clients = {minutes(1), minutes(3), instant{seconds(30).ns}};
  c.clients_per_host = 10; // the probes are the test: 100 plain clients before them
  sim_world w(c);
  w.start();
  w.run_for(minutes(4));
  w.sh.paused = true;
  w.sh.tls_paused = true;
  w.run_for(minutes(1));
  w.start_hogs(80, 30);
  w.run_for(seconds(20));
  int resets = 0, answered = 0;
  for (int i = 0; i < 10; ++i) {
    int r = 0;
    std::string got;
    w.n->ex.spawn(probe_reject(*w.n, w.n->hosts[2]->net, *w.client_pools[0],
                               w.app->st->interface().address, &r, &got));
    w.run_for(seconds(2));
    resets += r == 2 ? 1 : 0;
    answered += r == 1 && got.starts_with("HTTP/1.1 503") ? 1 : 0;
  }
  std::fprintf(stderr, "  plain over the budget: %d answered 503, %d reset; plain active %u\n",
               answered, resets, w.app->tls->server.budget().active[0]);
  w.stop_hogs();
  CHECK_EQ(resets, 0);
  CHECK_EQ(answered, 10);
}

// Review M4R-8: DNS-SD advertises both services (m1_test.py checks it on the compositions).
TEST_CASE("m1-sim https: _https._tcp is advertised on port 443 beside _http._tcp") {
  world_cfg c;
  c.seed = 61;
  sim_world w(c);
  w.start();
  w.run_for(minutes(1));
  int http = -1, https = -1;
  w.n->ex.spawn(browse_once(*w.n, w.n->hosts[2]->net, "_http._tcp.local", 80, &http));
  w.run_for(seconds(5));
  w.n->ex.spawn(browse_once(*w.n, w.n->hosts[2]->net, "_https._tcp.local", 443, &https));
  w.run_for(seconds(5));
  CHECK_EQ(http, 1);
  CHECK_EQ(https, 1);
}

// Review M4R-5: a TLS connection that sends nothing is closed at the handshake deadline
// (the server's handshake_timeout, 10 s) and its slot and share of the budget freed; the
// flood test cannot show it (its silent peers are closed by the harness too).
TEST_CASE("m1-sim https: a silent TLS connection is closed at the handshake deadline") {
  world_cfg c;
  c.seed = 71;
  c.attacker_hosts = 1;
  c.resolve_every = seconds(30);
  c.clients = {minutes(1), minutes(3), instant{seconds(30).ns}};
  c.clients_per_host = 10;
  sim_world w(c);
  w.start();
  w.run_for(minutes(2));
  w.sh.paused = true;
  w.sh.tls_paused = true;
  w.run_for(minutes(1)); // the clients' sessions end
  const auto& srv = w.app->tls->server;
  const auto failures0 = srv.stats().handshake_failures;
  REQUIRE(srv.budget().active[1] == 0u);
  w.start_hogs(443, 1);
  w.run_for(seconds(1));
  CHECK_EQ(srv.budget().active[1], 1u);
  CHECK_EQ(srv.slots_in_use(), 1u);
  w.run_for(seconds(8)); // 9 s in: still waiting for a ClientHello
  CHECK_EQ(srv.budget().active[1], 1u);
  CHECK_EQ(srv.stats().handshake_failures, failures0);
  w.run_for(seconds(2)); // 11 s in: closed at 10 s (the hog then reconnects)
  CHECK_EQ(srv.stats().handshake_failures, failures0 + 1);
  CHECK_EQ(w.hogs_opened, 2u);
  w.stop_hogs();
  CHECK_EQ(srv.slots_in_use(), 0u);
  CHECK_EQ(srv.budget().active[1], 0u);
}

namespace {
// A heap that refuses every block: the TLS slot an admitted connection asks for.
void* refuse_take(void*, std::size_t, std::size_t) noexcept { return nullptr; }
} // namespace

// A TLS slot is taken from the heap when a connection is admitted and given back when it
// ends (decision 0113): a refused slot closes the connection at once, its share of the
// budget back and nothing held, and once the heap serves again a connection holds a slot
// and gives it back when it closes.
TEST_CASE("m1-sim https: a refused TLS slot closes the connection and leaks nothing") {
  world_cfg c;
  c.seed = 73;
  c.attacker_hosts = 1;
  c.resolve_every = seconds(30);
  c.clients = {minutes(1), minutes(3), instant{seconds(30).ns}};
  c.clients_per_host = 10;
  sim_world w(c);
  w.start();
  w.run_for(minutes(2));
  w.sh.paused = true;
  w.sh.tls_paused = true;
  w.run_for(minutes(1)); // the clients' sessions end
  const auto& srv = w.app->tls->server;
  REQUIRE(srv.budget().active[1] == 0u);
  CHECK_EQ(srv.slots_in_use(), 0u); // every slot the sessions held came back
  const auto refusals0 = srv.stats().slot_refusals;
  auto& heap = w.app->a->arena_pages;
  const auto take = heap.take;
  heap.take = &refuse_take;
  w.start_hogs(443, 1);
  w.run_for(seconds(1)); // each connection is closed as it is admitted; the hog reconnects
  heap.take = take;
  CHECK(srv.stats().slot_refusals > refusals0);
  CHECK_EQ(srv.slots_in_use(), 0u);
  w.run_for(seconds(1)); // the hog's next connection holds a slot
  CHECK_EQ(srv.slots_in_use(), 1u);
  CHECK_EQ(srv.budget().active[1], 1u);
  w.stop_hogs();
  w.run_for(seconds(1));
  CHECK_EQ(srv.slots_in_use(), 0u);
  CHECK_EQ(srv.budget().active[1], 0u);
}

namespace {
// Review M4R-9 (P10T-1 at M4's level): a client that completes the handshake, then asks
// for KeyUpdates (update_requested) and never reads, so the server's answers fill the
// client's receive window, the server's send ring and its TLS `out`; the server's read
// then waits for room in `out`.
task<void> key_update_flooder(network& n, net::stack& st, client_slot& sl,
                              const tls_client_config& cfg, io::ipv4_address server,
                              unsigned* connected, unsigned* sent, io::cancel_token stop) {
  auto s = co_await net::legacy::tcp_connect(st, {server, 443}, stop);
  if (!s)
    co_return;
  using conn_t = tls::client<web_app::tls_provider>;
  conn_t conn(cfg, sl.storage);
  tls::stream_state<conn_t, net::tcp_stream> state(
      conn, std::move(*s), tls::stream_buffers{.in = sl.in, .out = sl.out, .plain = sl.plain});
  bool shaken = false;
  try {
    shaken = co_await state.handshake(stop);
  } catch (const vtr::failure&) {
    shaken = false;
  }
  if (shaken) {
    ++*connected;
    // 1,100, or until nothing has left for a second. The answers, 26 bytes each, must be
    // more than the client's receive window (512 bytes, attacker_rx_buffer), the server's
    // send ring (16 KiB) and its `out` (8 KiB) hold: about 965. At 600 the server's read
    // never waits and the mutation dropping P10T-1's token survives; at 1,100 it is killed.
    for (int i = 0, stuck = 0; i < 1100 && stuck < 100 && !stop.requested();) {
      bool queued = false, failed = false;
      try {
        queued = state.update_key(true);
      } catch (const vtr::failure&) {
        failed = true; // the connection ended
      }
      if (queued) {
        ++i;
        ++*sent;
        stuck = 0;
        continue;
      }
      if (failed || !co_await n.ex.sleep_for(milliseconds(10), stop))
        break;
      ++stuck;
    }
    (void)co_await n.ex.sleep_for(hours(1), stop); // and never reads
  }
  state.close();
  co_await state.quiesce();
}
} // namespace

// 24 such clients take every HTTPS slot (3 under ASan); the server must still close each at
// its HTTP idle deadline (the read waiting for room in `out` honours its cancellation,
// P10T-1), so the slots come back while the clients are still there, and HTTPS is served
// again.
TEST_CASE("m1-sim https: clients that request KeyUpdates and never read do not hold the "
          "HTTPS slots") {
  world_cfg c;
  c.seed = 81;
  // Every HTTPS slot (24); under ASan, where a KeyUpdate costs about five times as much,
  // 3 of them (the same read waiting for room in `out`, in fewer connections).
  c.attacker_hosts = sanitized ? 3 : web_app::max_https_connections;
  c.attacker_rx_buffer = 512; // a small window: fewer KeyUpdates fill the path
  c.resolve_every = seconds(30);
  c.clients = {minutes(1), minutes(3), instant{seconds(30).ns}};
  // Plain clients beside the flood (100; 20 under ASan), HTTPS ones after it (40; 30).
  c.clients_per_host = sanitized ? 2 : 10;
  c.tls_clients_per_host = sanitized ? 3 : 4;
  sim_world w(c);
  w.sh.tls_paused = true; // until the flood has had its minute
  w.start();
  w.run_for(minutes(2));
  const auto server = w.app->st->interface().address;
  std::vector<std::unique_ptr<client_slot>> slots;
  unsigned connected = 0, sent = 0;
  io::cancel_source flood;
  for (unsigned i = 0; i < c.attacker_hosts; ++i) {
    slots.push_back(std::make_unique<client_slot>());
    w.n->ex.spawn(key_update_flooder(*w.n, w.n->hosts[2 + client_hosts + i]->net, *slots.back(),
                                     w.tls_side->cfg, server, &connected, &sent, flood.token()));
  }
  w.run_for(seconds(10));
  const auto& srv = w.app->tls->server;
  const unsigned held = srv.budget().active[1];
  // Past the HTTP idle timeout (30 s) and the stream's last send: every slot is back.
  w.run_for(seconds(60));
  const unsigned after = srv.budget().active[1], slots_after = srv.slots_in_use();
  w.sh.tls_paused = false;
  const auto tok0 = w.sh.tls_ok;
  w.run_for(minutes(2));
  const auto tls_ok = w.sh.tls_ok - tok0;
  std::fprintf(stderr,
               "  key update flood: %u connected, %u KeyUpdates asked, %u slots held at 10 s, %u "
               "(slots %u) at 70 s; https ok %llu after\n",
               connected, sent, held, after, slots_after, static_cast<unsigned long long>(tls_ok));
  // Review M4RR-6 (M4R-10): the frame pools with every TLS connection past its handshake
  // at once, each with an HTTP connection whose read waits for room in the TLS `out`,
  // beside the plain clients: every frame found a block of its class.
  const auto& fr = w.app->a->frame_storage;
  std::fprintf(stderr,
               "  key update flood frames: %zu allocated, largest %zu B, high water 512 B "
               "%zu/%zu, 1 KiB %zu/%zu, 4 KiB %zu/%zu, 16 KiB %zu/%zu, fallbacks %zu\n",
               fr.allocations(), fr.largest(), fr.pool<0>().high_water(), fr.pool<0>().block_count,
               fr.pool<1>().high_water(), fr.pool<1>().block_count, fr.pool<2>().high_water(),
               fr.pool<2>().block_count, fr.pool<3>().high_water(), fr.pool<3>().block_count,
               fr.fallbacks());
  flood.request_cancel();
  w.run_for(seconds(5));
  CHECK_EQ(fr.fallbacks(), 0u);
  CHECK_EQ(connected, c.attacker_hosts);
  CHECK_EQ(held, c.attacker_hosts);
  CHECK_EQ(after, 0u);
  CHECK_EQ(slots_after, 0u);
  CHECK(tls_ok > 20u);
  CHECK_EQ(w.spins, 0u);
}

// Review M4R-8: the configured key must be the leaf's (https_server refuses a mismatch at
// construction, the Linux builds at startup), and the compiled-in chain carries the
// intermediate after the leaf.
TEST_CASE("m1-sim https: the key must match the leaf certificate") {
  const auto chain = web_app::compiled_chain();
  REQUIRE(chain.size() == 2u);
  const auto compiled = web_app::tls_signer::from_private(web_app::compiled_key());
  REQUIRE(compiled.has_value());
  const web_app::tls_signer& key = *compiled;
  CHECK(web_host::key_matches_leaf(chain, key));
  std::array<std::byte, 32> d{};
  d[31] = std::byte{0x07};
  d[30] = std::byte{0x70};
  const auto other = web_app::tls_signer::from_private(d);
  REQUIRE(other.has_value());
  CHECK(!web_host::key_matches_leaf(chain, *other));
  // The intermediate first (a chain in the wrong order) is refused too.
  const std::span<const std::byte> reversed[] = {chain[1], chain[0]};
  CHECK(!web_host::key_matches_leaf(reversed, key));
  CHECK(!web_host::key_matches_leaf({}, key));
}
