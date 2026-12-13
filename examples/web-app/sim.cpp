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
//     equal.
//
// Built with VTR_WEB_APP_SIM_E1000E or VTR_WEB_APP_SIM_IGB (m1_sim_e1000e, m1_sim_igb),
// the twin runs the Intel driver of the image of that name over its register model
// (hal/e1000/tests/sim_nic.hpp) in place of virtio-net, without segmentation offload (the
// driver offers none) or checksum vouching; the link faults and flaps are the same.
//
// Built with VTR_WEB_APP_SIM_HTTPS (m1_sim_https), the twin is the TLS build's (M4,
// https.hpp): the app serves plain HTTP on port 80 and HTTPS on 443 under one connection
// budget, with the test credentials and an HMAC-DRBG from the seed; 40 HTTPS clients join
// the 1,000 plain ones, and the "m1-sim https" cases run both under the link faults and
// check that a flood on either port does not starve the other.
//
// Sections, in order (each opens with a "// --- " banner): the application host; the DHCP
// server; the mDNS resolver; HTTP clients; HTTPS clients; attackers; the world; scenarios;
// one resource exhausted at a time; long runs and idle timeouts; HTTPS scenarios.
#include "app.hpp"
#include "native.hpp"
#include "report_net.hpp"
#include "sim_network.hpp"
#ifdef VTR_WEB_APP_SIM_HTTPS
#include "https.hpp"
#include "test_credentials.hpp"

#include "credentials_check.hpp"

#include <vtr/random/entropy.hpp>
#include <vtr/tls/client.hpp>
#endif
#if defined(VTR_WEB_APP_SIM_E1000E) || defined(VTR_WEB_APP_SIM_IGB)
#define VTR_WEB_APP_SIM_INTEL 1
#include "sim_nic.hpp"
#else
#include "sim_device.hpp"
#endif

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <string_view>
#include <sys/wait.h>
#include <unistd.h>
#include <vtr/dhcp/dhcp.hpp>
#include <vtr/io/testing/failing.hpp>
#include <vtr/net/device.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/tcp/tcp.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/udp/udp.hpp>
#ifndef VTR_WEB_APP_SIM_INTEL
#include <vtr/virtio/net.hpp>
#endif

using namespace vtr;
using namespace vtr::time;
using net::testing::addr;

namespace {
constexpr duration minutes(std::int64_t v) noexcept { return seconds(v * 60); }
constexpr duration hours(std::int64_t v) noexcept { return seconds(v * 3600); }
constexpr duration days(std::int64_t v) noexcept { return seconds(v * 86400); }

using network = net::testing::basic_sim_network<4096>;
// The device model and driver, and what the scenarios do to the device through them.
#ifdef VTR_WEB_APP_SIM_INTEL
#ifdef VTR_WEB_APP_SIM_E1000E
using nic_chip = e1000::e1000e_chip;
constexpr const char* nic_group = "e1000e";
#else
using nic_chip = e1000::igb_chip;
constexpr const char* nic_group = "igb";
#endif
using device_model = e1000::testing::sim_nic<nic_chip>;
using device_dma = e1000::testing::host_dma;
using nic_type = e1000::nic_device<device_model::space::bus_type, device_dma, nic_chip>;
constexpr bool device_segments = false;
constexpr std::size_t ring_align = 128;
void set_device_link(device_model& d, bool up) { d.set_link(up); }
void hold_device_tx(device_model& d) { d.tx_paused = true; }
void release_device_tx(device_model& d) {
  d.tx_paused = false;
  d.run_tx();
}
std::uint64_t device_gso_pieces(const device_model&) { return 0; }
[[maybe_unused]] std::uint64_t device_gso_frames(const device_model&) { return 0; }
#else
using device_model = virtio::testing::sim_net_device;
using device_dma = virtio::testing::host_dma;
using nic_type = virtio::net_device<device_model, device_dma>;
constexpr const char* nic_group = "virtio";
constexpr bool device_segments = true;
constexpr std::size_t ring_align = 64;
void set_device_link(device_model& d, bool up) { d.link = up; }
void hold_device_tx(device_model& d) { d.hold_tx = true; }
void release_device_tx(device_model& d) { d.release_tx(); }
std::uint64_t device_gso_pieces(const device_model& d) { return d.gso_pieces; }
[[maybe_unused]] std::uint64_t device_gso_frames(const device_model& d) { return d.gso_frames; }
#endif
using dhcp_client = dhcp::client<net::udp_socket, exec::executor, notifying_dhcp_host>;

constexpr unsigned client_hosts = 10;

// AddressSanitizer (linux-asan) runs the scenarios three to five times slower than the debug
// build, the TLS handshakes and KeyUpdates most: the long ones take a smaller size there,
// one at which their claims still hold (CLAUDE.md, "Three tiers of testing"). linux-gcc
// and linux-clang run the full size.
#if defined(__SANITIZE_ADDRESS__)
#define VTR_WEB_APP_SIM_SMALL 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define VTR_WEB_APP_SIM_SMALL 1
#endif
#endif
#ifdef VTR_WEB_APP_SIM_SMALL
constexpr bool sanitized = true;
#else
constexpr bool sanitized = false;
#endif
constexpr std::uint8_t server_octet = 1, resolver_octet = 9, first_client_octet = 10;

// --- the application host ------------------------------------------------------------

struct app_host;

struct env {
  app_host* h;
  static constexpr bool address_events = true; // app_host wires the DHCP host's hook
  exec::executor& timers();
  exec::executor& spawner();
  net::tcp_listener& http_listener();
  net::udp_socket& mdns_socket();
  io::ipv4_address address() const noexcept;
  bool on_link(io::ipv4_address a) const noexcept;
  buffer_pool& conn_pool();
  buffer_pool& resp_pool();
  buffer_pool& mdns_pool();
  const char* name() const { return "simulated"; }
  const char* hostname() const { return "vtr"; }
  random::generator& rng();
  task<void> configure_network(io::cancel_token stop);
  static constexpr bool stats_route = true;
  template <class Emit>
  void report_counters(Emit&& emit) const;
#ifdef VTR_WEB_APP_SIM_HTTPS
  web_app::https_server<net::tcp_listener>& https();
  net::tcp_listener& https_listener();
#endif
};

#ifdef VTR_WEB_APP_SIM_HTTPS
// Wall time in the simulation: 2026-12-01 plus the virtual time, inside the test
// certificates' validity (2026 to 2126).
struct virtual_wall_clock {
  exec::executor* ex;
  std::uint64_t unix_ms() const noexcept {
    return 1'796'083'200'000ull + static_cast<std::uint64_t>(ex->now().ns / 1'000'000);
  }
};
crypto::hmac_drbg make_drbg(random::seeded_source& s) {
  auto d = crypto::hmac_drbg::instantiate({.entropy = random::entropy_ref(s)});
  VTR_ASSERT(d.has_value());
  return std::move(*d);
}
web_app::tls_signer test_key() {
  std::array<std::byte, 32> d{};
  for (std::size_t i = 0; i < d.size(); ++i)
    d[i] = static_cast<std::byte>(web_app::credentials::key[i]);
  auto k = web_app::tls_signer::from_private(d);
  VTR_ASSERT(k.has_value());
  return std::move(*k);
}
// The app host's TLS configuration: the test credentials, a DRBG from the seed.
struct server_tls {
  server_tls(std::uint64_t seed, exec::executor& ex) : entropy(seed ^ 0x746c73), clock{&ex} {}
  random::seeded_source entropy;
  crypto::hmac_drbg drbg = make_drbg(entropy);
  virtual_wall_clock clock;
  web_app::tls_signer key = test_key();
  // The leaf and its intermediate: the clients trust the root alone, so every handshake
  // checks that the server sends the whole chain (review M4R-8).
  std::array<std::span<const std::byte>, web_app::compiled_chain_length> chain =
      web_app::compiled_chain();
  web_app::https_server<net::tcp_listener> server{
      {.random = drbg,
       .clock = tls::clock_ref(clock),
       .credentials = web_app::tls_credentials(chain, key)}};
};
#endif

// The app's machine: the virtio device model, the driver, the stack, the DHCP client and
// the app, with the same pool sizes as the bootable image.
struct app_host {
  app_host(network& n, std::uint64_t seed)
      : port(n.seg, mac), rng(random::key{seed, 0x617070}), own_ex(time::clock_ref(n.clock)),
        ex(&own_ex) {
#ifdef VTR_WEB_APP_SIM_INTEL
    device_model::options o;
    o.mac = mac; // what the image reads from receive address 0
    dev = std::make_unique<device_model>(dma, o);
    e1000::nic_config nc;
    nc.rx_ring = 128;
    nc.tx_ring = 128;
    nc.rx_vector = 0; // as the image: receive interrupts re-armed, link changes acknowledged
    nc.link_vector = 1;
    const std::size_t need = nic_type::memory_needed(128, 128);
#else
    device_model::options o;
    dev = std::make_unique<device_model>(o);
    virtio::net_config nc;
    nc.queue_size = 128;
    const std::size_t need = nic_type::memory_needed(128);
#endif
    dma_mem.resize(need + ring_align);
    auto mem = std::span(dma_mem).subspan(
        (ring_align - reinterpret_cast<std::uintptr_t>(dma_mem.data()) % ring_align) % ring_align,
        need);
#ifdef VTR_WEB_APP_SIM_INTEL
    VTR_ASSERT(nic.init(dev->bus(), dma, mem, nic_rx_pool, nc).has_value());
#else
    VTR_ASSERT(nic.init(*dev, dma, mem, nic_rx_pool, nc).has_value());
#endif
    net::stack_config cfg{.secret = random::key{rng.next(), rng.next()}};
    cfg.mac = mac;
    apply_native_config(cfg);
    tcp_mem.resize(native_stack::tcp_memory_needed(cfg));
    st.emplace(cfg, time::clock_ref(n.clock), tx_pool, tcp_mem);
    net::attach_device(*st, nic);
    st->enable_reassembly(reasm_pool);
    st->use_segmentation(tso_pool);
    listener.emplace(*st->tcp_listen(80));
    mdns.emplace(*st->udp_bind(mdns::port));
    dhcp_sock.emplace(*st->udp_bind(dhcp::client_port));
    st->join_group(mdns::group);
    adapter.emplace(*st);
    dhcp::config dc{.seed = random::key{rng.next(), rng.next()}};
    dc.hostname = "vtr";
    dhcp.emplace(*dhcp_sock, own_ex, *adapter, mac, dhcp_pool, dc);
    net::report_address_loss(*st, *dhcp);
#ifdef VTR_WEB_APP_SIM_HTTPS
    tls = std::make_unique<server_tls>(seed, own_ex);
    secure.emplace(*st->tcp_listen(443));
#endif
    e.h = this;
    a.emplace(e);
    // As the images do: the address reaches the responder from the DHCP host, not a poll.
    adapter->on_change([](void* p) noexcept { static_cast<app_host*>(p)->a->address_changed(); },
                       this);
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
  fixed_buffer_pool<2048, 160> nic_rx_pool; // posted to the device (128, MRG_RXBUF)
  // Swapped in by the receive loop: the ring ends up holding 128 of these, so 128 more
  // are spare, as in the image (384, 256 posted).
  fixed_buffer_pool<2048, 256> rx_pool;
  fixed_buffer_pool<9216, native_limits.reassembly> reasm_pool;
  // Segmentation offload, as the image (review P9R-5): the device model offers HOST_TSO4/6
  // and cuts each large frame; a response longer than one segment (/stats) uses it.
  fixed_buffer_pool<65536, 8> tso_pool;
  fixed_buffer_pool<2048, 64> bridge_pool;
  sim::packet_port port;
  random::generator rng;
  // The app's own executor, sized as on the images: its tasks and timers only (the
  // simulated hosts run on the network's), so its timer heap can be filled on its own.
  exec::fixed_executor<web_app::executor_timers> own_ex;
  exec::executor* ex;
  std::unique_ptr<device_model> dev;
  device_dma dma;
  std::vector<std::byte> dma_mem;
  nic_type nic;
  std::vector<std::byte> tcp_mem;
  std::optional<native_stack> st;
  std::optional<net::tcp_listener> listener;
  std::optional<net::udp_socket> mdns, dhcp_sock;
  std::optional<notifying_dhcp_host> adapter;
  std::optional<dhcp_client> dhcp;
#ifdef VTR_WEB_APP_SIM_HTTPS
  std::unique_ptr<server_tls> tls;
  std::optional<net::tcp_listener> secure;
#endif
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
bool env::on_link(io::ipv4_address a) const noexcept { return h->st->interface().on_link(a); }
buffer_pool& env::conn_pool() { return h->conn_pool; }
buffer_pool& env::resp_pool() { return h->resp_pool; }
buffer_pool& env::mdns_pool() { return h->mdns_pool; }
random::generator& env::rng() { return h->rng; }
task<void> env::configure_network(io::cancel_token stop) { co_await h->dhcp->run(stop); }
#ifdef VTR_WEB_APP_SIM_HTTPS
web_app::https_server<net::tcp_listener>& env::https() { return h->tls->server; }
net::tcp_listener& env::https_listener() { return *h->secure; }
#endif
// The same groups as the bootable image (uefi.cpp).
template <class Emit>
void env::report_counters(Emit&& emit) const {
  web_app::report::stack(emit, *h->st);
  web_app::report::dhcp(emit, h->dhcp->stats());
  const auto& v = h->nic.stats();
#ifdef VTR_WEB_APP_SIM_INTEL
  const telemetry::counter vc[] = {{"rx_frames", v.rx_frames},
                                   {"tx_frames", v.tx_frames},
                                   {"tx_full", v.tx_full},
                                   {"rx_errors", v.rx_errors},
                                   {"rx_fragmented", v.rx_fragmented},
                                   {"rx_bad_length", v.rx_bad_length},
                                   {"interrupt_rearms", v.interrupt_rearms},
                                   {"link_changes", v.link_changes}};
#else
  const telemetry::counter vc[] = {
      {"rx_frames", v.rx_frames}, {"tx_frames", v.tx_frames},       {"tx_full", v.tx_full},
      {"bad_used", v.bad_used},   {"link_changes", v.link_changes}, {"needs_reset", v.needs_reset}};
#endif
  emit(nic_group, std::span<const telemetry::counter>(vc));
  web_app::report::executor(emit, *h->ex);
  web_app::report::pool(emit, "pool.conn", h->conn_pool);
  web_app::report::pool(emit, "pool.resp", h->resp_pool);
  web_app::report::pool(emit, "pool.mdns", h->mdns_pool);
  web_app::report::pool(emit, "pool.dhcp", h->dhcp_pool);
  web_app::report::pool(emit, "pool.tx", h->tx_pool);
  web_app::report::pool(emit, "pool.rx", h->rx_pool);
  web_app::report::pool(emit, "pool.reasm", h->reasm_pool);
  web_app::report::pool(emit, "pool.tso", h->tso_pool);
}

// Whether a host backend with checksum validation would mark this frame DATA_VALID: an
// unfragmented IPv4 TCP or UDP frame whose transport checksum is right. Corruption on the
// simulated wire must not be vouched for (a real backend checks before it says so). The
// Intel twins vouch for nothing (the driver reports no receive checksum).
[[maybe_unused]] bool l4_checksum_valid(std::span<const std::byte> f) {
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
#ifndef VTR_WEB_APP_SIM_INTEL
    h.dev->rx_flags =
        h.vouch_all || l4_checksum_valid(c.buffer.bytes()) ? virtio::net_hdr::data_valid : 0;
#endif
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

task<bool> browse(network& n, net::udp_socket& sock, buffer_pool& pool, std::uint16_t id,
                  const char* type_name = "_http._tcp.local", std::uint16_t want_port = 80);

// Legacy unicast query (as m1_test.py does) for vtr.local every `every`, and a DNS-SD browse
// after each answer.
task<void> resolver(network& n, net::stack& st, app_host& app, shared_state& sh, duration every,
                    io::cancel_token stop) {
  auto sock = st.udp_bind(0);
  VTR_ASSERT(sock.has_value());
  fixed_buffer_pool<2048, 4> pool;
  dns::name qn;
  qn.assign("vtr.local");
  std::uint16_t id = 1;
  while (!stop.requested()) {
    bool got = false;
    // Up to three tries, a second apart, as a one-shot querier retries a lost query or
    // answer (RFC 6762 5.1); a failure is then a responder that is not answering.
    for (int attempt = 0; attempt < 3 && !got; ++attempt) {
      auto l = pool.try_acquire();
      dns::writer w(l.spare());
      w.write_header({id, 0, 1, 0, 0, 0});
      w.write_question(qn, dns::type_a, dns::class_in);
      l.commit(static_cast<std::uint32_t>(w.size()));
      (void)co_await sock->send_to(std::move(l), {mdns::group, mdns::port});
      const instant end = n.ex.now() + seconds(1);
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
    }
    if (!got)
      ++sh.resolve_failures;
    else if (co_await browse(n, *sock, pool, static_cast<std::uint16_t>(id | 0x8000)))
      ++sh.browsed;
    else
      ++sh.browse_failures;
    ++id;
    if (!co_await n.ex.sleep_for(every, stop))
      co_return;
  }
}

// One legacy unicast DNS-SD browse (RFC 6763 4): true if the answer holds the PTR for the
// web app's instance, its SRV (port 80, on vtr.local) and the A record as additional data.
// Up to three tries, a second apart.
task<bool> browse(network& n, net::udp_socket& sock, buffer_pool& pool, std::uint16_t id,
                  const char* type_name, std::uint16_t want_port) {
  dns::name type, host;
  type.assign(type_name);
  host.assign("vtr.local");
  for (int attempt = 0; attempt < 3; ++attempt) {
    auto l = pool.try_acquire();
    dns::writer w(l.spare());
    w.write_header({id, 0, 1, 0, 0, 0});
    w.write_question(type, dns::type_ptr, dns::class_in);
    l.commit(static_cast<std::uint32_t>(w.size()));
    (void)co_await sock.send_to(std::move(l), {mdns::group, mdns::port});
    const instant end = n.ex.now() + seconds(1);
    while (n.ex.now() < end) {
      io::cancel_source src;
      exec::executor::deadline dl(n.ex, src, end);
      auto c = co_await sock.receive_from(pool.try_acquire(), src.token());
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
      bool ptr = false, srv = false, a = false;
      for (unsigned i = 0; i < unsigned{h->ancount} + h->nscount + h->arcount; ++i) {
        dns::reader::record rr;
        if (!r.read_record(rr))
          break;
        if (rr.type == dns::type_ptr && equal(rr.rname, type))
          ptr = true;
        if (rr.type == dns::type_srv && rr.rdata.size() == 6 + host.size &&
            load_be16(rr.rdata.data() + 4) == want_port &&
            std::memcmp(rr.rdata.data() + 6, host.bytes, host.size) == 0)
          srv = true;
        if (rr.type == dns::type_a && equal(rr.rname, host))
          a = true;
      }
      if (ptr && srv && a)
        co_return true;
    }
  }
  co_return false;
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

// One GET of `path` on a new connection; the whole response (head and body) into `out`.
task<void> fetch(network& n, net::stack& st, buffer_pool& pool, io::ipv4_address server,
                 std::string_view path, std::string& out) {
  io::cancel_source src;
  exec::executor::deadline dl(n.ex, src, n.ex.now() + seconds(30));
  auto s = co_await st.tcp_connect({server, 80}, src.token());
  if (!s)
    co_return;
  char req[128];
  const int len = std::snprintf(req, sizeof req,
                                "GET %.*s HTTP/1.1\r\nHost: vtr.local\r\n"
                                "Connection: close\r\n\r\n",
                                static_cast<int>(path.size()), path.data());
  lease l = pool.try_acquire();
  std::memcpy(l.append(static_cast<std::uint32_t>(len)).data(), req, static_cast<std::size_t>(len));
  if (!(co_await io::write_all(*s, std::move(l), src.token())).status)
    co_return;
  for (;;) {
    auto c = co_await s->read(pool.try_acquire(), src.token());
    if (!c.status || *c.status == 0)
      break;
    const auto b = c.buffer.bytes();
    out.append(reinterpret_cast<const char*>(b.data()), b.size());
  }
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

// One HTTPS session on a new connection: the handshake (the chain verified against the test
// root for vtr.local), GET /, the response read to the server's close_notify.
task<outcome> tls_session(network& n, net::stack& st, buffer_pool& pool, client_slot& sl,
                          const tls_client_config& cfg, io::ipv4_address server, std::uint32_t id) {
  io::cancel_source src;
  exec::executor::deadline dl(n.ex, src, n.ex.now() + seconds(60));
  auto s = co_await st.tcp_connect({server, 443}, src.token());
  if (!s)
    co_return s.error() == io::error::no_buffer_space ? outcome::local_busy : outcome::failed;
  using conn_t = tls::client<web_app::tls_provider>;
  conn_t conn(cfg, sl.storage);
  tls::stream_state<conn_t, net::tcp_stream> state(
      conn, std::move(*s), tls::stream_buffers{.in = sl.in, .out = sl.out, .plain = sl.plain});
  outcome o = outcome::failed;
  if (auto h = co_await state.handshake(src.token()); !h) {
    // Closed before a word: the server's budget refused the connection.
    if (h.error() == io::error::connection_reset && !state.failure())
      o = outcome::refused;
  } else {
    auto hs = state.handle();
    char req[96];
    const int len = std::snprintf(
        req, sizeof req, "GET /?t=%u HTTP/1.1\r\nHost: vtr.local\r\nConnection: close\r\n\r\n",
        static_cast<unsigned>(id));
    lease l = pool.try_acquire();
    if (!l.empty()) {
      std::memcpy(l.append(static_cast<std::uint32_t>(len)).data(), req,
                  static_cast<std::size_t>(len));
      if ((co_await hs.write(std::move(l), src.token(), io::write_option::flush)).status) {
        std::string got;
        for (;;) {
          auto c = co_await hs.read(pool.try_acquire(), src.token());
          if (!c.status || *c.status == 0)
            break;
          const auto b = c.buffer.bytes();
          got.append(reinterpret_cast<const char*>(b.data()), b.size());
        }
        if (got.starts_with("HTTP/1.1 200 OK\r\n") && got.find("Hello from vtr!") != got.npos)
          o = outcome::ok;
      }
    }
  }
  state.close();
  co_await state.quiesce();
  co_return o;
}

// An HTTPS client: sessions with think time between them, retried with backoff (as client()).
task<void> tls_client(network& n, net::stack& st, buffer_pool& pool, client_slot& sl,
                      const tls_client_config& cfg, shared_state& sh, const client_cfg& ccfg,
                      std::uint32_t id, io::cancel_token stop) {
  random::generator g(random::key{0x746c73636c69, id});
  bool first = true;
  while (!stop.requested()) {
    duration wait = first && n.ex.now() < ccfg.burst_until
                        ? milliseconds(g.between(0, 1000))
                        : nanoseconds(g.between(ccfg.think_min.ns, ccfg.think_max.ns));
    first = false;
    if (!co_await n.ex.sleep_for(wait, stop))
      co_return;
    if (sh.tls_paused || sh.server.is_any())
      continue;
    for (int attempt = 0;; ++attempt) {
      ++sh.tls_attempts;
      const outcome o = co_await tls_session(n, st, pool, sl, cfg, sh.server, id);
      if (o == outcome::ok) {
        ++sh.tls_ok;
        sh.tls_succeeded[id] = true;
        break;
      }
      ++(o == outcome::refused ? sh.tls_refused : sh.tls_failed);
      if (attempt == 4 || stop.requested()) {
        ++sh.tls_gave_up;
        break;
      }
      if (!co_await n.ex.sleep_for(milliseconds(g.between(500, 4000) << attempt), stop))
        co_return;
    }
  }
}

// A connection that says nothing, held until the server closes it (a TLS handshake's
// deadline, plain HTTP's idle timeout) and then opened again: a flood of either port.
task<void> hog(network& n, net::stack& st, buffer_pool& pool, io::ipv4_address server,
               std::uint16_t port, std::uint64_t* opened, io::cancel_token stop) {
  while (!stop.requested()) {
    auto s = co_await st.tcp_connect({server, port}, stop);
    if (s) {
      ++*opened;
      for (;;) {
        auto c = co_await s->read(pool.try_acquire(), stop);
        if (!c.status || *c.status == 0)
          break;
      }
      s->close();
    }
    if (!co_await n.ex.sleep_for(milliseconds(200), stop))
      co_return;
  }
}
#endif

// --- attackers ---------------------------------------------------------------------------

struct attack_stats {
  std::uint64_t slow_opened = 0, slow_failed = 0, syns = 0, queries = 0, pings = 0;
};

// Opens connections and sends a request head one byte at a time, five seconds apart, until
// the server gives up on it; then again.
task<void> slowloris(network& n, net::stack& st, buffer_pool& pool, io::ipv4_address server,
                     attack_stats& as, io::cancel_token stop) {
  static constexpr std::string_view head = "GET / HTTP/1.1\r\nHost: vtr.local\r\nX-Slow: ";
  while (!stop.requested()) {
    auto s = co_await st.tcp_connect({server, 80}, stop);
    if (!s) {
      ++as.slow_failed;
      if (!co_await n.ex.sleep_for(milliseconds(500), stop))
        co_return;
      continue;
    }
    ++as.slow_opened;
    for (std::size_t i = 0;; ++i) {
      lease l = pool.try_acquire();
      if (l.empty())
        break;
      l.append(1)[0] = static_cast<std::byte>(i < head.size() ? head[i] : 'x');
      auto w = co_await s->write(std::move(l), stop);
      if (!w.status || !co_await n.ex.sleep_for(seconds(5), stop))
        break;
      // The server answered (408) or closed: a write after its FIN fails soon.
      if (const auto* c = st.connection_for(*s); !c || c->eof())
        break;
    }
    s->close();
  }
}

std::vector<std::byte> raw_ipv4(io::mac_address dst_mac, io::mac_address src_mac,
                                io::ipv4_address src, io::ipv4_address dst, std::uint8_t proto,
                                std::span<const std::byte> payload) {
  std::vector<std::byte> f(14 + 20 + payload.size());
  ethernet::write(f, {dst_mac, src_mac, ethernet::type_ipv4});
  auto ipb = std::span(f).subspan(14);
  ipb[0] = std::byte{0x45};
  store_be16(ipb.data() + 2, static_cast<std::uint16_t>(20 + payload.size()));
  ipb[8] = std::byte{64};
  ipb[9] = std::byte{proto};
  store_be32(ipb.data() + 12, src.value);
  store_be32(ipb.data() + 16, dst.value);
  store_be16(ipb.data() + 10, ip::checksum(ipb.first(20)));
  std::memcpy(ipb.data() + 20, payload.data(), payload.size());
  return f;
}

// SYNs from spoofed, unanswering addresses (200 a second), mDNS queries for vtr.local and
// 1,000-byte pings (100 a second each), from one raw port.
task<void> flood(network& n, sim::packet_port& port, buffer_pool& pool, io::ipv4_address server,
                 io::mac_address server_mac, attack_stats& as, io::cancel_token stop) {
  random::generator g(random::key{0x666c6f6f64, 1});
  const io::mac_address mdns_mac{{0x01, 0x00, 0x5e, 0x00, 0x00, 0xfb}};
  dns::name qn;
  qn.assign("vtr.local");
  auto send = [&](std::span<const std::byte> f) {
    lease l = pool.try_acquire();
    if (l.empty())
      return;
    std::memcpy(l.append(static_cast<std::uint32_t>(f.size())).data(), f.data(), f.size());
    (void)port.try_transmit(std::move(l));
  };
  for (std::uint32_t tick = 0; !stop.requested(); ++tick) {
    // Spoofed sources in .150 to .249, which nobody answers ARP for.
    const auto spoofed = addr(static_cast<std::uint8_t>(150 + g.between(0, 99)));
    tcp::segment syn;
    syn.source_port = static_cast<std::uint16_t>(g.between(1024, 65535));
    syn.destination_port = 80;
    syn.sequence = tcp::seq{static_cast<std::uint32_t>(g.next())};
    syn.flags = tcp::flag::syn;
    syn.window = 65535;
    syn.mss = 1460;
    std::vector<std::byte> seg(tcp::header_length(syn));
    tcp::write(seg, syn, spoofed, server);
    send(raw_ipv4(server_mac, port.mac(), spoofed, server, ip::proto::tcp, seg));
    ++as.syns;
    if (tick % 2 == 0) {
      std::byte q[64];
      dns::writer w(q);
      w.write_header({static_cast<std::uint16_t>(tick), 0, 1, 0, 0, 0});
      w.write_question(qn, dns::type_a, dns::class_in);
      std::vector<std::byte> u(udp::header_size + w.size());
      std::memcpy(u.data() + udp::header_size, q, w.size());
      udp::finish(u, static_cast<std::uint16_t>(tick % 4 ? 5353 : 40000 + tick % 1000), mdns::port,
                  addr(99), mdns::group);
      send(raw_ipv4(mdns_mac, port.mac(), addr(99), mdns::group, ip::proto::udp, u));
      ++as.queries;
      std::vector<std::byte> echo(8 + 1000);
      echo[0] = std::byte{8};
      store_be16(echo.data() + 6, static_cast<std::uint16_t>(tick));
      store_be16(echo.data() + 2, ip::checksum(echo));
      send(raw_ipv4(server_mac, port.mac(), addr(99), server, ip::proto::icmp, echo));
      ++as.pings;
    }
    if (!co_await n.ex.sleep_for(milliseconds(5), stop))
      co_return;
  }
}

// Reads and drops what the segment delivers to the raw port.
task<void> drain(sim::packet_port& port, buffer_pool& pool, io::cancel_token stop) {
  while (!stop.requested()) {
    auto r = co_await port.receive(pool.try_acquire(), stop);
    if (!r.status && r.status.error() == io::error::canceled)
      co_return;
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
  // The clients on each of the ten client hosts: plain HTTP ones and (the TLS build's
  // twin) HTTPS ones beside them. A scenario that proves a claim with fewer takes fewer.
  unsigned clients_per_host = 100;
  unsigned tls_clients_per_host = 4;
  unsigned attacker_hosts = 0;          // hosts .100 and up, for the exhaustion scenario
  std::uint32_t attacker_rx_buffer = 0; // their TCP receive buffer (0: the default)
};

constexpr std::uint8_t first_attacker_octet = 100;
constexpr unsigned slow_per_attacker = 25;

struct snapshot {
  std::uint32_t conn, resp, mdns, dhcp, tx, nic_rx, rx, reasm, tso, bridge;
  std::size_t app_conns, client_conns, timers, tasks, frames;
  // The TLS builds' twin: TLS slots busy, and each listener's share of the budget.
  unsigned tls_slots, plain_active, tls_active;
  bool operator==(const snapshot&) const = default;
};

struct sim_world {
  explicit sim_world(const world_cfg& c) : cfg(c), n(std::make_unique<network>(c.seed, c.link)) {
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
    n->ex.spawn(drain(*flood_port, flood_pool, attack_stop.token()));
  }
  void stop_attack() {
    attack_stop.request_cancel();
    run_for(seconds(5));
  }

  void start() {
    auto& ex = n->ex;
    app->own_ex.spawn(run_app(*app, stop.token()));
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

  // --- exhaustion: a pool kept empty, the app's timer heap kept full --------------------
  // While starved, every lease the pool has free (now or once released) is taken and
  // held; while the heap is filled, every free slot of the app's executor is armed with a
  // timer that never fires. release() gives everything back.
  void starve(buffer_pool& p) { starved.push_back(&p); }
  void starve_all_pools() {
    for (buffer_pool* p : std::initializer_list<buffer_pool*>{
             &app->conn_pool, &app->resp_pool, &app->mdns_pool, &app->dhcp_pool, &app->tx_pool,
             &app->nic_rx_pool, &app->rx_pool, &app->reasm_pool, &app->tso_pool})
      starve(*p);
  }
  void fill_timer_heap() { filling = true; }
  // Every block of the app's frame classes taken: its frames go to the fallback (counted).
  void starve_frames() { starving_frames = true; }
  void release() {
    starved.clear();
    filling = false;
    held.clear();
    for (auto& t : fillers)
      app->own_ex.disarm(t);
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
    if (filling)
      for (auto& t : fillers)
        if (!t.armed() && !app->own_ex.arm(t, instant::max()))
          break;
  }

  bool pass() {
    ++passes;
    bool p = n->pass();
    bool a = app->own_ex.fire_timers() > 0;
    a |= app->own_ex.run_ready(64) > 0;
    a |= app->nic.poll();
    a |= app->pump();
    a |= app->st->poll();
    app_passes += a ? 1 : 0;
    hold_resources();
    return p || a;
  }
  // Runs `d` of virtual time. A loop that makes progress on every pass without letting
  // time advance (a spin on the single core) is stopped after a million passes and
  // counted in `spins`.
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
      instant next = std::min(
          {n->deadline(), app->own_ex.next_timer(), app->st->next_deadline(), n->w.next_event()});
      if (next > end)
        next = end;
      if (n->w.now() >= end)
        return;
      n->w.wait(next);
    }
  }

  void set_link(bool up) {
    set_device_link(*app->dev, up);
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
    s.conn = app->conn_pool.available();
    s.resp = app->resp_pool.available();
    s.mdns = app->mdns_pool.available();
    s.dhcp = app->dhcp_pool.available();
    s.tx = app->tx_pool.available();
    s.nic_rx = app->nic_rx_pool.available();
    s.rx = app->rx_pool.available();
    s.reasm = app->reasm_pool.available();
    s.tso = app->tso_pool.available();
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
        static_cast<unsigned long long>(d.acks), app->link_events,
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
  bool filling = false, starving_frames = false;
  std::vector<void*> frame_blocks;
  std::uint64_t harness_fallbacks = 0;
  std::vector<lease> held;
  std::array<exec::timer, web_app::executor_timers> fillers{};
  std::uint64_t passes = 0, app_passes = 0, spins = 0;
#ifdef VTR_WEB_APP_SIM_HTTPS
  std::unique_ptr<client_tls> tls_side;
  std::vector<std::unique_ptr<client_slot>> tls_slots;
  io::cancel_source hog_stop;
  std::uint64_t hogs_opened = 0;
#endif
};
} // namespace

// --- scenarios ---------------------------------------------------------------------------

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

namespace {
// The link fault matrix's rows. Each row is its own test case (and ctest test), so a row
// fails, and is timed, alone; together they took a minute and a half in a debug build.
enum class fault : std::uint8_t { clean, loss, duplicate, corrupt, vouched, jitter, all };
struct fault_row {
  const char* name;
  sim::link_config link;
  bool vouch_all = false;
};
fault_row fault_matrix_row(fault f) {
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

// One row: a virtual hour with five-minute leases, a link flap, /stats fetched through the
// faults, and every pool of the app emptied, then its timer heap filled, for 10 s each.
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
  const auto gso0 = device_gso_pieces(*w.app->dev);
  std::string stats;
  duration spent{};
  const bool stats_whole = fetch_stats(w, stats, spent);
  // Without segmentation offload (the Intel twins): none used, nothing cut.
  const bool segmented = device_segments ? w.app->st->stats().tso_frames > tso0 &&
                                               device_gso_pieces(*w.app->dev) > gso0
                                         : w.app->st->stats().tso_frames == tso0;
  w.flap(seconds(30));
  w.run_for(minutes(10) - spent); // the rows' timelines as before the fetch
  // Two more columns: every pool of the app empty for 10 s, then its timer heap full
  // for 10 s; after each, sessions succeed again within five minutes.
  w.starve_all_pools();
  w.run_for(seconds(10));
  const bool pools_were_empty = !w.held.empty();
  w.release();
  const auto ok_pools = w.sh.ok;
  w.run_for(minutes(5));
  const bool served_after_pools = w.sh.ok > ok_pools + 50;
  w.run_for(minutes(5));
  const auto arm_failures = w.app->own_ex.stats().timer_arm_failures;
  w.fill_timer_heap();
  w.run_for(seconds(10));
  const bool heap_was_full = w.app->own_ex.armed_timers() == w.app->own_ex.timer_capacity();
  w.release();
  const auto ok_timers = w.sh.ok;
  w.run_for(minutes(5));
  const bool served_after_timers = w.sh.ok > ok_timers + 50;
  w.run_for(minutes(9));
  w.report(r.name);
  std::fprintf(
      stderr,
      "    pools empty: served after %d; timer heap full: %llu arms refused, served "
      "after %d\n",
      served_after_pools,
      static_cast<unsigned long long>(w.app->own_ex.stats().timer_arm_failures - arm_failures),
      served_after_timers);
  if (w.sh.gave_up)
    w.report_connections();
  CHECK(stats_whole);
  CHECK(segmented);
  CHECK(w.app->dev->violations.empty());
  CHECK(pools_were_empty);
  CHECK(heap_was_full);
  CHECK(served_after_pools);
  CHECK(served_after_timers);
  CHECK_EQ(w.spins, 0u);
  CHECK(w.app->dhcp->current() == dhcp::state::bound);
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
  CHECK_EQ(w.app->link_events, 2u);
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
        "\ntcp.connections ", "\ndhcp.acks 1\n", "\nexec.live_tasks ",
        "\npool.conn.count 40 gauge\n", "\npool.reasm.available 4 gauge\n",
        "\nhttp.active 1 gauge\n", "\nexec.stalls "}) // gauges marked; this request is active
    CHECK(got.find(key) != got.npos);
  CHECK(got.find("\n" + std::string(nic_group) + ".rx_frames ") != got.npos);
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
  if constexpr (device_segments) {
    CHECK(w.app->st->stats().tso_frames > 0u);
    CHECK(device_gso_pieces(*w.app->dev) > device_gso_frames(*w.app->dev));
  }
  CHECK(got.find("\npool.tso.count 8 gauge\n") != got.npos);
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
  const auto& hs = w.app->a->http_stats;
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
  // Slowloris holds every HTTP connection under a deadline: none failed to arm, and the
  // app's protocol timeouts all held (http timer_failures would count one that did not).
  CHECK_EQ(w.app->own_ex.stats().timer_arm_failures, 0u);
  CHECK_EQ(hs.timer_failures, 0u);
  // Every connection busy at its deepest: each frame still found a block of its class.
  const auto& fr = w.app->a->frame_storage;
  std::fprintf(stderr,
               "    frames: %zu allocated, largest %zu B, high water 512 B %zu/%zu, 1 KiB "
               "%zu/%zu, 4 KiB %zu/%zu, 16 KiB %zu/%zu, fallbacks %zu\n",
               fr.allocations(), fr.largest(), fr.pool<0>().high_water(), fr.pool<0>().block_count,
               fr.pool<1>().high_water(), fr.pool<1>().block_count, fr.pool<2>().high_water(),
               fr.pool<2>().block_count, fr.pool<3>().high_water(), fr.pool<3>().block_count,
               fr.fallbacks());
  CHECK_EQ(fr.fallbacks(), 0u);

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
// Each of the app's pools kept empty, its transmit ring kept full and its timer heap kept
// full, for two virtual minutes under the clients' load. The app must refuse work rather
// than fail: no spin (passes per virtual second stay near those of the minutes before),
// and afterwards every client is served again, names resolve, the lease is held, and the
// pools, connections, timers and tasks are back where they were.
namespace {
enum class resource : std::uint8_t {
  conn_pool,
  resp_pool,
  mdns_pool,
  dhcp_pool,
  tx_pool,
  nic_rx_pool,
  rx_pool,
  reasm_pool,
  tso_pool,
  frame_pools,
  tx_ring,
  timer_heap
};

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
  // The two minutes before, for the rate of the app's work: passes in which its executor,
  // device or stack did something (all passes would also count the clients'
  // retransmissions into a mute app).
  auto work = [&] { return w.app_passes; };
  std::uint64_t p0 = work();
  w.run_for(minutes(2));
  const std::uint64_t normal = work() - p0;

  app_host& a = *w.app;
  switch (r) {
  case resource::conn_pool:
    w.starve(a.conn_pool);
    break;
  case resource::resp_pool:
    w.starve(a.resp_pool);
    break;
  case resource::mdns_pool:
    w.starve(a.mdns_pool);
    break;
  case resource::dhcp_pool:
    w.starve(a.dhcp_pool);
    break;
  case resource::tx_pool:
    w.starve(a.tx_pool);
    break;
  case resource::nic_rx_pool:
    w.starve(a.nic_rx_pool);
    break;
  case resource::rx_pool:
    w.starve(a.rx_pool);
    break;
  case resource::reasm_pool:
    w.starve(a.reasm_pool);
    break;
  case resource::tso_pool:
    w.starve(a.tso_pool);
    break;
  case resource::frame_pools:
    w.starve_frames();
    break;
  case resource::tx_ring:
    hold_device_tx(*a.dev);
    break;
  case resource::timer_heap:
    w.fill_timer_heap();
    break;
  }
  p0 = work();
  const auto rx0 = w.app->st->stats().rx_frames;
#ifdef VTR_WEB_APP_SIM_HTTPS
  const auto tls0 = w.app->tls->server.stats();
  const auto tls_ok0 = w.sh.tls_ok;
#endif
  w.run_for(minutes(2));
  const std::uint64_t starved = work() - p0;
  const std::uint64_t frames = w.app->st->stats().rx_frames - rx0;
  std::fprintf(stderr, "    app frames received while exhausted: %llu\n",
               static_cast<unsigned long long>(frames));
  if (r == resource::tso_pool) {
    // No large frame free: a response of several segments goes as ordinary frames.
    const auto tso0 = a.st->stats().tso_frames;
    std::string got;
    duration spent{};
    CHECK(fetch_stats(w, got, spent));
    CHECK_EQ(a.st->stats().tso_frames, tso0);
  }
  const std::size_t app_fallbacks = a.a->frame_storage.fallbacks() - w.harness_fallbacks;
#ifdef VTR_WEB_APP_SIM_HTTPS
  // The HTTPS side under the shortage (review M4R-6). A full timer heap: a handshake whose
  // deadline cannot be armed is not started (counted), never run unbounded.
  const auto& tls1 = w.app->tls->server.stats();
  std::fprintf(stderr,
               "    https while exhausted: handshakes %llu, failed %llu, timer failures %llu, "
               "sessions ok %llu\n",
               static_cast<unsigned long long>(tls1.handshakes - tls0.handshakes),
               static_cast<unsigned long long>(tls1.handshake_failures - tls0.handshake_failures),
               static_cast<unsigned long long>(tls1.timer_failures - tls0.timer_failures),
               static_cast<unsigned long long>(w.sh.tls_ok - tls_ok0));
  if (r == resource::timer_heap)
    CHECK(tls1.timer_failures > tls0.timer_failures);
#endif
  w.release();
  if (r == resource::tx_ring)
    release_device_tx(*a.dev);
  // The classes are sized for every connection at its deepest: only taking their blocks
  // sends the app's frames to the fallback, where they are counted.
  if (r == resource::frame_pools)
    CHECK(app_fallbacks > 0u);
  else
    CHECK_EQ(app_fallbacks, 0u);
  w.report("exhausted");
  std::fprintf(stderr,
               "    app resumptions: %llu in the two minutes before, %llu exhausted; spins %llu\n",
               static_cast<unsigned long long>(normal), static_cast<unsigned long long>(starved),
               static_cast<unsigned long long>(w.spins));
  CHECK_EQ(w.spins, 0u);
  // Work follows traffic (clients retry into a refusing app), not the shortage: a retry
  // every millisecond would add 120,000. Twice the baseline: the scenario's size sets the
  // baseline (ASan's smaller one: 2319 before, 3127 exhausted; linux-gcc's 3407 and 3162,
  // 2026-12-13), the retries of the refused clients the exhausted count.
  CHECK(starved <= 2 * normal + 2 * frames);

  std::fill(w.sh.client_succeeded.begin(), w.sh.client_succeeded.end(), false);
#ifdef VTR_WEB_APP_SIM_HTTPS
  std::fill(w.sh.tls_succeeded.begin(), w.sh.tls_succeeded.end(), false);
#endif
  const auto resolved1 = w.sh.resolved;
  w.run_for(minutes(10));
  w.report("recovered");
  CHECK_EQ(w.spins, 0u);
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
  const snapshot after = w.quiet_snapshot();
  CHECK(after == before);
  if (!(after == before))
    std::fprintf(stderr,
                 "    before/after: conn %u/%u resp %u/%u mdns %u/%u dhcp %u/%u tx %u/%u nic %u/%u "
                 "rx %u/%u reasm %u/%u app_conns %zu/%zu frames %zu/%zu timers %zu/%zu tasks "
                 "%zu/%zu tls slots %u/%u budget %u+%u/%u+%u\n",
                 before.conn, after.conn, before.resp, after.resp, before.mdns, after.mdns,
                 before.dhcp, after.dhcp, before.tx, after.tx, before.nic_rx, after.nic_rx,
                 before.rx, after.rx, before.reasm, after.reasm, before.app_conns, after.app_conns,
                 before.frames, after.frames, before.timers, after.timers, before.tasks,
                 after.tasks, before.tls_slots, after.tls_slots, before.plain_active,
                 before.tls_active, after.plain_active, after.tls_active);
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
TEST_CASE("m1-sim exhausted: coroutine frame classes empty") { exhaust(resource::frame_pools); }
TEST_CASE("m1-sim exhausted: device transmit ring full") { exhaust(resource::tx_ring); }
TEST_CASE("m1-sim exhausted: timer heap full") { exhaust(resource::timer_heap); }

// --- long runs and idle timeouts ---------------------------------------------------------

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
  CHECK_EQ(w.clients_served(), w.clients_total());
  CHECK(w.sh.ok - ok1 > 50000u);
  CHECK_EQ(w.sh.gave_up, 0u);
  CHECK_EQ(w.sh.wrong_answers, 0u);
  CHECK_EQ(w.app->link_events, 26u);
}

namespace {
// Connects to `port` and does nothing until stopped: a client that has gone silent (for
// chargen: one that never reads, so the server's sends stall on its zero window).
task<void> silent_client(exec::executor& ex, net::stack& st, io::ipv4_address server,
                         std::uint16_t port, io::cancel_token stop, bool* connected) {
  auto s = co_await st.tcp_connect({server, port}, stop);
  if (!s)
    co_return;
  *connected = true;
  (void)co_await ex.sleep_for(seconds(100000), stop); // holds the connection, reads nothing
}

bool bulk_session_times_out(bool generate) {
  network n(7);
  auto& server = n.add_host(1);
  auto& client = n.add_host(2);
  auto l = server.net.tcp_listen(generate ? 19 : 9);
  REQUIRE(l.has_value());
  fixed_buffer_pool<2048, 32> pool;
  web_app::bulk_stats st{};
  io::cancel_source stop;
  bool connected = false;
  n.ex.spawn(web_app::serve_bulk(*l, n.ex, n.ex, pool, st, generate, 2, stop.token()));
  n.ex.spawn(silent_client(n.ex, client.net, io::ipv4_address::from_octets(10, 0, 0, 1),
                           generate ? 19 : 9, stop.token(), &connected));
  (void)n.run_until([&] { return st.active == 1; }, seconds(5));
  const bool started = connected && st.active == 1;
  (void)n.run_until([&] { return st.active == 0; }, seconds(90)); // the timeout is 30 s
  const bool ended = st.active == 0 && st.timeouts == 1;
  stop.request_cancel();
  (void)n.run_until([] { return false; }, seconds(1));
  return started && ended;
}
} // namespace

TEST_CASE("m1-sim: a silent discard client is closed after the idle timeout") {
  // The session read without a bound: one silent client held one of two sessions forever.
  CHECK(bulk_session_times_out(false));
}

TEST_CASE("m1-sim: a chargen client that stops reading is closed after the idle timeout") {
  // Its sends stalled on the client's zero window, probed for as long as it answered.
  CHECK(bulk_session_times_out(true));
}

TEST_CASE("m1-sim: a failing bulk accept backs off instead of spinning") {
  // In a forked child bounded by an alarm, so a spin fails the test instead of hanging it.
  const ::pid_t pid = ::fork();
  REQUIRE(pid >= 0);
  if (pid == 0) {
    ::alarm(20);
    network n(1);
    io::testing::failing_listener l; // no_buffer_space on every accept
    fixed_buffer_pool<2048, 4> pool;
    web_app::bulk_stats st{};
    io::cancel_source stop;
    n.ex.spawn(web_app::serve_bulk(l, n.ex, n.ex, pool, st, false, 2, stop.token()));
    (void)n.run_until([&] { return n.ex.now() >= instant{seconds(10).ns}; });
    const bool ok = l.accepts >= 90 && l.accepts <= 110 && st.accept_errors == l.accepts;
    stop.request_cancel();
    (void)n.run_until([] { return false; }, milliseconds(10));
    vtr::testing::exit_child(ok ? 0 : 1);
  }
  int status = 0;
  REQUIRE(::waitpid(pid, &status, 0) == pid);
  CHECK(!WIFSIGNALED(status)); // SIGALRM: the accept loop spun
  CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
}

#ifdef VTR_WEB_APP_SIM_HTTPS
// --- HTTPS scenarios (the TLS build's twin) ---------------------------------------------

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
  auto s = co_await h.net.tcp_connect({server, port}, stop);
  if (!s)
    co_return;
  ++*opened;
  h.stop.request_cancel(); // deaf from now on
  (void)co_await n.ex.sleep_for(hours(1), stop);
}
task<void> browse_once(network& n, net::stack& st, const char* type, std::uint16_t port,
                       int* result) {
  auto sock = st.udp_bind(0);
  VTR_ASSERT(sock.has_value());
  fixed_buffer_pool<2048, 4> pool;
  *result = co_await browse(n, *sock, pool, 0x4242, type, port) ? 1 : 0;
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
task<void> read_slowly(network& n, net::tcp_stream s, buffer_pool& pool, io::cancel_token stop) {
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
    if (auto s = co_await st.tcp_connect({server, 443}, stop)) {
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
  auto s = co_await st.tcp_connect({server, 80}, src.token());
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
// (https_config::handshake_timeout, 10 s) and its slot and share of the budget freed; the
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
// Review M4R-9 (P10T-1 at M4's level): a client that completes the handshake, then asks
// for KeyUpdates (update_requested) and never reads, so the server's answers fill the
// client's receive window, the server's send ring and its TLS `out`; the server's read
// then waits for room in `out`.
task<void> key_update_flooder(network& n, net::stack& st, client_slot& sl,
                              const tls_client_config& cfg, io::ipv4_address server,
                              unsigned* connected, unsigned* sent, io::cancel_token stop) {
  auto s = co_await st.tcp_connect({server, 443}, stop);
  if (!s)
    co_return;
  using conn_t = tls::client<web_app::tls_provider>;
  conn_t conn(cfg, sl.storage);
  tls::stream_state<conn_t, net::tcp_stream> state(
      conn, std::move(*s), tls::stream_buffers{.in = sl.in, .out = sl.out, .plain = sl.plain});
  if (co_await state.handshake(stop)) {
    ++*connected;
    // 1,100, or until nothing has left for a second. The answers, 26 bytes each, must be
    // more than the client's receive window (512 bytes, attacker_rx_buffer), the server's
    // send ring (16 KiB) and its `out` (8 KiB) hold: about 965. At 600 the server's read
    // never waits and the mutation dropping P10T-1's token survives; at 1,100 it is killed.
    for (int i = 0, stuck = 0; i < 1100 && stuck < 100 && !stop.requested();) {
      const auto r = state.update_key(true);
      if (r) {
        ++i;
        ++*sent;
        stuck = 0;
        continue;
      }
      if (r.error() != io::error::no_buffer_space ||
          !co_await n.ex.sleep_for(milliseconds(10), stop))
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
  const web_app::tls_signer key = test_key();
  CHECK(web_app::key_matches_leaf(chain, key));
  std::array<std::byte, 32> d{};
  d[31] = std::byte{0x07};
  d[30] = std::byte{0x70};
  const auto other = web_app::tls_signer::from_private(d);
  REQUIRE(other.has_value());
  CHECK(!web_app::key_matches_leaf(chain, *other));
  // The intermediate first (a chain in the wrong order) is refused too.
  const std::span<const std::byte> reversed[] = {chain[1], chain[0]};
  CHECK(!web_app::key_matches_leaf(reversed, key));
  CHECK(!web_app::key_matches_leaf({}, key));
}
#endif
