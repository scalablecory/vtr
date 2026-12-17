// Composition root: the M1 web application against the simulator (M1b item 4). The same
// app.hpp, native stack, DHCP client and mDNS responder as the bootable image, on the
// virtio-net driver over the simulated device model (with event indexes, checksum offload
// and segmentation offload negotiated, the large frames from the image's pool), bridged onto a
// simulated Ethernet segment. On the segment: a DHCP server, an mDNS resolver and up to 1,000
// HTTP clients on ten client hosts (world_cfg::clients_per_host: a scenario takes as few as
// prove its claim), all on the native stack, all in virtual time and driven by fixed seeds.
//
// Scenarios (ctest cases):
//   - the link fault matrix: one virtual hour each under loss, duplication, corruption,
//     jitter (reordering) and all of them together, with a link flap;
//   - resource exhaustion: slowloris from eight hosts, a spoofed SYN flood, mDNS and ping
//     floods while the clients carry on; the app must refuse work rather than fail, and
//     afterwards serve every client again with its pools, slots and timers back where they
//     were;
//   - the long run: seven virtual days with one-hour leases (renewed every 30 minutes),
//     light loss, a link flap every 12 hours and a burst where all clients start at once;
//     pool, slot, timer and task counts sampled at quiet points on day 1 and day 7 must be
//     equal;
//   - an idle app: what wakes it is its own timers and its board's polls.
//
// The board is the build's (host.hpp): built with VTR_WEB_APP_SIM_E1000E or
// VTR_WEB_APP_SIM_IGB (m1_sim_e1000e, m1_sim_igb), the twin runs the Intel driver of the
// image of that name over its register model (hal/e1000/tests/sim_nic.hpp) in place of
// virtio-net, without segmentation offload (the driver offers none) or checksum vouching;
// with VTR_WEB_APP_SIM_GEM (m1_sim_gem) the zcu102 kernel image's GEM and PHY drivers and
// link path; with VTR_WEB_APP_BOARD_RPI_3B or _ZERO_2W (m1_sim_rpi_3b, m1_sim_rpi_zero_2w)
// the Pi images' composition over the DWC2 model. The boards' twins run the scenarios
// whose behaviour depends on the device path (CMakeLists.txt's m1_sim_board).
//
// Built with VTR_WEB_APP_SIM_HTTPS (m1_sim_https), the twin is the TLS build's (M4,
// https.hpp): the app serves plain HTTP on port 80 and HTTPS on 443 under one connection
// budget, with the test credentials and an HMAC-DRBG from the seed; 40 HTTPS clients join
// the 1,000 plain ones, and the "m1-sim https" cases run both under the link faults and
// check that a flood on either port does not starve the other.
//
// Files: host.hpp, what the application hosts share, and board_*.hpp/.cpp (with env.hpp
// and env.cpp for the NIC and GEM boards), the hosts; this header, the peers on the
// segment (peers.cpp: the DHCP server, the mDNS resolver, HTTP and HTTPS clients,
// attackers) and the world; scenarios.cpp, the fault matrix, /stats and resource
// exhaustion; long_runs.cpp, the long runs, the idle app and the bulk services' idle
// timeouts; https.cpp, the TLS build's scenarios; rpi.cpp, the Pi boards' USB bring-up.
#pragma once

#include "host.hpp"

namespace m1_sim {

// --- the DHCP server ---------------------------------------------------------------------

struct dhcp_server_stats {
  unsigned discovers = 0, requests = 0, renewals = 0, reboots = 0, releases = 0;
};

// Leases 10.0.0.50 to the app (the only DHCP client) and confirms it on every request.
task<void> dhcp_server(net::stack& st, std::uint32_t lease_seconds, dhcp_server_stats& s,
                       io::cancel_token stop);

// --- the mDNS resolver -------------------------------------------------------------------

struct shared_state {
  io::ipv4_address server{}; // what the resolver last found for vtr.local
  bool paused = false;       // clients start no new sessions
  unsigned resolved = 0, resolve_failures = 0, wrong_answers = 0;
  // DNS-SD browses of _http._tcp.local after each resolve: answered with the PTR, an SRV to
  // port 80 on the host and its A record.
  unsigned browsed = 0, browse_failures = 0;
  // HTTP clients.
  std::uint64_t attempts = 0, ok = 0, failed = 0, gave_up = 0, refused = 0, local_busy = 0;
  std::vector<bool> client_succeeded;
  std::uint64_t active_sessions = 0;
#ifdef VTR_WEB_APP_SIM_HTTPS
  // HTTPS clients, counted apart; tls_paused stops them starting sessions.
  bool tls_paused = false;
  std::uint64_t tls_attempts = 0, tls_ok = 0, tls_failed = 0, tls_gave_up = 0, tls_refused = 0;
  std::vector<bool> tls_succeeded;
#endif
};

// One legacy unicast DNS-SD browse (RFC 6763 4): true if the answer holds the PTR for the
// web app's instance, its SRV (port `want_port`, on vtr.local) and the A record as
// additional data. Up to three tries, a second apart.
task<bool> browse(network& n, net::udp_socket& sock, buffer_pool& pool, std::uint16_t id,
                  const char* type_name = "_http._tcp.local", std::uint16_t want_port = 80);

// Legacy unicast query (as m1_test.py does) for vtr.local every `every`, and a DNS-SD browse
// after each answer.
task<void> resolver(network& n, net::stack& st, app_host& app, shared_state& sh, duration every,
                    io::cancel_token stop);

// --- HTTP clients ------------------------------------------------------------------------

enum class outcome : std::uint8_t { ok, failed, refused, local_busy };

// One GET of `path` on a new connection; the whole response (head and body) into `out`.
task<void> fetch(network& n, net::stack& st, buffer_pool& pool, io::ipv4_address server,
                 std::string_view path, std::string& out);
// As fetch, with `method` (no body) instead of GET.
task<void> request(network& n, net::stack& st, buffer_pool& pool, io::ipv4_address server,
                   std::string_view method, std::string_view path, std::string& out);

struct client_cfg {
  duration think_min, think_max; // between sessions
  instant burst_until{};         // before this, start almost at once (the burst)
};

// Sessions (GET / and its greeting) with think time between them, retried with backoff.
task<void> client(network& n, net::stack& st, buffer_pool& pool, shared_state& sh,
                  const client_cfg& cfg, std::uint32_t id, io::cancel_token stop);

#ifdef VTR_WEB_APP_SIM_HTTPS
// --- HTTPS clients -----------------------------------------------------------------------

using tls_auth = tls::x509_authenticator<web_app::tls_provider::schemes>;
using tls_client_config = tls::client_config<web_app::tls_provider, tls_auth>;

// What the HTTPS clients share: a DRBG from the seed, the wall clock, the test root.
struct client_tls {
  client_tls(std::uint64_t seed, exec::executor& ex) : entropy(seed ^ 0x636c74), clock{&ex} {}
  random::seeded_source entropy;
  crypto::hmac_drbg drbg = make_drbg(entropy);
  virtual_wall_clock clock;
  x509::certificate anchors[1] = {
      *x509::parse_trust_anchor(std::as_bytes(std::span(web_app::credentials::root)))};
  tls_auth auth{anchors};
  tls_client_config cfg{.random = drbg,
                        .clock = tls::clock_ref(clock),
                        .authenticator = auth,
                        .server_name = "vtr.local"};
};

// One HTTPS client's TLS memory.
struct client_slot {
  std::array<std::byte, tls::max_record> in{};
  std::array<std::byte, 8192> out{};
  std::array<std::byte, 4096> plain{};
  std::array<std::byte, 8192> storage{}; // the server's Certificate, reassembled
};

// An HTTPS client: sessions with think time between them, retried with backoff (as client()).
task<void> tls_client(network& n, net::stack& st, buffer_pool& pool, client_slot& sl,
                      const tls_client_config& cfg, shared_state& sh, const client_cfg& ccfg,
                      std::uint32_t id, io::cancel_token stop);

// A connection that says nothing, held until the server closes it (a TLS handshake's
// deadline, plain HTTP's idle timeout) and then opened again: a flood of either port.
task<void> hog(network& n, net::stack& st, buffer_pool& pool, io::ipv4_address server,
               std::uint16_t port, std::uint64_t* opened, io::cancel_token stop);
#endif

// --- attackers ---------------------------------------------------------------------------

struct attack_stats {
  std::uint64_t slow_opened = 0, slow_failed = 0, syns = 0, queries = 0, pings = 0;
  port_failures port; // the flood's and the drain's, on the raw port
};

// Opens connections and sends a request head one byte at a time, five seconds apart, until
// the server gives up on it; then again.
task<void> slowloris(network& n, net::stack& st, buffer_pool& pool, io::ipv4_address server,
                     attack_stats& as, io::cancel_token stop);

// SYNs from spoofed, unanswering addresses (200 a second), mDNS queries for vtr.local and
// 1,000-byte pings (100 a second each), from one raw port.
task<void> flood(network& n, sim::packet_port& port, buffer_pool& pool, io::ipv4_address server,
                 io::mac_address server_mac, attack_stats& as, io::cancel_token stop);

// Reads and drops what the segment delivers to the raw port; a receive that fails is
// counted in `as.port` and waited out (port_retry).
task<void> drain(network& n, sim::packet_port& port, buffer_pool& pool, attack_stats& as,
                 io::cancel_token stop);

// --- the world ---------------------------------------------------------------------------

struct world_cfg {
  std::uint64_t seed = 1;
  sim::link_config link{};
  std::uint32_t lease_seconds = 3600;
  client_cfg clients{minutes(30), minutes(90)};
  duration resolve_every = minutes(5);
  bool vouch_all = false;
  // The clients on each of the ten client hosts: plain HTTP ones and (the TLS build's
  // twin) HTTPS ones beside them. A scenario that proves a claim with fewer takes fewer.
  unsigned clients_per_host = 100;
  unsigned tls_clients_per_host = 4;
  unsigned attacker_hosts = 0;          // hosts .100 and up, for the exhaustion scenario
  std::uint32_t attacker_rx_buffer = 0; // their TCP receive buffer (0: the default)
};

constexpr std::uint8_t first_attacker_octet = 100;
constexpr unsigned slow_per_attacker = 25;

// Whether the board's pools grow (the Pi boards', rpi_app.hpp's paged pools): the twin
// refuses them slabs to hold them empty (board_rpi.hpp's refuse_growth).
template <class Host>
constexpr bool grows_pools = requires(Host& h, const buffer_pool* p) { h.refuse_growth(p, true); };
template <class Host>
void refuse_growth(Host& h, const buffer_pool* p, bool refuse) {
  if constexpr (grows_pools<Host>)
    h.refuse_growth(p, refuse);
}

// Each pool's buffers leased, and the other counts a quiet app returns to.
struct snapshot {
  std::uint32_t conn, resp, mdns, dhcp, tx, nic_rx, rx, reasm, tso, usb, bridge;
  std::size_t app_conns, client_conns, timers, tasks, frames;
  // The TLS builds' twin: TLS slots busy, and each listener's share of the budget.
  unsigned tls_slots, plain_active, tls_active;
  bool operator==(const snapshot&) const = default;
};

struct sim_world {
  explicit sim_world(const world_cfg& c) : cfg(c), n(std::make_unique<network>(c.seed, c.link)) {
    // A board whose device model is slow to run (the USB one moves a packet a pass) takes
    // a fraction of the clients: a thousand would measure the model, not the composition.
    if (c.clients_per_host > 0)
      cfg.clients_per_host = std::max(1u, c.clients_per_host / app_host::client_divisor);
    n->add_host(server_octet);
    n->add_host(resolver_octet);
    for (unsigned i = 0; i < client_hosts; ++i)
      n->add_host(static_cast<std::uint8_t>(first_client_octet + i));
    if (c.attacker_rx_buffer)
      n->tcp_rx_buffer = c.attacker_rx_buffer;
    for (unsigned i = 0; i < c.attacker_hosts; ++i) {
      n->add_host(static_cast<std::uint8_t>(first_attacker_octet + i));
      attacker_pools.push_back(std::make_unique<fixed_buffer_pool<2048, 64>>());
    }
    if (c.attacker_hosts)
      flood_port =
          std::make_unique<sim::packet_port>(n->seg, io::mac_address{{0x02, 0, 0, 0, 0, 0xee}});
    app = std::make_unique<app_host>(*n, c.seed);
    app->vouch_all = c.vouch_all;
    for (unsigned i = 0; i < client_hosts; ++i)
      client_pools.push_back(std::make_unique<fixed_buffer_pool<2048, 96>>());
    sh.client_succeeded.assign(clients_total(), false);
#ifdef VTR_WEB_APP_SIM_HTTPS
    tls_side = std::make_unique<client_tls>(c.seed, n->ex);
    for (unsigned i = 0; i < tls_clients_total(); ++i)
      tls_slots.push_back(std::make_unique<client_slot>());
    sh.tls_succeeded.assign(tls_clients_total(), false);
#endif
  }
  // Cancels everything and runs until every task has finished, so no lease is out when
  // the pools go away (the app, then the network, then the client pools).
  ~sim_world() {
    stop.request_cancel();
#ifdef VTR_WEB_APP_SIM_HTTPS
    hog_stop.request_cancel();
#endif
    release();
    for (int i = 0; i < 600 && live_tasks() > 0; ++i)
      run_for(seconds(1));
    VTR_ASSERT(live_tasks() == 0);
    app.reset();
    flood_port.reset();
    n.reset();
  }

  // Starts the attackers; stop_attack() ends them all and waits until they have.
  void start_slowloris() {
    const auto server = app->st->interface().address;
    for (unsigned h = 0; h < cfg.attacker_hosts; ++h)
      for (unsigned k = 0; k < slow_per_attacker; ++k)
        n->ex.spawn(slowloris(*n, n->hosts[2 + client_hosts + h]->net, *attacker_pools[h], server,
                              attack, attack_stop.token()));
  }
  void start_floods() {
    n->ex.spawn(flood(*n, *flood_port, flood_pool, app->st->interface().address, app->mac, attack,
                      attack_stop.token()));
    n->ex.spawn(drain(*n, *flood_port, flood_pool, attack, attack_stop.token()));
  }
  void stop_attack() {
    attack_stop.request_cancel();
    run_for(seconds(5));
  }

  void start() {
    auto& ex = n->ex;
    [&](auto& h) { // generic: the branch not taken is not compiled
      if constexpr (std::remove_cvref_t<decltype(h)>::brings_up) {
        // The image's first phase (rpi.cpp): the USB bring-up, then the stack with the
        // MAC address it found.
        h.own_ex.spawn(h.bring_up());
        run_for(seconds(10));
        VTR_ASSERT(h.usb_up);
        h.build_stack(*n);
      }
    }(*app);
    app->own_ex.spawn(run_app(*app, stop.token()));
    app->own_ex.spawn(
        web_app::report::every(app->own_ex, seconds(30), counter_dump{this}, stop.token()));
    ex.spawn(dhcp_server(n->hosts[0]->net, cfg.lease_seconds, server_stats, stop.token()));
    ex.spawn(resolver(*n, n->hosts[1]->net, *app, sh, cfg.resolve_every, stop.token()));
    for (unsigned h = 0; h < client_hosts; ++h)
      for (unsigned k = 0; k < cfg.clients_per_host; ++k)
        ex.spawn(client(*n, n->hosts[2 + h]->net, *client_pools[h], sh, cfg.clients,
                        h * cfg.clients_per_host + k, stop.token()));
#ifdef VTR_WEB_APP_SIM_HTTPS
    for (unsigned h = 0; h < client_hosts; ++h)
      for (unsigned k = 0; k < cfg.tls_clients_per_host; ++k) {
        const unsigned id = h * cfg.tls_clients_per_host + k;
        ex.spawn(tls_client(*n, n->hosts[2 + h]->net, *client_pools[h], *tls_slots[id],
                            tls_side->cfg, sh, cfg.clients, id, stop.token()));
      }
#endif
  }

#ifdef VTR_WEB_APP_SIM_HTTPS
  // `count` hogs on `port` from the attacker hosts until stop_hogs().
  void start_hogs(std::uint16_t port, unsigned count) {
    const auto server = app->st->interface().address;
    for (unsigned i = 0; i < count; ++i) {
      const unsigned h = i % cfg.attacker_hosts;
      n->ex.spawn(hog(*n, n->hosts[2 + client_hosts + h]->net, *attacker_pools[h], server, port,
                      &hogs_opened, hog_stop.token()));
    }
  }
  void stop_hogs() {
    hog_stop.request_cancel();
    run_for(seconds(35)); // the hogs' connections closed by the server's deadlines
    hog_stop.reset();
  }
  unsigned tls_clients_served() const {
    unsigned k = 0;
    for (bool b : sh.tls_succeeded)
      k += b ? 1u : 0u;
    return k;
  }
#endif

  std::size_t live_tasks() const {
    return n->ex.stats().live_tasks + app->own_ex.stats().live_tasks;
  }
  unsigned clients_total() const { return client_hosts * cfg.clients_per_host; }
  unsigned tls_clients_total() const { return client_hosts * cfg.tls_clients_per_host; }

  // --- exhaustion: a pool kept empty ------------------------------------------------------
  // While starved, every lease the pool has free (now or once released) is taken and
  // held. release() gives everything back. (The timer heap has no capacity to exhaust:
  // decision 0093.)
  // `p`'s buffers held by the harness; a pool that grows (the Pi boards') is first refused
  // slabs, so it stays empty rather than growing as the harness takes from it.
  void starve(buffer_pool& p) {
    refuse_growth(*app, &p, true);
    starved.push_back(&p);
  }
  void starve_all_pools() {
    for (resource r : pool_resources)
      if (buffer_pool* p = app->pool(r))
        starve(*p);
  }
  // Every block of the app's frame classes taken: its frames go to the fallback (counted).
  void starve_frames() { starving_frames = true; }
  void release() {
    for (buffer_pool* p : starved)
      refuse_growth(*app, p, false);
    starved.clear();
    held.clear();
    starving_frames = false;
    auto& fs = app->a->frame_storage;
    for (void* p : frame_blocks)
      fs.deallocate(p, 512);
    frame_blocks.clear();
  }
  void hold_resources() {
    if (starving_frames) {
      auto& fs = app->a->frame_storage;
      for (;;) {
        const auto before = fs.fallbacks();
        void* p = fs.allocate(512);
        if (fs.fallbacks() != before) { // every class empty: give the fallback block back
          fs.deallocate(p, 512);
          ++harness_fallbacks;
          break;
        }
        frame_blocks.push_back(p);
      }
    }
    for (buffer_pool* p : starved)
      for (lease l = p->try_acquire(); !l.empty(); l = p->try_acquire())
        held.push_back(std::move(l));
  }

  bool pass() {
    ++passes;
    // The device model's own progress (the USB model moves a packet a pass, which silicon
    // does without the core) is progress, not the app's work.
    bool p = n->pass(); // both run every pass: no short circuit
    p = app->device_step() || p;
    bool a = app->own_ex.fire_timers() > 0;
    a |= app->own_ex.run_ready(64) > 0;
    a |= app->step();
    if (app->st)
      a |= app->st->poll();
    app_passes += a ? 1 : 0;
    hold_resources();
    return p || a;
  }
  // Runs `d` of virtual time. A loop that makes progress on every pass without letting
  // time advance (a spin on the single core) is stopped after a million passes and
  // counted in `spins`. A wait that ends at one of the app's own deadlines (its timers,
  // its polled sources) is counted in `app_wakeups`: what wakes the image's idle core.
  void run_for(duration d) {
    const instant end = n->w.now() + d;
    instant last = n->w.now();
    std::uint64_t same = 0;
    for (;;) {
      if (n->w.now() != last) {
        last = n->w.now();
        same = 0;
      } else if (++same > 1'000'000) {
        ++spins;
        return;
      }
      if (pass())
        continue;
      const instant app_next = std::min(app->own_ex.next_timer(), app->next_deadline());
      instant next = std::min({n->deadline(), app_next, n->w.next_event()});
      if (next > end)
        next = end;
      if (n->w.now() >= end)
        return;
      app_wakeups += next == app_next ? 1 : 0;
      n->w.wait(next);
    }
  }

  void set_link(bool up) {
    app->set_link(up);
    n->seg.config().loss = up ? cfg.link.loss : 1.0;
  }
  void flap(duration down) {
    set_link(false);
    run_for(down);
    set_link(true);
  }

  // Pauses the clients, lets connections close and TIME-WAIT expire, then samples.
  snapshot quiet_snapshot() {
    sh.paused = true;
#ifdef VTR_WEB_APP_SIM_HTTPS
    sh.tls_paused = true;
#endif
    run_for(minutes(10));
    snapshot s{};
    // Buffers leased, not buffers free: a pool that grows (the Pi boards') holds as many
    // free as its slabs have, which is not the same before and after a run.
    auto avail = [&](resource r) -> std::uint32_t {
      const buffer_pool* p = app->pool(r);
      return p ? p->count() - p->available() : 0;
    };
    s.conn = avail(resource::conn_pool);
    s.resp = avail(resource::resp_pool);
    s.mdns = avail(resource::mdns_pool);
    s.dhcp = avail(resource::dhcp_pool);
    s.tx = avail(resource::tx_pool);
    s.nic_rx = avail(resource::nic_rx_pool);
    s.rx = avail(resource::rx_pool);
    s.reasm = avail(resource::reasm_pool);
    s.tso = avail(resource::tso_pool);
    s.usb = avail(resource::usb_pool);
    s.bridge = app->bridge_pool.available();
    s.app_conns = app->st->connections_in_use();
    s.frames = app->a->frame_storage.in_use();
    for (unsigned h = 0; h < client_hosts; ++h)
      s.client_conns += n->hosts[2 + h]->net.connections_in_use();
    s.timers = n->ex.armed_timers() + app->own_ex.armed_timers();
    s.tasks = live_tasks();
#ifdef VTR_WEB_APP_SIM_HTTPS
    s.tls_slots = app->tls->server.slots_in_use();
    s.plain_active = app->tls->server.budget().active[0];
    s.tls_active = app->tls->server.budget().active[1];
#endif
    sh.paused = false;
#ifdef VTR_WEB_APP_SIM_HTTPS
    sh.tls_paused = false;
#endif
    return s;
  }

  unsigned clients_served() const {
    unsigned k = 0;
    for (bool b : sh.client_succeeded)
      k += b ? 1u : 0u;
    return k;
  }
  void report(const char* name) const {
    const auto& d = app->dhcp->stats();
    std::fprintf(
        stderr,
        "  %s: day %.2f; sessions ok %llu, failed %llu, refused %llu, local busy %llu, "
        "gave up %llu; clients served %u; resolved %u (failed %u, wrong %u); browsed %u "
        "(failed %u); dhcp "
        "renewals %u, reboots %u, discovers %u (client acks %llu); link events %u; "
        "http requests %llu, rejected connections %llu\n",
        name, static_cast<double>(n->w.now().ns) / 86400e9, static_cast<unsigned long long>(sh.ok),
        static_cast<unsigned long long>(sh.failed), static_cast<unsigned long long>(sh.refused),
        static_cast<unsigned long long>(sh.local_busy), static_cast<unsigned long long>(sh.gave_up),
        clients_served(), sh.resolved, sh.resolve_failures, sh.wrong_answers, sh.browsed,
        sh.browse_failures, server_stats.renewals, server_stats.reboots, server_stats.discovers,
        static_cast<unsigned long long>(d.acks), app->link_changes(),
        static_cast<unsigned long long>(app->a->http_stats.requests),
        static_cast<unsigned long long>(app->a->http_stats.rejected_connections));
  }

  // Connections by TCP state and the HTTP server's view (diagnostics for failed runs).
  void report_connections() const {
    auto dump = [](const char* who, const net::stack& st) {
      unsigned by_state[16]{};
      st.for_each_connection([&](const tcp::connection& c, auto, auto) {
        ++by_state[static_cast<unsigned>(c.current()) & 15];
      });
      std::fprintf(stderr, "    %s connections by state:", who);
      for (unsigned i = 0; i < 16; ++i)
        if (by_state[i])
          std::fprintf(stderr, " %u:%u", i, by_state[i]);
      const auto& s = st.stats();
      std::fprintf(stderr, "; bad_tcp %llu resets_sent %llu challenge_suppressed %llu\n",
                   static_cast<unsigned long long>(s.bad_tcp),
                   static_cast<unsigned long long>(s.tcp_resets_sent),
                   static_cast<unsigned long long>(s.challenge_acks_suppressed));
    };
    dump("app", *app->st);
    dump("client host 0", n->hosts[2]->net);
    const auto& hs = app->a->http_stats;
    std::fprintf(stderr, "    http: active %llu timeouts %llu bad_requests %llu connections %llu\n",
                 static_cast<unsigned long long>(hs.active),
                 static_cast<unsigned long long>(hs.timeouts),
                 static_cast<unsigned long long>(hs.bad_requests),
                 static_cast<unsigned long long>(hs.connections));
  }

  world_cfg cfg;
  std::vector<std::unique_ptr<fixed_buffer_pool<2048, 96>>> client_pools;
  std::vector<std::unique_ptr<fixed_buffer_pool<2048, 64>>> attacker_pools;
  fixed_buffer_pool<2048, 64> flood_pool;
  std::unique_ptr<network> n;
  std::unique_ptr<sim::packet_port> flood_port;
  attack_stats attack;
  io::cancel_source attack_stop;
  std::unique_ptr<app_host> app;
  shared_state sh;
  dhcp_server_stats server_stats;
  io::cancel_source stop;
  std::vector<buffer_pool*> starved;
  bool starving_frames = false;
  std::vector<void*> frame_blocks;
  std::uint64_t harness_fallbacks = 0;
  std::vector<lease> held;
  std::uint64_t passes = 0, app_passes = 0, spins = 0, app_wakeups = 0;
  // The images' counter dump every 30 s (report.hpp's every()): dumps made and the lines
  // they wrote.
  std::uint64_t dumps = 0, dump_lines = 0;
  struct counter_dump {
    sim_world* w;
    void operator()() const {
      ++w->dumps;
      w->app->a->counters(web_app::report::to_sink{&count_line, &w->dump_lines});
    }
    static void count_line(void* n, std::string_view) noexcept {
      ++*static_cast<std::uint64_t*>(n);
    }
  };
#ifdef VTR_WEB_APP_SIM_HTTPS
  std::unique_ptr<client_tls> tls_side;
  std::vector<std::unique_ptr<client_slot>> tls_slots;
  io::cancel_source hog_stop;
  std::uint64_t hogs_opened = 0;
#endif
};

// --- the link fault matrix's rows (scenarios.cpp) -----------------------------------------
// Each row is its own test case (and ctest test), so a row fails, and is timed, alone;
// together they took a minute and a half in a debug build.
enum class fault : std::uint8_t { clean, loss, duplicate, corrupt, vouched, jitter, all };
struct fault_row {
  const char* name;
  sim::link_config link;
  bool vouch_all = false;
};
fault_row fault_matrix_row(fault f);
} // namespace m1_sim
