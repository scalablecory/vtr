// Composition root: the M1 web application against the simulator (M1b item 4). The same
// app.hpp, native stack, DHCP client and mDNS responder as the bootable image, on the
// virtio-net driver over the simulated device model (with event indexes and checksum
// offload negotiated), bridged onto a simulated Ethernet segment. On the segment: a DHCP
// server, an mDNS resolver and 1,000 HTTP clients on ten client hosts, all on the native
// stack, all in virtual time and driven by fixed seeds.
//
// Scenarios (ctest cases):
//   - the link fault matrix: two virtual hours each under loss, duplication, corruption,
//     jitter (reordering) and all of them together, with a link flap;
//   - the long run: seven virtual days with one-hour leases (renewed every 30 minutes),
//     light loss, a link flap every 12 hours and a burst where all clients start at once;
//     pool, slot, timer and task counts sampled at quiet points on day 1 and day 7 must be
//     equal.
#include "app.hpp"
#include "sim_device.hpp"
#include "sim_network.hpp"

#include <algorithm>
#include <cstdio>
#include <memory>
#include <string_view>
#include <vtr/dhcp/dhcp.hpp>
#include <vtr/net/device.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/udp/udp.hpp>
#include <vtr/virtio/net.hpp>

using namespace vtr;
using namespace vtr::time;
using net::testing::addr;

namespace {
constexpr duration minutes(std::int64_t v) noexcept { return seconds(v * 60); }
constexpr duration hours(std::int64_t v) noexcept { return seconds(v * 3600); }
constexpr duration days(std::int64_t v) noexcept { return seconds(v * 86400); }

using network = net::testing::basic_sim_network<4096>;
using nic_type = virtio::net_device<virtio::testing::sim_net_device, virtio::testing::host_dma>;
using dhcp_client = dhcp::client<net::udp_socket, exec::executor, net::dhcp_host_adapter>;

constexpr unsigned client_hosts = 10, clients_per_host = 100;
constexpr std::uint8_t server_octet = 1, resolver_octet = 9, first_client_octet = 10;

// --- the application host ------------------------------------------------------------

struct app_host;

struct env {
  app_host* h;
  exec::executor& timers();
  exec::executor& spawner();
  net::tcp_listener& http_listener();
  net::udp_socket& mdns_socket();
  io::ipv4_address address() const noexcept;
  buffer_pool& conn_pool();
  buffer_pool& resp_pool();
  buffer_pool& mdns_pool();
  const char* name() const { return "simulated"; }
  const char* hostname() const { return "vtr"; }
  random::generator& rng();
  task<void> configure_network(io::cancel_token stop);
};

// The app's machine: the virtio device model, the driver, the stack, the DHCP client and
// the app, with the same pool sizes as the bootable image.
struct app_host {
  app_host(network& n, std::uint64_t seed)
      : port(n.seg, mac), rng(random::key{seed, 0x617070}), ex(&n.ex) {
    virtio::testing::sim_net_device::options o;
    dev = std::make_unique<virtio::testing::sim_net_device>(o);
    virtio::net_config nc;
    nc.queue_size = 128;
    dma_mem.resize(nic_type::memory_needed(128) + 64);
    auto mem = std::span(dma_mem).subspan(
        (64 - reinterpret_cast<std::uintptr_t>(dma_mem.data()) % 64) % 64,
        nic_type::memory_needed(128));
    VTR_ASSERT(nic.init(*dev, dma, mem, nic_rx_pool, nc).has_value());
    net::stack_config cfg{.secret = random::key{rng.next(), rng.next()}};
    cfg.mac = mac;
    tcp_mem.resize(net::stack::tcp_memory_needed(cfg));
    st.emplace(cfg, time::clock_ref(n.clock), tx_pool, tcp_mem);
    net::attach_device(*st, nic);
    st->enable_reassembly(reasm_pool);
    listener.emplace(*st->tcp_listen(80));
    mdns.emplace(*st->udp_bind(mdns::port));
    dhcp_sock.emplace(*st->udp_bind(dhcp::client_port));
    st->join_group(mdns::group);
    adapter.emplace(*st);
    dhcp::config dc{.seed = random::key{rng.next(), rng.next()}};
    dc.hostname = "vtr";
    dhcp.emplace(*dhcp_sock, n.ex, *adapter, mac, dhcp_pool, dc);
    e.h = this;
    a.emplace(e);
  }

  // Moves frames between the device model and the segment; true if any moved.
  bool pump() {
    bool moved = false;
    while (!dev->sent.empty()) {
      auto f = std::move(dev->sent.front());
      dev->sent.pop_front();
      lease l = bridge_pool.try_acquire();
      if (l.empty())
        break;
      std::memcpy(l.append(static_cast<std::uint32_t>(f.size())).data(), f.data(), f.size());
      (void)port.try_transmit(std::move(l));
      moved = true;
    }
    return moved;
  }

  const io::mac_address mac{{0x02, 0x76, 0x74, 0x72, 0x00, 0x02}};
  // Pools first: the driver, the stack and the sockets declared below hold their leases
  // until they are destroyed, so the pools must outlive them.
  fixed_buffer_pool<16384, 40> conn_pool;
  fixed_buffer_pool<4096, 40> resp_pool;
  fixed_buffer_pool<2048, 16> mdns_pool;
  fixed_buffer_pool<2048, 8> dhcp_pool;
  fixed_buffer_pool<2048, 256> tx_pool;
  fixed_buffer_pool<2048, 160> nic_rx_pool; // posted to the device
  fixed_buffer_pool<2048, 128> rx_pool;     // swapped in by the receive loop
  fixed_buffer_pool<9216, 4> reasm_pool;
  fixed_buffer_pool<2048, 64> bridge_pool;
  sim::packet_port port;
  random::generator rng;
  exec::executor* ex;
  std::unique_ptr<virtio::testing::sim_net_device> dev;
  virtio::testing::host_dma dma;
  std::vector<std::byte> dma_mem;
  nic_type nic;
  std::vector<std::byte> tcp_mem;
  std::optional<net::stack> st;
  std::optional<net::tcp_listener> listener;
  std::optional<net::udp_socket> mdns, dhcp_sock;
  std::optional<net::dhcp_host_adapter> adapter;
  std::optional<dhcp_client> dhcp;
  env e{};
  std::optional<web_app::app<env>> a;
  bool link_up = true;
  unsigned link_events = 0;
  // Mark every frame DATA_VALID, corrupted ones included: what the stack sees of a hostile
  // peer that sends garbage headers with correct checksums.
  bool vouch_all = false;
};

exec::executor& env::timers() { return *h->ex; }
exec::executor& env::spawner() { return *h->ex; }
net::tcp_listener& env::http_listener() { return *h->listener; }
net::udp_socket& env::mdns_socket() { return *h->mdns; }
io::ipv4_address env::address() const noexcept { return h->st->interface().address; }
buffer_pool& env::conn_pool() { return h->conn_pool; }
buffer_pool& env::resp_pool() { return h->resp_pool; }
buffer_pool& env::mdns_pool() { return h->mdns_pool; }
random::generator& env::rng() { return h->rng; }
task<void> env::configure_network(io::cancel_token stop) { co_await h->dhcp->run(stop); }

// Whether a host backend with checksum validation would mark this frame DATA_VALID: an
// unfragmented IPv4 TCP or UDP frame whose transport checksum is right. Corruption on the
// simulated wire must not be vouched for (a real backend checks before it says so).
bool l4_checksum_valid(std::span<const std::byte> f) {
  if (f.size() < 14 + 20 || f[12] != std::byte{0x08} || f[13] != std::byte{0x00})
    return false;
  auto pk = ip::parse(f.subspan(14), true);
  if (!pk || pk->h.more_fragments || pk->h.fragment_offset)
    return false;
  if (pk->h.protocol == ip::proto::tcp)
    return tcp::parse(pk->payload, pk->h.source, pk->h.destination, true).has_value();
  if (pk->h.protocol == ip::proto::udp)
    return udp::parse(pk->payload, pk->h.source, pk->h.destination, true).has_value();
  return false;
}

// Segment frames to the device model (the other direction is pump()).
task<void> bridge_in(app_host& h, io::cancel_token stop) {
  while (!stop.requested()) {
    auto c = co_await h.port.receive(h.bridge_pool.try_acquire(), stop);
    if (!c.status)
      co_return;
    h.dev->rx_flags =
        h.vouch_all || l4_checksum_valid(c.buffer.bytes()) ? virtio::net_hdr::data_valid : 0;
    (void)h.dev->deliver(c.buffer.bytes());
  }
}

// What the bootable image does on a config-change interrupt, here by polling.
task<void> watch_link(app_host& h, io::cancel_token stop) {
  while (!stop.requested()) {
    if (!co_await h.ex->sleep_for(milliseconds(100), stop))
      co_return;
    if (auto up = h.nic.link_changed()) {
      ++h.link_events;
      h.dhcp->link_changed(*up);
      h.a->responder.link_changed(*up);
    }
  }
}

task<void> run_app(app_host& h, io::cancel_token stop) {
  h.ex->spawn(net::receive_loop(*h.st, h.nic, h.rx_pool, stop));
  h.ex->spawn(bridge_in(h, stop));
  h.ex->spawn(watch_link(h, stop));
  co_await h.a->run(stop);
}

// --- the DHCP server ---------------------------------------------------------------------

struct dhcp_server_stats {
  unsigned discovers = 0, requests = 0, renewals = 0, reboots = 0, releases = 0;
};

std::size_t dhcp_reply(std::span<std::byte> out, const dhcp::message& req, dhcp::message_type type,
                       io::ipv4_address yi, std::uint32_t lease) {
  std::memset(out.data(), 0, 300);
  out[0] = std::byte{2};
  out[1] = std::byte{1};
  out[2] = std::byte{6};
  store_be32(out.data() + 4, req.xid);
  store_be16(out.data() + 10, req.flags);
  store_be32(out.data() + 16, yi.value);
  std::memcpy(out.data() + 28, req.chaddr.bytes.data(), 6);
  store_be32(out.data() + 236, dhcp::magic_cookie);
  std::size_t i = 240;
  auto opt = [&](std::uint8_t code, std::uint32_t v, std::size_t len) {
    out[i++] = std::byte{code};
    out[i++] = std::byte(static_cast<std::uint8_t>(len));
    if (len == 1)
      out[i] = std::byte(static_cast<std::uint8_t>(v));
    else
      store_be32(out.data() + i, v);
    i += len;
  };
  opt(53, static_cast<std::uint32_t>(type), 1);
  opt(54, addr(server_octet).value, 4);
  if (type != dhcp::message_type::nak) {
    opt(51, lease, 4);
    opt(1, 0xffffff00u, 4);
    opt(3, addr(server_octet).value, 4);
  }
  out[i++] = std::byte{255};
  return 300;
}

// Leases 10.0.0.50 to the app (the only DHCP client) and confirms it on every request.
task<void> dhcp_server(net::stack& st, std::uint32_t lease_seconds, dhcp_server_stats& s,
                       io::cancel_token stop) {
  auto sock = st.udp_bind(dhcp::server_port);
  VTR_ASSERT(sock.has_value());
  fixed_buffer_pool<2048, 8> pool;
  const io::ipv4_address offered = addr(50);
  while (!stop.requested()) {
    auto c = co_await sock->receive_from(pool.try_acquire(), stop);
    if (!c.status)
      co_return;
    auto m = dhcp::parse(c.buffer.bytes());
    if (!m || m->op != 1 || !m->type)
      continue;
    lease out = pool.try_acquire();
    io::ipv4_endpoint to{io::ipv4_address::broadcast(), dhcp::client_port};
    std::size_t n = 0;
    switch (*m->type) {
    case dhcp::message_type::discover:
      ++s.discovers;
      n = dhcp_reply(out.spare(), *m, dhcp::message_type::offer, offered, lease_seconds);
      break;
    case dhcp::message_type::request:
      ++s.requests;
      if (!m->ciaddr.is_any()) {
        ++s.renewals;
        to = {m->ciaddr, dhcp::client_port};
      } else if (m->requested && !m->server_id) {
        ++s.reboots;
      }
      n = dhcp_reply(out.spare(), *m, dhcp::message_type::ack, offered, lease_seconds);
      break;
    case dhcp::message_type::release:
      ++s.releases;
      continue;
    default:
      continue;
    }
    out.commit(static_cast<std::uint32_t>(n));
    (void)co_await sock->send_to(std::move(out), to);
  }
}

// --- the mDNS resolver -------------------------------------------------------------------

struct shared_state {
  io::ipv4_address server{}; // what the resolver last found for vtr.local
  bool paused = false;       // clients start no new sessions
  unsigned resolved = 0, resolve_failures = 0, wrong_answers = 0;
  // HTTP clients.
  std::uint64_t attempts = 0, ok = 0, failed = 0, gave_up = 0, refused = 0, local_busy = 0;
  std::vector<bool> client_succeeded;
  std::uint64_t active_sessions = 0;
};

// Legacy unicast query (as m1_test.py does) for vtr.local every `every`.
task<void> resolver(network& n, net::stack& st, app_host& app, shared_state& sh, duration every,
                    io::cancel_token stop) {
  auto sock = st.udp_bind(0);
  VTR_ASSERT(sock.has_value());
  fixed_buffer_pool<2048, 4> pool;
  dns::name qn;
  qn.assign("vtr.local");
  std::uint16_t id = 1;
  while (!stop.requested()) {
    auto l = pool.try_acquire();
    dns::writer w(l.spare());
    w.write_header({id, 0, 1, 0, 0, 0});
    w.write_question(qn, dns::type_a, dns::class_in);
    l.commit(static_cast<std::uint32_t>(w.size()));
    (void)co_await sock->send_to(std::move(l), {mdns::group, mdns::port});
    bool got = false;
    const instant end = n.ex.now() + seconds(2);
    while (!got && n.ex.now() < end) {
      io::cancel_source src;
      exec::executor::deadline dl(n.ex, src, end);
      auto c = co_await sock->receive_from(pool.try_acquire(), src.token());
      if (!c.status)
        break;
      dns::reader r(c.buffer.bytes());
      auto h = r.read_header();
      if (!h || !h->is_response() || h->id != id)
        continue;
      for (unsigned i = 0; i < h->qdcount; ++i) {
        dns::reader::question q;
        r.read_question(q);
      }
      for (unsigned i = 0; i < h->ancount && !got; ++i) {
        dns::reader::record rr;
        if (!r.read_record(rr))
          break;
        if (rr.type == dns::type_a && equal(rr.rname, qn) && rr.rdata.size() == 4) {
          got = true;
          sh.server = io::ipv4_address{load_be32(rr.rdata.data())};
          ++sh.resolved;
          if (sh.server != app.st->interface().address)
            ++sh.wrong_answers;
        }
      }
    }
    if (!got)
      ++sh.resolve_failures;
    ++id;
    if (!co_await n.ex.sleep_for(every, stop))
      co_return;
  }
}

// --- HTTP clients ------------------------------------------------------------------------

enum class outcome : std::uint8_t { ok, failed, refused, local_busy };

task<outcome> session(network& n, net::stack& st, buffer_pool& pool, io::ipv4_address server,
                      std::uint32_t id) {
  io::cancel_source src;
  exec::executor::deadline dl(n.ex, src, n.ex.now() + seconds(60));
  auto s = co_await st.tcp_connect({server, 80}, src.token());
  if (!s)
    co_return s.error() == io::error::no_buffer_space ? outcome::local_busy : outcome::failed;
  char req[96];
  const int len = std::snprintf(
      req, sizeof req, "GET /?c=%u HTTP/1.1\r\nHost: vtr.local\r\nConnection: close\r\n\r\n",
      static_cast<unsigned>(id));
  lease l = pool.try_acquire();
  if (l.empty())
    co_return outcome::local_busy;
  std::memcpy(l.append(static_cast<std::uint32_t>(len)).data(), req, static_cast<std::size_t>(len));
  if (!(co_await io::write_all(*s, std::move(l), src.token())).status)
    co_return outcome::failed;
  char got[512];
  std::size_t have = 0;
  for (;;) {
    auto c = co_await s->read(pool.try_acquire(), src.token());
    if (!c.status)
      co_return outcome::failed;
    if (*c.status == 0)
      break;
    const std::size_t k = std::min<std::size_t>(c.buffer.size(), sizeof got - have);
    std::memcpy(got + have, c.buffer.bytes().data(), k);
    have += k;
  }
  const std::string_view text(got, have);
  if (have == 0)
    co_return outcome::refused; // the server's connection cap closed it unanswered
  if (!text.starts_with("HTTP/1.1 200 OK\r\n") || text.find("Hello from vtr!") == text.npos)
    co_return outcome::failed;
  co_return outcome::ok;
}

struct client_cfg {
  duration think_min, think_max; // between sessions
  instant burst_until{};         // before this, start almost at once (the burst)
};

task<void> client(network& n, net::stack& st, buffer_pool& pool, shared_state& sh,
                  const client_cfg& cfg, std::uint32_t id, io::cancel_token stop) {
  random::generator g(random::key{0x636c69656e74, id});
  bool first = true;
  while (!stop.requested()) {
    duration wait = first && n.ex.now() < cfg.burst_until
                        ? milliseconds(g.between(0, 1000))
                        : nanoseconds(g.between(cfg.think_min.ns, cfg.think_max.ns));
    first = false;
    if (!co_await n.ex.sleep_for(wait, stop))
      co_return;
    if (sh.paused || sh.server.is_any())
      continue;
    // A session, retried with backoff when refused or failed (up to five tries).
    for (int attempt = 0;; ++attempt) {
      ++sh.attempts;
      ++sh.active_sessions;
      const outcome o = co_await session(n, st, pool, sh.server, id);
      --sh.active_sessions;
      if (o == outcome::ok) {
        ++sh.ok;
        sh.client_succeeded[id] = true;
        break;
      }
      (o == outcome::refused ? sh.refused : o == outcome::local_busy ? sh.local_busy : sh.failed)++;
      if (attempt == 4 || stop.requested()) {
        ++sh.gave_up;
        break;
      }
      if (!co_await n.ex.sleep_for(milliseconds(g.between(500, 4000) << attempt), stop))
        co_return;
    }
  }
}

// --- the world ---------------------------------------------------------------------------

struct world_cfg {
  std::uint64_t seed = 1;
  sim::link_config link{};
  std::uint32_t lease_seconds = 3600;
  client_cfg clients{minutes(30), minutes(90)};
  duration resolve_every = minutes(5);
  bool vouch_all = false;
};

struct snapshot {
  std::uint32_t conn, resp, mdns, dhcp, tx, nic_rx, rx, reasm, bridge;
  std::size_t app_conns, client_conns, timers, tasks;
  bool operator==(const snapshot&) const = default;
};

struct sim_world {
  explicit sim_world(const world_cfg& c) : cfg(c), n(std::make_unique<network>(c.seed, c.link)) {
    n->add_host(server_octet);
    n->add_host(resolver_octet);
    for (unsigned i = 0; i < client_hosts; ++i)
      n->add_host(static_cast<std::uint8_t>(first_client_octet + i));
    app = std::make_unique<app_host>(*n, c.seed);
    app->vouch_all = c.vouch_all;
    for (unsigned i = 0; i < client_hosts; ++i)
      client_pools.push_back(std::make_unique<fixed_buffer_pool<2048, 96>>());
    sh.client_succeeded.assign(client_hosts * clients_per_host, false);
  }
  // Cancels everything and runs until every task has finished, so no lease is out when
  // the pools go away (the app, then the network, then the client pools).
  ~sim_world() {
    stop.request_cancel();
    for (int i = 0; i < 600 && n->ex.stats().live_tasks > 0; ++i)
      run_for(seconds(1));
    VTR_ASSERT(n->ex.stats().live_tasks == 0);
    app.reset();
    n.reset();
  }

  void start() {
    auto& ex = n->ex;
    ex.spawn(run_app(*app, stop.token()));
    ex.spawn(dhcp_server(n->hosts[0]->net, cfg.lease_seconds, server_stats, stop.token()));
    ex.spawn(resolver(*n, n->hosts[1]->net, *app, sh, cfg.resolve_every, stop.token()));
    for (unsigned h = 0; h < client_hosts; ++h)
      for (unsigned k = 0; k < clients_per_host; ++k)
        ex.spawn(client(*n, n->hosts[2 + h]->net, *client_pools[h], sh, cfg.clients,
                        h * clients_per_host + k, stop.token()));
  }

  bool pass() {
    bool p = n->pass();
    p |= app->nic.poll();
    p |= app->pump();
    p |= app->st->poll();
    return p;
  }
  void run_for(duration d) {
    const instant end = n->w.now() + d;
    for (;;) {
      if (pass())
        continue;
      instant next = std::min({n->deadline(), app->st->next_deadline(), n->w.next_event()});
      if (next > end)
        next = end;
      if (n->w.now() >= end)
        return;
      n->w.wait(next);
    }
  }

  void set_link(bool up) {
    app->dev->link = up;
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
    run_for(minutes(10));
    snapshot s{};
    s.conn = app->conn_pool.available();
    s.resp = app->resp_pool.available();
    s.mdns = app->mdns_pool.available();
    s.dhcp = app->dhcp_pool.available();
    s.tx = app->tx_pool.available();
    s.nic_rx = app->nic_rx_pool.available();
    s.rx = app->rx_pool.available();
    s.reasm = app->reasm_pool.available();
    s.bridge = app->bridge_pool.available();
    s.app_conns = app->st->connections_in_use();
    for (unsigned h = 0; h < client_hosts; ++h)
      s.client_conns += n->hosts[2 + h]->net.connections_in_use();
    s.timers = n->ex.armed_timers();
    s.tasks = n->ex.stats().live_tasks;
    sh.paused = false;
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
        "gave up %llu; clients served %u; resolved %u (failed %u, wrong %u); dhcp "
        "renewals %u, reboots %u, discovers %u (client acks %llu); link events %u; "
        "http requests %llu, rejected connections %llu\n",
        name, static_cast<double>(n->w.now().ns) / 86400e9, static_cast<unsigned long long>(sh.ok),
        static_cast<unsigned long long>(sh.failed), static_cast<unsigned long long>(sh.refused),
        static_cast<unsigned long long>(sh.local_busy), static_cast<unsigned long long>(sh.gave_up),
        clients_served(), sh.resolved, sh.resolve_failures, sh.wrong_answers, server_stats.renewals,
        server_stats.reboots, server_stats.discovers, static_cast<unsigned long long>(d.acks),
        app->link_events, static_cast<unsigned long long>(app->a->http_stats.requests),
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
  std::unique_ptr<network> n;
  std::unique_ptr<app_host> app;
  shared_state sh;
  dhcp_server_stats server_stats;
  io::cancel_source stop;
};
} // namespace

TEST_CASE("m1-sim: the link fault matrix, one virtual hour each, with a link flap") {
  struct row {
    const char* name;
    sim::link_config link;
    bool vouch_all = false;
  };
  auto with = [](auto f) {
    sim::link_config l;
    f(l);
    return l;
  };
  const row rows[] = {
      {"clean", {}},
      {"loss 2%", with([](auto& l) { l.loss = 0.02; })},
      {"duplicate 2%", with([](auto& l) { l.duplicate = 0.02; })},
      {"corrupt 1%", with([](auto& l) { l.corrupt = 0.01; })},
      // Corrupted headers that pass the checksum (the device vouches for every frame).
      {"corrupt 1%, checksums vouched for", with([](auto& l) { l.corrupt = 0.01; }), true},
      {"jitter 3 ms (reordering)", with([](auto& l) { l.jitter = milliseconds(3); })},
      {"all of them", with([](auto& l) {
         l.loss = 0.01;
         l.duplicate = 0.01;
         l.corrupt = 0.005;
         l.jitter = milliseconds(2);
       })},
  };
  std::uint64_t seed = 11;
  for (const row& r : rows) {
    world_cfg c;
    c.seed = seed++;
    c.link = r.link;
    c.vouch_all = r.vouch_all;
    c.lease_seconds = 300; // renewals every 2.5 minutes
    c.clients = {minutes(5), minutes(20), instant{seconds(60).ns}};
    sim_world w(c);
    w.start();
    w.run_for(minutes(25));
    w.flap(seconds(30));
    w.run_for(minutes(35));
    w.report(r.name);
    if (w.sh.gave_up)
      w.report_connections();
    CHECK(w.app->dhcp->current() == dhcp::state::bound);
    CHECK(w.app->st->interface().address == addr(50));
    CHECK(w.server_stats.renewals >= 20u);
    CHECK_EQ(w.sh.wrong_answers, 0u);
    CHECK(w.sh.resolved >= 10u);
    CHECK_EQ(w.clients_served(), client_hosts * clients_per_host);
    CHECK_EQ(w.sh.gave_up, 0u);
    CHECK_EQ(w.app->link_events, 2u);
  }
}

TEST_CASE("m1-sim: seven virtual days, 1,000 clients, renewals and flaps, no growth") {
  world_cfg c;
  c.seed = 7;
  c.link.loss = 0.002;
  c.link.jitter = microseconds(200);
  c.clients = {minutes(60), minutes(180), instant{seconds(60).ns}};
  sim_world w(c);
  w.start();
  // Day 1 with a flap at hour 12; then the first sample.
  w.run_for(hours(12));
  w.flap(seconds(60));
  w.run_for(hours(12) - seconds(60) - minutes(10));
  const snapshot day1 = w.quiet_snapshot();
  w.report("day 1");
  const std::uint64_t ok1 = w.sh.ok;
  // Days 2 to 7, a flap every 12 hours.
  for (int half = 2; half < 14; ++half) {
    w.run_for(hours(12) - seconds(60));
    w.flap(seconds(60));
  }
  w.run_for(hours(12) - minutes(10));
  const snapshot day7 = w.quiet_snapshot();
  w.report("day 7");
  CHECK(w.n->w.now().ns >= days(7).ns);
  CHECK(day1 == day7);
  if (!(day1 == day7))
    std::fprintf(stderr,
                 "  pools conn %u/%u resp %u/%u mdns %u/%u dhcp %u/%u tx %u/%u nic %u/%u rx %u/%u "
                 "conns %zu/%zu clients %zu/%zu timers %zu/%zu tasks %zu/%zu\n",
                 day1.conn, day7.conn, day1.resp, day7.resp, day1.mdns, day7.mdns, day1.dhcp,
                 day7.dhcp, day1.tx, day7.tx, day1.nic_rx, day7.nic_rx, day1.rx, day7.rx,
                 day1.app_conns, day7.app_conns, day1.client_conns, day7.client_conns, day1.timers,
                 day7.timers, day1.tasks, day7.tasks);
  CHECK_EQ(day7.conn, 40u); // every connection buffer back
  CHECK_EQ(day7.app_conns, 0u);
  CHECK(w.server_stats.renewals >= 300u); // one-hour leases renewed at T1, 7 days
  CHECK(w.app->dhcp->current() == dhcp::state::bound);
  CHECK(w.app->st->interface().address == addr(50));
  CHECK_EQ(w.server_stats.discovers, 1u); // never lost the lease: flaps confirm it
  CHECK_EQ(w.server_stats.reboots, 13u);  // one INIT-REBOOT per link return (13 flaps)
  CHECK_EQ(w.clients_served(), client_hosts * clients_per_host);
  CHECK(w.sh.ok - ok1 > 50000u);
  CHECK_EQ(w.sh.gave_up, 0u);
  CHECK_EQ(w.sh.wrong_answers, 0u);
  CHECK_EQ(w.app->link_events, 26u);
}
