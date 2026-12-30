// The simulated twin's scenarios (twin.hpp): the link fault matrix, /stats, resource
// exhaustion under attack, and one resource exhausted at a time.
#include "twin.hpp"

using namespace m1_sim;

namespace {
task<void> fetch_then(network& n, net::stack& st, buffer_pool& pool, io::ipv4_address server,
                      std::string_view path, std::string& out, bool* done) {
  co_await fetch(n, st, pool, server, path, out);
  *done = true;
}

// Fetches /stats (a response of several segments) from the first client host, up to three
// tries; true if a whole response arrived: its body as long as its Content-Length says.
// `spent`: the virtual time it took, for the caller to keep its timeline.
bool fetch_stats(sim_world& w, std::string& got, duration& spent) {
  const instant start = w.n->w.now();
  for (int attempt = 0; attempt < 3; ++attempt) {
    got.clear();
    bool done = false;
    w.n->ex.spawn(
        fetch_then(*w.n, w.n->hosts[2]->net, *w.client_pools[0], addr(50), "/stats", got, &done));
    for (int s = 0; s < 35 && !done; ++s) // fetch's deadline is 30 s
      w.run_for(seconds(1));
    spent = w.n->w.now() - start;
    const auto head = got.find("\r\n\r\n");
    const auto cl = got.find("\r\nContent-Length: ");
    if (!got.starts_with("HTTP/1.1 200 OK\r\n") || head == got.npos || cl == got.npos || cl > head)
      continue;
    const auto want = std::strtoull(got.c_str() + cl + 18, nullptr, 10);
    if (got.size() - head - 4 == want)
      return true;
  }
  return false;
}
} // namespace

fault_row m1_sim::fault_matrix_row(fault f) {
  sim::link_config l;
  switch (f) {
  case fault::clean:
    return {"clean", l};
  case fault::loss:
    l.loss = 0.02;
    return {"loss 2%", l};
  case fault::duplicate:
    l.duplicate = 0.02;
    return {"duplicate 2%", l};
  case fault::corrupt:
    l.corrupt = 0.01;
    return {"corrupt 1%", l};
  case fault::vouched: // corrupted headers that pass the checksum (the device vouches)
    l.corrupt = 0.01;
    return {"corrupt 1%, checksums vouched for", l, true};
  case fault::jitter:
    l.jitter = milliseconds(3);
    return {"jitter 3 ms (reordering)", l};
  case fault::all:
    l.loss = 0.01;
    l.duplicate = 0.01;
    l.corrupt = 0.005;
    l.jitter = milliseconds(2);
    return {"all of them", l};
  }
  return {"clean", l};
}

namespace {
// One row: a virtual hour with five-minute leases, a link flap, /stats fetched through the
// faults, and every pool of the app emptied for 10 s.
void fault_matrix(fault f) {
  const fault_row r = fault_matrix_row(f);
  world_cfg c;
  c.seed = 11 + static_cast<std::uint64_t>(f);
  c.link = r.link;
  c.vouch_all = r.vouch_all;
  c.lease_seconds = 300; // renewals every 2.5 minutes
  c.clients = {minutes(5), minutes(20), instant{seconds(60).ns}};
  sim_world w(c);
  w.start();
  w.run_for(minutes(25));
  // A response the device cuts (segmentation offload) through the same faults.
  const auto tso0 = w.app->st->stats().tso_frames;
  const auto gso0 = w.app->gso_pieces();
  std::string stats;
  duration spent{};
  const bool stats_whole = fetch_stats(w, stats, spent);
  // Without segmentation offload (every board but virtio-net): none used, nothing cut.
  const bool segmented = app_host::device_segments
                             ? w.app->st->stats().tso_frames > tso0 && w.app->gso_pieces() > gso0
                             : w.app->st->stats().tso_frames == tso0;
  const auto reprobes0 = w.app->service->responder.stats().reprobes;
  w.flap(seconds(30));
  w.run_for(minutes(10) - spent); // the rows' timelines as before the fetch
  // The link's return reached mDNS: the name probed and announced again (RFC 6762 13).
  const bool reprobed = w.app->service->responder.stats().reprobes > reprobes0;
  // One more column: every pool of the app empty for 10 s; after it, sessions succeed
  // again within five minutes.
  w.starve_all_pools();
  w.run_for(seconds(10));
  const bool pools_were_empty = !w.held.empty();
  w.release();
  const auto ok_pools = w.sh.ok;
  w.run_for(minutes(5));
  // Sessions for one in twenty clients at least (50 of the 1,000): clients come back.
  const std::uint64_t some_sessions = w.clients_total() / 20;
  const bool served_after_pools = w.sh.ok > ok_pools + some_sessions;
  w.run_for(minutes(19)); // the rest of the hour
  w.report(r.name);
  std::fprintf(stderr, "    pools empty: served after %d\n", served_after_pools);
  if (w.sh.gave_up)
    w.report_connections();
  CHECK(stats_whole);
  CHECK(segmented);
  CHECK(reprobed);
  CHECK(w.app->device_clean());
  CHECK(pools_were_empty);
  CHECK(served_after_pools);
  CHECK_EQ(w.spins, 0u);
  // The lease is held: bound, or renewing it with the address still valid. With five-minute
  // leases T1 falls every 2.5 minutes, so the hour can end inside a renewal whose REQUEST
  // the loss delayed.
  const auto held = w.app->dhcp->current();
  CHECK(held == dhcp::state::bound || held == dhcp::state::renewing);
  CHECK(w.app->st->interface().address == addr(50));
  CHECK(w.server_stats.renewals >= 20u);
  CHECK_EQ(w.sh.wrong_answers, 0u);
  CHECK(w.sh.resolved >= 10u);
  // Browses follow resolves through the same faults; a lost browse retries, as a
  // resolve does, and most get through.
  CHECK(w.sh.browsed >= 10u);
  CHECK(w.sh.browse_failures * 10 <= w.sh.browsed);
  CHECK_EQ(w.clients_served(), w.clients_total());
  CHECK_EQ(w.sh.gave_up, 0u);
  // Down, then up, through the board's link path (an interrupt, the PHY poll, the
  // function's notification); the lease confirmed when the link came back.
  CHECK_EQ(w.app->link_changes(), 2u);
  CHECK_EQ(w.app->dhcp->stats().reboots, 1u);
}
} // namespace

TEST_CASE("m1-sim fault matrix: clean link") { fault_matrix(fault::clean); }
TEST_CASE("m1-sim fault matrix: loss") { fault_matrix(fault::loss); }
TEST_CASE("m1-sim fault matrix: duplication") { fault_matrix(fault::duplicate); }
TEST_CASE("m1-sim fault matrix: corruption") { fault_matrix(fault::corrupt); }
TEST_CASE("m1-sim fault matrix: vouched corruption") { fault_matrix(fault::vouched); }
TEST_CASE("m1-sim fault matrix: jitter") { fault_matrix(fault::jitter); }
TEST_CASE("m1-sim fault matrix: every fault") { fault_matrix(fault::all); }

TEST_CASE("m1-sim: /stats reports every library's counters") {
  world_cfg c;
  c.seed = 3;
  c.resolve_every = seconds(20);
  c.clients = {minutes(1), minutes(2), instant{seconds(30).ns}};
  sim_world w(c);
  w.start();
  w.run_for(minutes(3));
  std::string got;
  w.n->ex.spawn(fetch(*w.n, w.n->hosts[2]->net, *w.client_pools[0], addr(50), "/stats", got));
  w.run_for(seconds(5));
  if (got.find("tcp.retransmissions") == got.npos || std::getenv("SHOW"))
    std::printf("  /stats response:\n%s\n", got.c_str());
  REQUIRE(got.starts_with("HTTP/1.1 200 OK\r\n"));
  // The app's 128 KiB receive buffer is advertised with a window scale (RFC 7323): its
  // connections (those in TIME-WAIT now) scaled the windows they advertised. With the old
  // 16 KiB buffer the shift was 0 and the scaling code never ran in a composition.
  unsigned scaled = 0, unscaled = 0;
  w.app->st->for_each_connection([&](const tcp::connection& conn, auto, auto) {
    ++(conn.receive_shift() == 2 ? scaled : unscaled); // 131072 >> 2 fits in 16 bits
  });
  CHECK(scaled > 0u);
  CHECK_EQ(unscaled, 0u);
  CHECK(got.find("truncated") == got.npos); // it fits in one response buffer
  for (const char* key :
       {"\nhttp.requests ", "\nmdns.queries ", "\nnet.rx_frames ", "\ntcp.retransmissions ",
        "\ntcp.connections ", "\ndhcp.acks 1\n", "\nexec.live_tasks ", "\npool.conn.count ",
        "\npool.reasm.available ", "\nhttp.active 1 gauge\n",
        "\nexec.stalls "}) // gauges marked; this request is active
    CHECK(got.find(key) != got.npos);
  CHECK(got.find("\n" + std::string(app_host::nic_group) + ".rx_frames ") != got.npos);
  for (const char* key : app_host::stats_keys) // the board's own groups
    CHECK(got.find(key) != got.npos);
  // High-water marks are peaks (telemetry format 2), so per-core sums do not add them.
  for (const char* key : {"\npool.conn.high_water ", "\nexec.longest_resume_us "}) {
    const auto at = got.find(key);
    REQUIRE(at != got.npos);
    CHECK(got.substr(at, got.find('\n', at + 1) - at).ends_with(" peak"));
  }
  // The counters are the live ones: requests were served before this one.
  const auto at = got.find("\nhttp.requests ");
  REQUIRE(at != got.npos);
  CHECK(std::strtoull(got.c_str() + at + 15, nullptr, 10) > 10u);
  std::printf("  /stats body: %zu bytes\n", got.size() - got.find("\r\n\r\n") - 4);
  // Longer than a segment: the stack handed it to the device in a large frame, which the
  // model cut (review P9R-5: the twin used no segmentation offload).
  if constexpr (app_host::device_segments) {
    CHECK(w.app->st->stats().tso_frames > 0u);
    CHECK(w.app->gso_pieces() > w.app->gso_frames());
  }
  CHECK(w.app->device_clean());
}

// The app's routes (app.hpp: greeting_api or stats_api behind front) on one quiet client,
// each request on its own connection: what each method and path is answered, and the
// greeting's count of every request the server handed over, refused ones included.
TEST_CASE("m1-sim: the routes and their refusals") {
  world_cfg c;
  c.seed = 5;
  c.clients_per_host = 0;
  c.tls_clients_per_host = 0;
  sim_world w(c);
  w.start();
  w.run_for(seconds(30)); // the lease and mDNS's announcements
  auto ask = [&](std::string_view method, std::string_view path) {
    std::string got;
    w.n->ex.spawn(
        request(*w.n, w.n->hosts[2]->net, *w.client_pools[0], addr(50), method, path, got));
    w.run_for(seconds(2));
    return got;
  };
  auto requests_in = [](const std::string& got) {
    const auto at = got.find("\nrequests: ");
    REQUIRE(at != got.npos);
    return std::strtoull(got.c_str() + at + 11, nullptr, 10);
  };
  const std::string first = ask("GET", "/");
  REQUIRE(first.starts_with("HTTP/1.1 200 OK\r\n"));
  CHECK(first.find("Hello from vtr!\nhost: vtr.local\n") != first.npos);
  const std::string head = ask("HEAD", "/");
  CHECK(head.starts_with("HTTP/1.1 200 OK\r\n"));
  CHECK(head.ends_with("\r\n\r\n")); // the head only
  const std::string post = ask("POST", "/");
  CHECK(post.starts_with("HTTP/1.1 405 "));
  CHECK(post.find("\r\nAllow: GET, HEAD\r\n") != post.npos);
  CHECK(ask("BREW", "/").starts_with("HTTP/1.1 501 "));
  const std::string options = ask("OPTIONS", "*"); // the server's own methods
  CHECK(options.starts_with("HTTP/1.1 200 OK\r\n"));
  CHECK(options.find("\r\nAllow: GET, HEAD\r\n") != options.npos);
  CHECK(options.find("\r\nContent-Length: 0\r\n") != options.npos);
  CHECK(ask("GET", "/nope").starts_with("HTTP/1.1 404 "));
  CHECK(ask("GET", "/stats").starts_with("HTTP/1.1 200 OK\r\n")); // a test build's route
  // HEAD, POST, BREW, OPTIONS, /nope and /stats were counted between the two greetings.
  CHECK_EQ(requests_in(ask("GET", "/")), requests_in(first) + 7);
  CHECK(w.app->device_clean());
}

TEST_CASE("m1-sim: resource exhaustion: slowloris, SYN flood, mDNS and ping floods; recovery") {
  world_cfg c;
  c.seed = 5;
  c.attacker_hosts = 8; // 200 slowloris connections against 32 slots
  c.lease_seconds = 600;
  c.clients = {minutes(1), minutes(4), instant{seconds(60).ns}};
  // 200 clients (50 under ASan) beside the attack: the attack, not the clients, is what
  // the app must shed, and every client must be served again afterwards.
  c.clients_per_host = sanitized ? 5 : 20;
  // Each phase of the attack: two and a half minutes (a minute under ASan). The ten
  // minutes before the first sample stay: after five, the receive swap pool has not
  // settled and the quiet samples differ.
  const duration attack_phase = sanitized ? seconds(60) : seconds(150);
  sim_world w(c);
  w.start();
  w.run_for(minutes(10));
  const snapshot before = w.quiet_snapshot();
  const auto ok_before = w.sh.ok;
  const auto& hs = w.app->service->http_stats;
  const auto& ns = w.app->st->stats();
  const auto rejected_before = hs.rejected_connections, timeouts_before = hs.timeouts;

  auto attack_report = [&](const char* phase) {
    w.report(phase);
    std::fprintf(stderr,
                 "    attack: slowloris opened %llu (failed %llu), SYNs %llu, mDNS queries %llu, "
                 "pings %llu; app: http rejected %llu, timeouts %llu; syn evicted %llu, "
                 "dropped %llu; no_buffer %llu, arp pending dropped %llu\n",
                 static_cast<unsigned long long>(w.attack.slow_opened),
                 static_cast<unsigned long long>(w.attack.slow_failed),
                 static_cast<unsigned long long>(w.attack.syns),
                 static_cast<unsigned long long>(w.attack.queries),
                 static_cast<unsigned long long>(w.attack.pings),
                 static_cast<unsigned long long>(hs.rejected_connections - rejected_before),
                 static_cast<unsigned long long>(hs.timeouts - timeouts_before),
                 static_cast<unsigned long long>(ns.tcp_syn_evicted),
                 static_cast<unsigned long long>(ns.tcp_syn_dropped),
                 static_cast<unsigned long long>(ns.no_buffer),
                 static_cast<unsigned long long>(ns.arp_pending_dropped));
  };
  // A phase of slowloris: 200 connections that never finish a head, against 32 slots.
  // The app times them out (head_timeout) and refuses what it cannot take.
  w.start_slowloris();
  w.run_for(attack_phase);
  attack_report("slowloris");
  CHECK(w.attack.slow_opened > 200u);
  CHECK(hs.timeouts - timeouts_before > 100u);
  // Another with the floods added: spoofed SYNs, mDNS queries, 1,000-byte pings.
  w.start_floods();
  w.run_for(attack_phase);
  const auto ok_during = w.sh.ok - ok_before;
  attack_report("slowloris and floods");
  // Refused, not failed: flood SYNs find no slot, so they are answered with SYN cookies
  // (stack_config::syn_cookies, on by default; RFC 4987 3.6) and take no state, or, as
  // before cookies, dropped or displace half-open ones. The spoofed ones never come back;
  // real clients that met a full table complete through their cookie (accepted), which
  // is how they still get served during the flood.
  // Five in six of the flood's SYNs at least (25,000 of the 30,000 of a 150 s flood).
  const std::uint64_t most_syns = w.attack.syns * 5 / 6;
  CHECK(ns.tcp_syn_cookies_sent + ns.tcp_syn_evicted + ns.tcp_syn_dropped > most_syns);
  CHECK(ns.tcp_syn_cookies_sent > most_syns);
  CHECK(ns.tcp_syn_cookies_accepted > 0u);
  CHECK(ns.tcp_syn_cookies_accepted < ns.tcp_syn_cookies_sent / 10);
  // The lease survives the floods (a renewal may be under way: T1 is fuzzed).
  CHECK(w.app->dhcp->current() == dhcp::state::bound ||
        w.app->dhcp->current() == dhcp::state::renewing);
  CHECK(w.app->st->interface().configured());
  // Afterwards: every client is served again and nothing stayed allocated.
  w.stop_attack();
  std::fill(w.sh.client_succeeded.begin(), w.sh.client_succeeded.end(), false);
  w.run_for(minutes(15));
  w.report("after the attack");
  std::fprintf(stderr, "    sessions ok during the attack: %llu\n",
               static_cast<unsigned long long>(ok_during));
  CHECK_EQ(w.clients_served(), w.clients_total());
  CHECK_EQ(w.sh.wrong_answers, 0u);
  const snapshot after = w.quiet_snapshot();
  CHECK(after == before);
  if (!(after == before)) {
    std::fprintf(stderr,
                 "    before: conn %u resp %u tx %u rx %u app_conns %zu timers %zu tasks %zu\n",
                 before.conn, before.resp, before.tx, before.rx, before.app_conns, before.timers,
                 before.tasks);
    std::fprintf(
        stderr, "    after:  conn %u resp %u tx %u rx %u app_conns %zu timers %zu tasks %zu\n",
        after.conn, after.resp, after.tx, after.rx, after.app_conns, after.timers, after.tasks);
  }
}

// --- one resource exhausted at a time -----------------------------------------------------
// Each of the app's pools kept empty, its transmit ring kept full, every page of the host
// refused (each pool held to the slabs it has: SYNs dropped or answered with a cookie,
// receive buffers not posted) and the request arenas' heap refused (each request answered
// 503), for two virtual minutes under the clients' load. The app must refuse work rather
// than fail: no spin (passes per virtual second stay near those of the minutes before),
// and afterwards every client is served again, names resolve, the lease is held, and the
// pools, connections, timers and tasks are back where they were. Then a link flap: the
// board's link path (an interrupt, the PHY poll, the function's notification) still
// reaches DHCP and mDNS after every shortage.
namespace {
// The app's refusals so far: what a shortage adds to them is its back-pressure.
struct refusals {
  std::size_t pages = 0;         // the host's pages refused
  std::uint64_t syns_unheld = 0; // SYNs dropped, answered with a cookie or evicted later
  std::uint64_t arenas = 0;      // requests whose arena was refused (answered 503)
  std::uint64_t unavailable = 0; // sessions the clients saw answered 503
  std::uint64_t rx = 0;          // receives the device or the loop found no buffer for
  std::size_t tcp_slabs = 0;     // the TCP receive pool's slabs refused
  std::uint64_t no_buffer = 0;   // connections refused for an empty connection or response pool
  std::uint64_t timeouts = 0;    // connections closed at a deadline
  std::uint64_t served = 0;      // sessions served all the same
  static refusals of(sim_world& w) {
    app_host& a = *w.app;
    const net::stack_stats& ns = a.st->stats();
    refusals out{.pages = a.pages.refusals(),
                 .syns_unheld = ns.tcp_syn_dropped + ns.tcp_syn_cookies_sent + ns.tcp_syn_evicted,
                 .arenas = a.service->http_stats.arena_refusals,
                 .unavailable = w.sh.unavailable,
                 .tcp_slabs = a.tcp_buffers.rx.slabs().refusals,
                 .no_buffer = a.service->http_stats.no_buffer,
                 .timeouts = a.service->http_stats.timeouts,
                 .served = w.sh.ok};
    for (resource q : {resource::nic_rx_pool, resource::rx_pool})
      if (const buffer_pool* p = a.pool(q))
        out.rx += p->stats().acquire_failures;
    return out;
  }
};

// The shortage of `r` begins.
void start_shortage(sim_world& w, resource r) {
  app_host& a = *w.app;
  switch (r) {
  case resource::tx_ring:
    a.hold_tx();
    break;
  case resource::app_pages:
    // The host held to the pages of a quiet point: its connections closed, the TCP pools
    // gave their slabs back, so the clients' new connections find none (under load the
    // pools hold a buffer for every connection slot and reuse it, which the table's limit
    // bounds, not the pages).
    (void)w.quiet_snapshot();
    a.pages.page_limit = a.pages.pages_held();
    break;
  case resource::request_arenas:
    // The spare page an arena gave back would serve the next request without the heap.
    a.heap.fail_after = 0;
    a.service->arena_pages.spare.drain();
    break;
  default: { // a pool: the board has it (ctest names only those it has)
    buffer_pool* p = a.pool(r);
    REQUIRE(p != nullptr);
    w.starve(*p);
  }
  }
}

// What the shortage of `r` refused since `before`: back-pressure a client sees, counted
// where it happened.
void check_refusals(sim_world& w, resource r, const refusals& before) {
  app_host& a = *w.app;
  const refusals now = refusals::of(w);
  std::fprintf(stderr,
               "    pages held %zu, refused %zu; SYNs not held %llu; "
               "receive buffers refused %llu; arenas refused %llu, sessions answered 503 %llu, "
               "served %llu\n",
               a.pages.pages_held(), now.pages - before.pages,
               static_cast<unsigned long long>(now.syns_unheld - before.syns_unheld),
               static_cast<unsigned long long>(now.rx - before.rx),
               static_cast<unsigned long long>(now.arenas - before.arenas),
               static_cast<unsigned long long>(now.unavailable - before.unavailable),
               static_cast<unsigned long long>(now.served - before.served));
  if (r == resource::app_pages) {
    // No pool took a page past the limit: new connections went on with the buffers of those
    // that had ended (TIME-WAIT), so no client was turned away.
    CHECK(a.pages.pages_held() <= a.pages.page_limit);
    CHECK(now.pages > before.pages);
    CHECK(now.tcp_slabs > before.tcp_slabs);
    CHECK_EQ(now.syns_unheld, before.syns_unheld);
    CHECK(now.served > before.served);
  }
  if (r == resource::request_arenas) {
    // Every request the server read was answered 503, and the clients saw it.
    CHECK(now.arenas > before.arenas);
    CHECK(now.unavailable > before.unavailable);
  }
  if (r == resource::conn_pool || r == resource::resp_pool) {
    std::fprintf(stderr, "    no_buffer %llu, timeouts %llu\n",
                 static_cast<unsigned long long>(now.no_buffer - before.no_buffer),
                 static_cast<unsigned long long>(now.timeouts - before.timeouts));
    // Refused at once: with no response buffer the 503 goes out in the request's, and only a
    // connection with none for its request is counted.
    if (r == resource::conn_pool)
      CHECK(now.no_buffer > before.no_buffer);
    CHECK(now.unavailable > before.unavailable);
    CHECK_EQ(now.timeouts, before.timeouts);
  }
}

// The shortage of `r` ends.
void end_shortage(sim_world& w, resource r) {
  w.release();
  if (r == resource::tx_ring)
    w.app->release_tx();
  w.app->pages.recover();
  w.app->heap.recover();
}

void print_snapshots(const snapshot& before, const snapshot& after) {
  std::fprintf(stderr,
               "    before/after: conn %u/%u resp %u/%u mdns %u/%u dhcp %u/%u tx %u/%u nic %u/%u "
               "rx %u/%u reasm %u/%u usb %u/%u app_conns %zu/%zu timers %zu/%zu "
               "tasks %zu/%zu tls slots %u/%u budget %u+%u/%u+%u\n",
               before.conn, after.conn, before.resp, after.resp, before.mdns, after.mdns,
               before.dhcp, after.dhcp, before.tx, after.tx, before.nic_rx, after.nic_rx, before.rx,
               after.rx, before.reasm, after.reasm, before.usb, after.usb, before.app_conns,
               after.app_conns, before.timers, after.timers, before.tasks, after.tasks,
               before.tls_slots, after.tls_slots, before.plain_active, before.tls_active,
               after.plain_active, after.tls_active);
}

void exhaust(resource r) {
  world_cfg c;
  c.seed = 20 + static_cast<std::uint64_t>(r);
  c.lease_seconds = 300; // T1 at 2.5 minutes: a renewal falls in or near the window
  c.resolve_every = seconds(30);
  c.clients = {seconds(30), minutes(2), instant{seconds(60).ns}};
  // 200 plain clients (100 under ASan) and 10 HTTPS ones: load enough to meet the shortage
  // at once, and every one of them must be served again afterwards.
  c.clients_per_host = sanitized ? 10 : 20;
  c.tls_clients_per_host = 1;
  sim_world w(c);
  w.start();
  w.run_for(minutes(5));
  const snapshot before = w.quiet_snapshot();
  const std::size_t quiet_pages = w.app->pages.pages_held();
  // The two minutes before, for the rate of the app's work: passes in which its executor,
  // device or stack did something (all passes would also count the clients'
  // retransmissions into a mute app).
  auto work = [&] { return w.app_passes; };
  std::uint64_t p0 = work();
  w.run_for(minutes(2));
  const std::uint64_t normal = work() - p0;

  app_host& a = *w.app;
  const refusals refusals0 = refusals::of(w);
  start_shortage(w, r);
  p0 = work();
  const auto rx0 = w.app->st->stats().rx_frames;
  const auto offered0 = w.app->bridged;
  const auto renewals0 = w.server_stats.renewals;
#ifdef VTR_WEB_APP_SIM_HTTPS
  const auto tls0 = w.app->tls->server.stats();
  const auto tls_ok0 = w.sh.tls_ok;
#endif
  w.run_for(minutes(2));
  const std::uint64_t starved = work() - p0;
  // At most one T1 in two minutes, and its retry: a wait for T1 that ended at once (a timer
  // the old bounded heap refused) renewed 2.3 million times here, each renewal a received
  // frame, so the work bound below let it through.
  CHECK(w.server_stats.renewals - renewals0 <= 2u);
  const std::uint64_t frames = w.app->st->stats().rx_frames - rx0;
  // The frames the clients sent the device: the app's work follows them (each wakes the
  // bridge, and the device's driver) whether or not the shortage lets the stack have them.
  const std::uint64_t offered = w.app->bridged - offered0;
  std::fprintf(stderr, "    app frames received while exhausted: %llu (offered %llu)\n",
               static_cast<unsigned long long>(frames), static_cast<unsigned long long>(offered));
  if (r == resource::tso_pool) {
    // No large frame free: a response of several segments goes as ordinary frames.
    const auto tso0 = a.st->stats().tso_frames;
    std::string got;
    duration spent{};
    CHECK(fetch_stats(w, got, spent));
    CHECK_EQ(a.st->stats().tso_frames, tso0);
  }
#ifdef VTR_WEB_APP_SIM_HTTPS
  // The HTTPS side under the shortage (review M4R-6).
  const auto& tls1 = w.app->tls->server.stats();
  std::fprintf(stderr,
               "    https while exhausted: handshakes %llu, failed %llu, sessions ok %llu\n",
               static_cast<unsigned long long>(tls1.handshakes - tls0.handshakes),
               static_cast<unsigned long long>(tls1.handshake_failures - tls0.handshake_failures),
               static_cast<unsigned long long>(w.sh.tls_ok - tls_ok0));
#endif
  check_refusals(w, r, refusals0);
  const auto dumps_exhausted = w.dumps;
  end_shortage(w, r);
  w.report("exhausted");
  std::fprintf(stderr,
               "    app resumptions: %llu in the two minutes before, %llu exhausted; spins %llu\n",
               static_cast<unsigned long long>(normal), static_cast<unsigned long long>(starved),
               static_cast<unsigned long long>(w.spins));
  CHECK_EQ(w.spins, 0u);
  // Work follows traffic (clients retry into a refusing app), not the shortage: a retry
  // every millisecond would add 120,000. Beside the traffic, the stack's own retries poll
  // at their 64 ms caps (tx_retry_max_delay, rx_pool_max_delay): up to two passes each,
  // 3,750 in two minutes, what took the Pi twins over a bound of traffic alone under ASan
  // (2,066 extra passes each). 64 ms written out: a lowered cap must fail this.
  constexpr std::uint64_t backoff_polls = 2 * (minutes(2).ns / milliseconds(64).ns);
  CHECK(starved <= normal + app_host::work_per_frame * std::max(frames, offered) + backoff_polls);

  std::fill(w.sh.client_succeeded.begin(), w.sh.client_succeeded.end(), false);
#ifdef VTR_WEB_APP_SIM_HTTPS
  std::fill(w.sh.tls_succeeded.begin(), w.sh.tls_succeeded.end(), false);
#endif
  const auto resolved1 = w.sh.resolved;
  const std::size_t refused_pages = w.app->pages.refusals();
  w.run_for(minutes(10));
  w.report("recovered");
  CHECK_EQ(w.spins, 0u);
  CHECK_EQ(w.app->pages.refusals(), refused_pages); // the shortage is over: the pools may grow
  // The counter dump goes on after the shortage (finding P13B-C2: a refused timer once
  // ended it for good): 20 in the 10 minutes, give or take the one in flight.
  CHECK(w.dumps >= dumps_exhausted + 19);
  CHECK_EQ(w.clients_served(), w.clients_total());
#ifdef VTR_WEB_APP_SIM_HTTPS
  // Every HTTPS client is served again after the shortage.
  CHECK_EQ(w.tls_clients_served(), w.tls_clients_total());
#endif
  CHECK(w.sh.resolved >= resolved1 + 10);
  CHECK_EQ(w.sh.wrong_answers, 0u);
  CHECK(w.app->dhcp->current() == dhcp::state::bound ||
        w.app->dhcp->current() == dhcp::state::renewing);
  CHECK(w.app->st->interface().address == addr(50));
  // A link flap after the shortage: noticed both ways, and the lease confirmed on return.
  const unsigned events = w.app->link_changes();
  const auto reboots = w.app->dhcp->stats().reboots;
  const auto reprobes = w.app->service->responder.stats().reprobes;
  w.flap(seconds(30));
  w.run_for(seconds(30));
  CHECK_EQ(w.app->link_changes(), events + 2);
  CHECK_EQ(w.app->dhcp->stats().reboots, reboots + 1);
  CHECK(w.app->service->responder.stats().reprobes > reprobes);
  const snapshot after = w.quiet_snapshot();
  CHECK(after == before);
  if (!(after == before))
    print_snapshots(before, after);
  // The host holds the pages it held at the quiet point before: what the shortage made the
  // pools take or refuse has gone back.
  std::fprintf(stderr, "    quiet pages held before/after: %zu/%zu (refused %zu in all)\n",
               quiet_pages, w.app->pages.pages_held(), w.app->pages.refusals());
  CHECK_EQ(w.app->pages.pages_held(), quiet_pages);
  CHECK(w.app->device_clean());
}
} // namespace

TEST_CASE("m1-sim exhausted: connection buffer pool empty") { exhaust(resource::conn_pool); }
TEST_CASE("m1-sim exhausted: response buffer pool empty") { exhaust(resource::resp_pool); }
TEST_CASE("m1-sim exhausted: mDNS buffer pool empty") { exhaust(resource::mdns_pool); }
TEST_CASE("m1-sim exhausted: DHCP buffer pool empty") { exhaust(resource::dhcp_pool); }
TEST_CASE("m1-sim exhausted: transmit buffer pool empty") { exhaust(resource::tx_pool); }
TEST_CASE("m1-sim exhausted: device receive pool empty") { exhaust(resource::nic_rx_pool); }
TEST_CASE("m1-sim exhausted: receive swap pool empty") { exhaust(resource::rx_pool); }
TEST_CASE("m1-sim exhausted: reassembly pool empty") { exhaust(resource::reasm_pool); }
TEST_CASE("m1-sim exhausted: segmentation frame pool empty") { exhaust(resource::tso_pool); }
TEST_CASE("m1-sim exhausted: USB request pool empty") { exhaust(resource::usb_pool); }
TEST_CASE("m1-sim exhausted: application pages refused") { exhaust(resource::app_pages); }
TEST_CASE("m1-sim exhausted: request arena refused") { exhaust(resource::request_arenas); }
TEST_CASE("m1-sim exhausted: device transmit ring full") { exhaust(resource::tx_ring); }
