// Composition root: the simulated twin of the Raspberry Pi images (rpi.cpp; platforms/rpi-3b
// and platforms/rpi-zero-2w). The same app.hpp, native stack, DHCP client and mDNS responder
// as the kernel images, on the same USB path: the DWC2 host driver (hal/dwc2) over its
// register model (hal/dwc2/tests/sim_dwc2.hpp), the USB core's enumeration and the CDC-ECM
// class driver over the simulated ECM function (usb::testing::ecm_model, shaped like QEMU's
// usb-net: full speed, 64-byte bulk packets). Built with VTR_WEB_APP_BOARD_RPI_3B, the
// function sits on port 3 of a simulated hub (usb::testing::hub_model) on the root port and
// the image's hub driver finds it there, as on the board (the LAN9514's hub) and QEMU's
// usb-hub; with VTR_WEB_APP_BOARD_RPI_ZERO_2W it is on the root port, no hub linked.
//
// The function's bulk endpoints are bridged onto a simulated Ethernet segment carrying a DHCP
// server, an mDNS resolver and 100 HTTP clients on four client hosts, all on the native stack,
// in virtual time from fixed seeds. The link fault matrix (loss, duplication, corruption,
// jitter and all of them) runs here, with a link flap reported by the function as the ECM
// NETWORK_CONNECTION notification, a whole /stats response, and every app pool starved for
// 10 s with recovery after. Every run checks the register model saw no access the core would
// refuse, no broken device rule, no data toggle out of step and no mapping left behind.
//
// sim.cpp is the twin of the virtio and Intel compositions; this one differs in the device
// path only, and has its own (smaller) world: the USB model moves one packet per pass, so a
// thousand clients would measure the model, not the composition.
#include "app.hpp"
#include "native.hpp"
#include "report_net.hpp"
#include "sim_dwc2.hpp"
#include "sim_network.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <string_view>
#include <vtr/dhcp/dhcp.hpp>
#include <vtr/dwc2/dwc2.hpp>
#include <vtr/net/device.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/tcp/tcp.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/udp/udp.hpp>
#include <vtr/usb/cdc_ecm.hpp>
#include <vtr/usb/enumerate.hpp>
#if defined(VTR_WEB_APP_BOARD_RPI_3B)
#include <vtr/usb/hub.hpp>
#elif !defined(VTR_WEB_APP_BOARD_RPI_ZERO_2W)
#error "the Raspberry Pi twin names its board: VTR_WEB_APP_BOARD_RPI_3B or _ZERO_2W"
#endif

using namespace vtr;
using namespace vtr::time;
using net::testing::addr;

namespace {
constexpr duration minutes(std::int64_t v) noexcept { return seconds(v * 60); }

using network = net::testing::basic_sim_network<4096>;
using model_bus = dwc2::testing::sim_dwc2::space::bus_type;
using host_t = dwc2::host<model_bus, dwc2::testing::host_dma>;
using nic_type = usb::cdc::ecm_device<host_t, exec::executor, 32>; // as rpi.cpp
using dhcp_client = dhcp::client<net::udp_socket, exec::executor, notifying_dhcp_host>;
#if defined(VTR_WEB_APP_BOARD_RPI_3B)
constexpr const char* board_name = "rpi-3b";
constexpr std::uint8_t function_port = 3; // not the first: the image tries each port
#else
constexpr const char* board_name = "rpi-zero-2w";
#endif

constexpr unsigned client_hosts = 4, clients_per_host = 25;
constexpr std::uint8_t server_octet = 1, resolver_octet = 9, first_client_octet = 10;

// --- the application host ------------------------------------------------------------

struct app_host;

struct env {
  app_host* h;
  static constexpr bool address_events = true;
  exec::executor& timers();
  exec::executor& spawner();
  net::tcp_listener& http_listener();
  net::udp_socket& mdns_socket();
  io::ipv4_address address() const noexcept;
  bool on_link(io::ipv4_address a) const noexcept;
  buffer_pool& conn_pool();
  buffer_pool& resp_pool();
  buffer_pool& mdns_pool();
  const char* name() const { return board_name; }
  const char* hostname() const { return "vtr"; }
  random::generator& rng();
  task<void> configure_network(io::cancel_token stop);
  static constexpr bool stats_route = true;
  template <class Emit>
  void report_counters(Emit&& emit) const;
};

// The image's machine: the DWC2 register model with the function (behind the hub on the
// 3B), the driver, ECM, the stack, the DHCP client and the app, with rpi.cpp's pool sizes.
struct app_host {
  app_host(network& n, std::uint64_t seed)
      : port(n.seg, io::mac_address{{0x02, 0, 0, 0, 0, 0xfe}}), rng(random::key{seed, 0x727069}),
        ex(time::clock_ref(n.clock)), dev(dma), fn(function_options()), nic(hc, ex)
#if defined(VTR_WEB_APP_BOARD_RPI_3B)
        ,
        hub(hc, ex)
#endif
  {
#if defined(VTR_WEB_APP_BOARD_RPI_3B)
    hub_fn.plug(1, &not_ecm); // enumerated, its configurations read, and passed over
    hub_fn.plug(function_port, &fn);
    dev.attach(&hub_fn);
#else
    dev.attach(&fn);
#endif
    VTR_ASSERT(hc.init(dev.bus(), dma).has_value());
  }
  ~app_host() { hc.shutdown(); }
  app_host(const app_host&) = delete;
  app_host& operator=(const app_host&) = delete;

  static usb::testing::ecm_options function_options() {
    usb::testing::ecm_options o;
    o.mac = io::mac_address{{0x02, 0x76, 0x74, 0x72, 0x00, 0x02}};
    return o;
  }

  // What the register model and the DMA books say (each true when nothing went wrong).
  bool model_clean() const {
    for (const char* v : dev.violations)
      std::fprintf(stderr, "  the driver broke a device rule: %s\n", v);
    return dev.violations.empty() && dev.s.faults() == 0 && dev.toggle_mismatches == 0 &&
           dma.mismatched == 0;
  }

  // The stack, after the USB bring-up gave the function's MAC (as rpi.cpp's app_main).
  void build_stack(network& n) {
    net::stack_config cfg{.secret = random::key{rng.next(), rng.next()}};
    cfg.mac = nic.mac();
    apply_native_buffers(cfg);
    tcp_mem.resize(native_stack::tcp_memory_needed(cfg));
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
    dhcp.emplace(*dhcp_sock, ex, *adapter, nic.mac(), dhcp_pool, dc);
    net::report_address_loss(*st, *dhcp);
    e.h = this;
    a.emplace(e);
    adapter->on_change([](void* p) noexcept { static_cast<app_host*>(p)->a->address_changed(); },
                       this);
  }

  // Frames the function received from the host onto the segment; true if any moved.
  bool pump() {
    bool moved = false;
    while (!fn.from_host.empty()) {
      auto f = std::move(fn.from_host.front());
      fn.from_host.erase(fn.from_host.begin());
      lease l = bridge_pool.try_acquire();
      if (l.empty())
        break;
      std::memcpy(l.append(static_cast<std::uint32_t>(f.size())).data(), f.data(), f.size());
      (void)port.try_transmit(std::move(l));
      moved = true;
    }
    return moved;
  }
  // One pass of the machine: the model moves a packet per enabled channel, the driver
  // services what halted (the image does this on the core's interrupt).
  bool step() {
    bool p = dev.step();
    p |= hc.poll();
    return p;
  }

  // Pools first: everything below holds leases from them.
  fixed_buffer_pool<16384, 40> conn_pool;
  fixed_buffer_pool<4096, 40> resp_pool;
  fixed_buffer_pool<2048, 16> mdns_pool;
  fixed_buffer_pool<2048, 8> dhcp_pool;
  fixed_buffer_pool<2048, 64> tx_pool;
  fixed_buffer_pool<9216, native_limits.reassembly> reasm_pool;
  fixed_buffer_pool<2048, 32> rx_pool;
  fixed_buffer_pool<2048, 4> usb_pool;
  fixed_buffer_pool<2048, 64> bridge_pool;
  sim::packet_port port;
  random::generator rng;
  exec::fixed_executor<web_app::executor_timers> ex;
  dwc2::testing::host_dma dma;
  dwc2::testing::sim_dwc2 dev;
  usb::testing::ecm_model fn;
#if defined(VTR_WEB_APP_BOARD_RPI_3B)
  usb::testing::hub_model hub_fn{4};
  usb::testing::hub_model not_ecm{2}; // a function with no ECM configuration
#endif
  host_t hc;
  nic_type nic;
  usb::device root;
#if defined(VTR_WEB_APP_BOARD_RPI_3B)
  usb::device function;
  usb::hub_device<host_t, exec::executor> hub;
  std::uint8_t found_on_port = 0;
#endif
  bool usb_up = false;
  std::vector<std::byte> tcp_mem;
  std::optional<native_stack> st;
  std::optional<net::tcp_listener> listener;
  std::optional<net::udp_socket> mdns, dhcp_sock;
  std::optional<notifying_dhcp_host> adapter;
  std::optional<dhcp_client> dhcp;
  env e{};
  std::optional<web_app::app<env>> a;
  unsigned link_events = 0;
};

exec::executor& env::timers() { return h->ex; }
exec::executor& env::spawner() { return h->ex; }
net::tcp_listener& env::http_listener() { return *h->listener; }
net::udp_socket& env::mdns_socket() { return *h->mdns; }
io::ipv4_address env::address() const noexcept { return h->st->interface().address; }
bool env::on_link(io::ipv4_address a) const noexcept { return h->st->interface().on_link(a); }
buffer_pool& env::conn_pool() { return h->conn_pool; }
buffer_pool& env::resp_pool() { return h->resp_pool; }
buffer_pool& env::mdns_pool() { return h->mdns_pool; }
random::generator& env::rng() { return h->rng; }
task<void> env::configure_network(io::cancel_token stop) { co_await h->dhcp->run(stop); }
// The groups rpi.cpp reports (but the platform's frame pool, which this host has not).
template <class Emit>
void env::report_counters(Emit&& emit) const {
  web_app::report::stack(emit, *h->st);
  web_app::report::dhcp(emit, h->dhcp->stats());
  const auto& n = h->nic.stats();
  const telemetry::counter v[] = {{"rx_frames", n.rx_frames},
                                  {"tx_frames", n.tx_frames},
                                  {"tx_full", n.tx_full},
                                  {"tx_errors", n.tx_errors},
                                  {"rx_errors", n.rx_errors},
                                  {"rx_runts", n.rx_runts},
                                  {"rx_too_long", n.rx_too_long},
                                  {"link_changes", n.link_changes},
                                  {"notify_errors", n.notify_errors}};
  emit("ecm", std::span<const telemetry::counter>(v));
  const auto& u = h->hc.stats();
  const telemetry::counter w[] = {{"transfers", u.transfers},
                                  {"stages", u.stages},
                                  {"stalls", u.stalls},
                                  {"transaction_errors", u.transaction_errors},
                                  {"babble", u.babble},
                                  {"bounced", u.bounced},
                                  {"dma_map_failures", u.dma_map_failures},
                                  {"cancels", u.cancels},
                                  {"port_losses", u.port_losses}};
  emit("dwc2", std::span<const telemetry::counter>(w));
  web_app::report::executor(emit, h->ex);
  web_app::report::pool(emit, "pool.conn", h->conn_pool);
  web_app::report::pool(emit, "pool.resp", h->resp_pool);
  web_app::report::pool(emit, "pool.mdns", h->mdns_pool);
  web_app::report::pool(emit, "pool.dhcp", h->dhcp_pool);
  web_app::report::pool(emit, "pool.tx", h->tx_pool);
  web_app::report::pool(emit, "pool.rx", h->rx_pool);
  web_app::report::pool(emit, "pool.reasm", h->reasm_pool);
}

// --- USB bring-up, as rpi.cpp's -----------------------------------------------------------

task<io::result<usb::cdc::ecm_function>> find_function(app_host& h, usb::device& d,
                                                       lease& scratch) {
  for (std::uint8_t i = 0; i < d.descriptor.configurations; ++i)
    if (co_await usb::read_configuration(h.hc, h.ex, d, i, scratch, {}))
      if (auto f = usb::cdc::find_ecm(scratch.bytes()))
        co_return *f;
  co_return std::unexpected(io::error::unsupported);
}

task<io::result<usb::cdc::ecm_function>> find_ecm(app_host& h, lease& scratch) {
  auto spd = co_await usb::reset_root_port(h.hc, h.ex, {});
  if (!spd)
    co_return std::unexpected(spd.error());
  if (auto r = co_await usb::enumerate(h.hc, h.ex, *spd, 1, scratch, h.root, {}); !r)
    co_return std::unexpected(r.error());
#if defined(VTR_WEB_APP_BOARD_RPI_3B)
  if (auto r = co_await h.hub.start(h.root, h.usb_pool.try_acquire(), {}); !r)
    co_return std::unexpected(r.error());
  for (std::uint8_t p = 1; p <= h.hub.ports(); ++p) {
    auto s = co_await h.hub.reset_port(p, {});
    if (!s)
      continue;
    if (!co_await usb::enumerate(h.hc, h.ex, *s, static_cast<std::uint8_t>(1 + p), scratch,
                                 h.function, {}))
      continue;
    if (auto f = co_await find_function(h, h.function, scratch)) {
      h.found_on_port = p;
      co_return *f;
    }
  }
  co_return std::unexpected(io::error::not_connected);
#else
  co_return co_await find_function(h, h.root, scratch);
#endif
}

task<void> bring_up(app_host& h) {
  lease scratch = h.usb_pool.try_acquire();
  auto f = co_await find_ecm(h, scratch);
  if (!f)
    co_return;
#if defined(VTR_WEB_APP_BOARD_RPI_3B)
  usb::device& d = h.function;
#else
  usb::device& d = h.root;
#endif
  h.usb_up = (co_await h.nic.start(d, *f, std::move(scratch), {})).has_value();
}

// Segment frames to the function (the other direction is pump()).
task<void> bridge_in(app_host& h, io::cancel_token stop) {
  while (!stop.requested()) {
    auto c = co_await h.port.receive(h.bridge_pool.try_acquire(), stop);
    if (!c.status)
      co_return;
    const auto b = c.buffer.bytes();
    h.fn.to_host.emplace_back(b.begin(), b.end());
  }
}

// rpi.cpp's watch_link: the function's notifications reach DHCP and mDNS.
task<void> watch_link(app_host& h, io::cancel_token stop) {
  while (co_await h.ex.sleep_for(milliseconds(250), stop)) {
    if (auto up = h.nic.link_changed()) {
      ++h.link_events;
      h.dhcp->link_changed(*up);
      h.a->responder.link_changed(*up);
    }
  }
}

task<void> run_app(app_host& h, io::cancel_token stop) {
  h.ex.spawn(net::receive_loop(*h.st, h.nic, h.rx_pool, stop));
  h.ex.spawn(h.nic.run(stop));
  h.ex.spawn(bridge_in(h, stop));
  h.ex.spawn(watch_link(h, stop));
  co_await h.a->run(stop);
}

// --- the DHCP server ---------------------------------------------------------------------

struct dhcp_server_stats {
  unsigned discovers = 0, requests = 0, renewals = 0;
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
  opt(51, lease, 4);
  opt(1, 0xffffff00u, 4);
  opt(3, addr(server_octet).value, 4);
  out[i++] = std::byte{255};
  return 300;
}

// Leases 10.0.0.50 to the app and confirms it on every request.
task<void> dhcp_server(net::stack& st, std::uint32_t lease_seconds, dhcp_server_stats& s,
                       io::cancel_token stop) {
  auto sock = st.udp_bind(dhcp::server_port);
  VTR_ASSERT(sock.has_value());
  fixed_buffer_pool<2048, 8> pool;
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
    if (*m->type == dhcp::message_type::discover) {
      ++s.discovers;
      n = dhcp_reply(out.spare(), *m, dhcp::message_type::offer, addr(50), lease_seconds);
    } else if (*m->type == dhcp::message_type::request) {
      ++s.requests;
      if (!m->ciaddr.is_any()) {
        ++s.renewals;
        to = {m->ciaddr, dhcp::client_port};
      }
      n = dhcp_reply(out.spare(), *m, dhcp::message_type::ack, addr(50), lease_seconds);
    } else {
      continue;
    }
    out.commit(static_cast<std::uint32_t>(n));
    (void)co_await sock->send_to(std::move(out), to);
  }
}

// --- the mDNS resolver and the HTTP clients ------------------------------------------------

struct shared_state {
  io::ipv4_address server{};
  bool paused = false;
  unsigned resolved = 0, resolve_failures = 0, wrong_answers = 0;
  std::uint64_t attempts = 0, ok = 0, failed = 0, gave_up = 0;
  std::vector<bool> client_succeeded;
};

// A legacy unicast query for vtr.local every `every` (up to three tries a second apart).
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
    ++id;
    if (!co_await n.ex.sleep_for(every, stop))
      co_return;
  }
}

// One GET of `path` on a new connection; the whole response into `out`.
task<void> fetch(network& n, net::stack& st, buffer_pool& pool, io::ipv4_address server,
                 std::string_view path, std::string& out, bool* done = nullptr) {
  {
    io::cancel_source src;
    exec::executor::deadline dl(n.ex, src, n.ex.now() + seconds(30));
    auto s = co_await st.tcp_connect({server, 80}, src.token());
    if (s) {
      char req[128];
      const int len = std::snprintf(req, sizeof req,
                                    "GET %.*s HTTP/1.1\r\nHost: vtr.local\r\n"
                                    "Connection: close\r\n\r\n",
                                    static_cast<int>(path.size()), path.data());
      lease l = pool.try_acquire();
      std::memcpy(l.append(static_cast<std::uint32_t>(len)).data(), req,
                  static_cast<std::size_t>(len));
      if ((co_await io::write_all(*s, std::move(l), src.token())).status)
        for (;;) {
          auto c = co_await s->read(pool.try_acquire(), src.token());
          if (!c.status || *c.status == 0)
            break;
          const auto b = c.buffer.bytes();
          out.append(reinterpret_cast<const char*>(b.data()), b.size());
        }
    }
  }
  if (done)
    *done = true;
}

// A GET of / and its greeting: true if it came.
task<bool> session(network& n, net::stack& st, buffer_pool& pool, io::ipv4_address server) {
  std::string got;
  co_await fetch(n, st, pool, server, "/", got);
  co_return got.starts_with("HTTP/1.1 200 OK\r\n") && got.find("Hello from vtr!") != got.npos;
}

task<void> client(network& n, net::stack& st, buffer_pool& pool, shared_state& sh, std::uint32_t id,
                  io::cancel_token stop) {
  random::generator g(random::key{0x636c69656e74, id});
  bool first = true;
  while (!stop.requested()) {
    const duration wait = first ? milliseconds(g.between(0, 60'000))
                                : nanoseconds(g.between(minutes(2).ns, minutes(8).ns));
    first = false;
    if (!co_await n.ex.sleep_for(wait, stop))
      co_return;
    if (sh.paused || sh.server.is_any())
      continue;
    for (int attempt = 0;; ++attempt) { // retried with backoff, up to five tries
      ++sh.attempts;
      if (co_await session(n, st, pool, sh.server)) {
        ++sh.ok;
        sh.client_succeeded[id] = true;
        break;
      }
      ++sh.failed;
      if (attempt == 4 || stop.requested()) {
        ++sh.gave_up;
        break;
      }
      if (!co_await n.ex.sleep_for(milliseconds(g.between(500, 4000) << attempt), stop))
        co_return;
    }
  }
}

// --- the world -------------------------------------------------------------------------

struct world_cfg {
  std::uint64_t seed = 1;
  sim::link_config link{};
  std::uint32_t lease_seconds = 300;
  duration resolve_every = minutes(2);
};

struct sim_world {
  explicit sim_world(const world_cfg& c) : cfg(c), n(std::make_unique<network>(c.seed, c.link)) {
    n->add_host(server_octet);
    n->add_host(resolver_octet);
    for (unsigned i = 0; i < client_hosts; ++i) {
      n->add_host(static_cast<std::uint8_t>(first_client_octet + i));
      client_pools.push_back(std::make_unique<fixed_buffer_pool<2048, 96>>());
    }
    app = std::make_unique<app_host>(*n, c.seed);
    sh.client_succeeded.assign(client_hosts * clients_per_host, false);
  }
  ~sim_world() {
    stop.request_cancel();
    held.clear();
    starved.clear();
    for (int i = 0; i < 600 && live_tasks() > 0; ++i)
      run_for(seconds(1));
    VTR_ASSERT(live_tasks() == 0);
    app.reset();
    n.reset();
  }
  sim_world(const sim_world&) = delete;
  sim_world& operator=(const sim_world&) = delete;

  // The image's first phase: USB bring-up (the stack needs the function's MAC).
  bool bring_up_usb() {
    app->ex.spawn(bring_up(*app));
    run_for(seconds(10));
    return app->usb_up;
  }
  void start() {
    app->build_stack(*n);
    app->ex.spawn(run_app(*app, stop.token()));
    n->ex.spawn(dhcp_server(n->hosts[0]->net, cfg.lease_seconds, server_stats, stop.token()));
    n->ex.spawn(resolver(*n, n->hosts[1]->net, *app, sh, cfg.resolve_every, stop.token()));
    for (unsigned h = 0; h < client_hosts; ++h)
      for (unsigned k = 0; k < clients_per_host; ++k)
        n->ex.spawn(client(*n, n->hosts[2 + h]->net, *client_pools[h], sh, h * clients_per_host + k,
                           stop.token()));
  }
  std::size_t live_tasks() const { return n->ex.stats().live_tasks + app->ex.stats().live_tasks; }

  void starve_all_pools() {
    starved = {&app->conn_pool, &app->resp_pool, &app->mdns_pool, &app->dhcp_pool,
               &app->tx_pool,   &app->rx_pool,   &app->reasm_pool};
  }
  void release() {
    starved.clear();
    held.clear();
  }

  bool pass() {
    bool p = n->pass();
    bool a = app->ex.fire_timers() > 0;
    a |= app->ex.run_ready(64) > 0;
    a |= app->step();
    a |= app->pump();
    if (app->st)
      a |= app->st->poll();
    for (buffer_pool* bp : starved)
      for (lease l = bp->try_acquire(); !l.empty(); l = bp->try_acquire())
        held.push_back(std::move(l));
    return p || a;
  }
  // Runs `d` of virtual time; a loop that progresses forever without time advancing (a
  // spin) is stopped after a million passes and counted.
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
      instant next = std::min({n->deadline(), app->ex.next_timer(), n->w.next_event()});
      if (app->st)
        next = std::min(next, app->st->next_deadline());
      if (next > end)
        next = end;
      if (n->w.now() >= end)
        return;
      n->w.wait(next);
    }
  }

  // The function reports the cable gone (ECM NETWORK_CONNECTION), and the segment drops all.
  void set_link(bool up) {
    app->fn.notify_connection(up);
    n->seg.config().loss = up ? cfg.link.loss : 1.0;
  }
  void flap(duration down) {
    set_link(false);
    run_for(down);
    set_link(true);
  }

  unsigned clients_served() const {
    unsigned k = 0;
    for (bool b : sh.client_succeeded)
      k += b ? 1u : 0u;
    return k;
  }
  void report(const char* name) const {
    const auto& u = app->hc.stats();
    std::fprintf(stderr,
                 "  %s: sessions ok %llu, failed %llu, gave up %llu; clients served %u; resolved "
                 "%u (failed %u); dhcp renewals %u; link events %u; usb transfers %llu, packets "
                 "%llu, naks %llu\n",
                 name, static_cast<unsigned long long>(sh.ok),
                 static_cast<unsigned long long>(sh.failed),
                 static_cast<unsigned long long>(sh.gave_up), clients_served(), sh.resolved,
                 sh.resolve_failures, server_stats.renewals, app->link_events,
                 static_cast<unsigned long long>(u.transfers),
                 static_cast<unsigned long long>(app->dev.packets),
                 static_cast<unsigned long long>(app->dev.naks));
  }

  world_cfg cfg;
  std::vector<std::unique_ptr<fixed_buffer_pool<2048, 96>>> client_pools;
  std::unique_ptr<network> n;
  std::unique_ptr<app_host> app;
  shared_state sh;
  dhcp_server_stats server_stats;
  io::cancel_source stop;
  std::vector<buffer_pool*> starved;
  std::vector<lease> held;
  std::uint64_t spins = 0;
};

// Fetches /stats from the first client host, up to three tries; true if the whole body
// (Content-Length) came.
bool fetch_stats(sim_world& w, std::string& got) {
  for (int attempt = 0; attempt < 3; ++attempt) {
    got.clear();
    bool done = false;
    w.n->ex.spawn(
        fetch(*w.n, w.n->hosts[2]->net, *w.client_pools[0], addr(50), "/stats", got, &done));
    for (int s = 0; s < 35 && !done; ++s)
      w.run_for(seconds(1));
    const auto head = got.find("\r\n\r\n");
    const auto cl = got.find("\r\nContent-Length: ");
    if (!got.starts_with("HTTP/1.1 200 OK\r\n") || head == got.npos || cl == got.npos || cl > head)
      continue;
    if (got.size() - head - 4 == std::strtoull(got.c_str() + cl + 18, nullptr, 10))
      return true;
  }
  return false;
}
} // namespace

TEST_CASE("m1-sim rpi: USB bring-up finds the CDC-ECM function as the image does") {
  sim_world w({});
  REQUIRE(w.bring_up_usb());
  CHECK(w.app->nic.mac() == app_host::function_options().mac);
  CHECK(w.app->fn.data_on());
#if defined(VTR_WEB_APP_BOARD_RPI_3B)
  CHECK_EQ(w.app->found_on_port, function_port);
  CHECK_EQ(w.app->hub.ports(), 4u);
  // Port 1's device is enumerated and passed over, port 2 is empty (not reset), port 3 has it.
  CHECK_EQ(w.app->hub_fn.resets, 2u);
  CHECK(w.app->not_ecm.address == 2u);
  CHECK_EQ(w.app->function.address, 4u);
#else
  CHECK_EQ(w.app->root.address, 1u);
#endif
  CHECK(w.app->model_clean());
}

TEST_CASE("m1-sim rpi: the link fault matrix, with a link flap and starved pools") {
  struct row {
    const char* name;
    sim::link_config link;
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
      {"jitter 3 ms (reordering)", with([](auto& l) { l.jitter = milliseconds(3); })},
      {"all of them", with([](auto& l) {
         l.loss = 0.01;
         l.duplicate = 0.01;
         l.corrupt = 0.005;
         l.jitter = milliseconds(2);
       })},
  };
  std::uint64_t seed = 21;
  for (const row& r : rows) {
    world_cfg c;
    c.seed = seed++;
    c.link = r.link;
    sim_world w(c);
    REQUIRE(w.bring_up_usb());
    w.start();
    w.run_for(minutes(12));
    std::string stats;
    const bool stats_whole = fetch_stats(w, stats);
    w.flap(seconds(30));
    w.run_for(minutes(4));
    // Every pool of the app empty for 10 s; sessions succeed again afterwards.
    w.starve_all_pools();
    w.run_for(seconds(10));
    const bool pools_were_empty = !w.held.empty();
    w.release();
    const auto ok_before = w.sh.ok;
    w.run_for(minutes(8));
    const bool served_after = w.sh.ok > ok_before + 20;
    w.report(r.name);
    CHECK(stats_whole);
    CHECK(pools_were_empty);
    CHECK(served_after);
    CHECK_EQ(w.spins, 0u);
    CHECK(w.app->dhcp->current() == dhcp::state::bound);
    CHECK(w.app->st->interface().address == addr(50));
    CHECK(w.server_stats.renewals >= 6u);
    CHECK_EQ(w.sh.wrong_answers, 0u);
    CHECK(w.sh.resolved >= 5u);
    CHECK_EQ(w.clients_served(), client_hosts * clients_per_host);
    CHECK_EQ(w.sh.gave_up, 0u);
    CHECK_EQ(w.app->link_events, 2u); // down, then up: from the function's notifications
    CHECK_EQ(w.app->nic.stats().link_changes, 2u);
    CHECK_EQ(w.app->dhcp->stats().reboots, 1u); // the link came back: the lease confirmed
    CHECK(w.app->model_clean());
  }
}

TEST_CASE("m1-sim rpi: /stats reports the ECM and DWC2 counters") {
  world_cfg c;
  c.seed = 5;
  c.resolve_every = seconds(20);
  sim_world w(c);
  REQUIRE(w.bring_up_usb());
  w.start();
  w.run_for(minutes(3));
  std::string got;
  REQUIRE(fetch_stats(w, got));
  if (std::getenv("SHOW"))
    std::printf("  /stats response:\n%s\n", got.c_str());
  for (const char* key :
       {"\nhttp.requests ", "\nmdns.queries ", "\ntcp.connections ", "\ndhcp.acks ",
        "\necm.rx_frames ", "\necm.link_changes 0\n", "\ndwc2.transfers ", "\ndwc2.port_losses 0\n",
        "\npool.rx.count 32 gauge\n"})
    CHECK(got.find(key) != got.npos);
  CHECK(w.app->model_clean());
}
