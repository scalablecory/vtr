// The Raspberry Pi compositions' machine above the USB host controller, shared by the
// kernel images (rpi.cpp) and their simulated twin (sim/board_rpi.hpp) so that both run
// this code rather than two copies of it: the pools at the image's sizes, the CDC-ECM
// device (or, in the 3B's LAN9514 build, VTR_WEB_APP_NIC_LAN95XX, the LAN95xx device) and the
// supervisor on rpi_usb.hpp's path, the USB bring-up, the stack built with the function's MAC
// address, the DHCP client, the app and its environment, the link watch, and the tasks
// that serve. What stays in rpi.cpp is the platform's: the tree, the power domain, the
// controller's init with its DMA window, its interrupt, the clock, the entropy, the frame
// allocator's counters (Extra) and the 30 s counter dump (report.hpp's every(), which the
// twin runs too).
//
// The environment and build_stack are mirrored in hyperv_app.hpp: change both.
//
// `Host` is the DWC2 host driver over the board's registers (the image) or over the
// register model (the twin). Under VTR_WEB_APP_TEST_SERVICES the app also serves TCP
// discard, chargen and /stats (the test image; the twin is built that way).
#pragma once

#include "app.hpp"
#include "native.hpp"
#include "report_net.hpp"
#include "rpi_usb.hpp"

#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vtr/dhcp/dhcp.hpp>
#include <vtr/net/device.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>

namespace web_app::rpi {

namespace dhcp = vtr::dhcp;
namespace mdns = vtr::mdns;
namespace net = vtr::net;
namespace random = vtr::random;

// No counter groups beyond the composition's (the twin's).
struct no_extra_counters {
  template <class Emit>
  void operator()(Emit&) const {}
};

// `Pages` is what the pools take slabs from: the system pages, or the twin's refusing ones
// (sim/host.hpp's twin_pages).
template <class Host, class Extra = no_extra_counters, alloc::allocator Pages = alloc::pages>
class composition {
public:
  using pool_type = vtr::paged_buffer_pool<Pages>;
  using usb_pool_type = pool_type;
#if defined(VTR_WEB_APP_NIC_LAN95XX)
  using nic_type = vtr::lan95xx::device<Host, exec::executor, 16>;
  using path_type = lan_path<Host, usb_pool_type>;
#else
  using nic_type = usb::cdc::ecm_device<Host, exec::executor, 32>;
  using path_type = path_for<Host, usb_pool_type>;
#endif
  using supervisor_type = usb::cdc::supervisor<nic_type, path_type, exec::executor, usb_pool_type>;
  using dhcp_client = dhcp::client<net::legacy::udp_socket, exec::executor, notifying_dhcp_host>;

  // The app's environment: the executor, the sockets, the pools and the DHCP client.
  struct env {
    composition* c;
#ifdef VTR_WEB_APP_TEST_SERVICES
    static constexpr bool stats_route = true;
    net::legacy::tcp_listener& discard_listener() { return *c->discard; }
    net::legacy::tcp_listener& chargen_listener() { return *c->chargen; }
#endif
    static constexpr bool address_events = true;
    void on_mdns_state(mdns::state s, const char* hostname) noexcept {
      // A ready line at the first serving state, and a fresh one after a conflict's rename.
      const std::string_view name(hostname);
      if (s != mdns::state::serving || name == std::string_view(c->ready_name))
        return;
      c->ready_name[name.copy(c->ready_name, sizeof c->ready_name - 1)] = 0;
      c->print("ready: %s.local serving HTTP at %lld ms since power-on\n", hostname,
               ms(c->ex.now()));
    }
    exec::executor& timers() { return c->ex; }
    exec::executor& spawner() { return c->ex; }
    net::legacy::tcp_listener& http_listener() { return *c->listener; }
    net::legacy::udp_socket& mdns_socket() { return *c->mdns_sock; }
    io::ipv4_address address() const noexcept { return c->st->interface().address; }
    bool on_link(io::ipv4_address to) const noexcept { return c->st->interface().on_link(to); }
    vtr::buffer_pool& conn_pool() { return c->conn_pool; }
    vtr::buffer_pool& resp_pool() { return c->resp_pool; }
    vtr::buffer_pool& mdns_pool() { return c->mdns_pool; }
    const char* name() const { return board_name; }
    const char* hostname() const { return "vtr"; }
    random::generator& rng() { return *c->rng; }
    task<void> configure_network(io::cancel_token stop) { co_await c->dhcp->run(stop); }
    template <class Emit>
    void report_counters(Emit&& emit) const {
      web_app::report::stack(emit, *c->st);
      web_app::report::dhcp(emit, c->dhcp->stats());
#if defined(VTR_WEB_APP_NIC_LAN95XX)
      report_lan(emit, c->nic, c->sup, c->hc);
#else
      report_usb(emit, c->nic, &c->sup, c->hc);
#endif
      web_app::report::executor(emit, c->ex);
      web_app::report::pool(emit, "pool.conn", c->conn_pool);
      web_app::report::pool(emit, "pool.resp", c->resp_pool);
      web_app::report::pool(emit, "pool.mdns", c->mdns_pool);
      web_app::report::pool(emit, "pool.dhcp", c->dhcp_pool);
      web_app::report::pool(emit, "pool.tx", c->tx_pool);
      web_app::report::pool(emit, "pool.rx", c->rx_pool);
      web_app::report::pool(emit, "pool.reasm", c->reasm_pool);
      c->extra(emit);
    }
  };

  // The function's link notifications (ECM's NETWORK_CONNECTION, or the LAN9514's PHY
  // interrupt, read by nic.run) and the supervisor's detach and start reach DHCP and mDNS
  // as the virtio composition's link interrupts do: the driver records them, and this
  // event source of the run loop
  // looks at the record after every wake (no timer, so no wakeup of its own, and a full
  // timer heap cannot stop it). `events` counts the changes passed on.
  struct link_watch {
    composition* c;
    unsigned events = 0;
    bool poll() noexcept {
      if (!c->a)
        return false;
      const auto up = c->nic.link_changed();
      if (!up)
        return false;
      ++events;
      c->print("link %s\n", *up ? "up" : "down");
      c->dhcp->link_changed(*up);
      c->a->responder.link_changed(*up);
      return true;
    }
  };

  // `source`: what every pool takes its slabs from (the system pages; a twin's refusing
  // ones), copied into each pool.
  composition(Host& host, exec::executor& executor, random::generator& generator, print_fn out,
              Extra more = {}, Pages source = {}) noexcept
      : hc(host), ex(executor), rng(&generator), print(out), extra(more), pages(source),
        nic(host, executor),
#if defined(VTR_WEB_APP_BOARD_RPI_3B)
        path(host, executor, usb_pool),
#else
        path(host, executor),
#endif
        sup(nic, path, executor, usb_pool) {
  }
  composition(const composition&) = delete;
  composition& operator=(const composition&) = delete;

#if defined(VTR_WEB_APP_NIC_LAN95XX)
  // The image's first phase: the LAN9514's function found behind the hub and started, with
  // `mac` (the address the firmware put in the tree) or else the one the chip loaded (the
  // stack needs it; the supervisor's restarts keep it). Sets usb_up.
  task<void> bring_up(std::optional<io::mac_address> mac = std::nullopt) {
    vtr::lease scratch = usb_pool.try_acquire();
    io::result<void> r = std::unexpected(io::error::no_buffer_space);
    if (!scratch.empty()) {
      auto f = co_await path.attach(scratch, {});
      if (!f)
        r = std::unexpected(f.error());
      else
        r = co_await nic.start(path.function(), *f, std::move(scratch), {}, mac);
    }
    usb_up = report_bring_up(path, r, print);
  }
#else
  // The image's first phase: the supervisor's first attempt at the function (the stack
  // needs its MAC address). Sets usb_up.
  task<void> bring_up() {
    const auto r = co_await sup.attempt({});
    usb_up = report_bring_up(path, r, print);
  }
#endif

  // The stack with the function's MAC address, its sockets, the DHCP client and the app;
  // false if a socket cannot be had. `tcp_buffers`: the connections' pools
  // (a net::tcp_buffer_pools), which outlive the stack.
  bool build_stack(time::clock_ref clock, net::tcp_pools tcp_buffers) {
    const auto mac = nic.mac();
    print("%s: %s %02x:%02x:%02x:%02x:%02x:%02x over DWC2, MTU %u, at %lld ms since "
          "power-on\n",
          board_name, nic_name, mac.bytes[0], mac.bytes[1], mac.bytes[2], mac.bytes[3],
          mac.bytes[4], mac.bytes[5], nic.capabilities().mtu, ms(clock.now()));
    net::stack_config scfg{.secret = random::key{rng->next(), rng->next()}};
    scfg.mac = mac;
    apply_native_config(scfg);
    st.emplace(scfg, native_limits, clock, tx_pool, tcp_buffers);
    net::attach_device(*st, nic);
    st->enable_reassembly(reasm_pool);
    auto l = net::legacy::tcp_listen(*st, 80);
    auto m = net::legacy::udp_bind(*st, mdns::port);
    auto d = net::legacy::udp_bind(*st, dhcp::client_port);
    if (!l || !m || !d)
      return false;
    listener.emplace(std::move(*l));
    mdns_sock.emplace(std::move(*m));
    dhcp_sock.emplace(std::move(*d));
#ifdef VTR_WEB_APP_TEST_SERVICES
    auto ds = net::legacy::tcp_listen(*st, 9);
    auto cg = net::legacy::tcp_listen(*st, 19);
    if (!ds || !cg)
      return false;
    discard.emplace(std::move(*ds));
    chargen.emplace(std::move(*cg));
#endif
    st->join_group(mdns::group);
    adapter.emplace(*st);
    dhcp::config dc{.seed = random::key{rng->next(), rng->next()}};
    dc.hostname = "vtr";
    dhcp.emplace(*dhcp_sock, ex, *adapter, mac, dhcp_pool, dc);
    net::report_address_loss(*st, *dhcp);
    e.c = this;
    a.emplace(e);
    adapter->on_change(&composition::address_changed, this);
    return true;
  }

  // The image's second phase: the receive loop, the USB Ethernet device's notifications
  // and transmit work, the supervisor, and the app.
  task<void> serve(io::cancel_token stop) {
    ex.spawn(net::receive_loop(*st, nic, rx_pool, stop));
    ex.spawn(nic.run(stop));
    ex.spawn(sup.run(stop));
    co_await a->run(stop);
  }

  Host& hc;
  exec::executor& ex;
  random::generator* rng;
  print_fn print;
  [[no_unique_address]] Extra extra;
  [[no_unique_address]] Pages pages; // the pools' source, given to each below
  // Pools first: everything below holds leases from them. Each takes slabs from `Pages` as
  // it is used and gives them back with one spare (decision 0113 item 7); the stack's and
  // the server's limits bound them.
  pool_type conn_pool{16384, pages};
  // 8 KiB: /stats of the LAN9514 build (its device's, the supervisor's, the controller's and
  // the card's groups) passed the 3.5 KiB of body a 4 KiB buffer holds.
  pool_type resp_pool{8192, pages};
  pool_type mdns_pool{2048, pages};
  pool_type dhcp_pool{2048, pages};
  pool_type tx_pool{2048, pages};
  pool_type reasm_pool{9216, pages};
  // One receive in flight on the bulk IN endpoint at a time (receive_loop), the rest for
  // the stack's swaps; and the USB requests' scratch.
  pool_type rx_pool{2048, pages};
  usb_pool_type usb_pool{2048, pages};
  nic_type nic;
  path_type path;      // the hub's port or the root port (rpi_usb.hpp)
  supervisor_type sup; // the bring-up (CDC-ECM), and recovery after a loss
  bool usb_up = false;
  char ready_name[64] = {}; // the last ready line's name, the responder's label size
  std::optional<native_stack> st;
  std::optional<net::legacy::tcp_listener> listener;
  std::optional<net::legacy::udp_socket> mdns_sock, dhcp_sock;
#ifdef VTR_WEB_APP_TEST_SERVICES
  std::optional<net::legacy::tcp_listener> discard, chargen;
#endif
  std::optional<notifying_dhcp_host> adapter;
  std::optional<dhcp_client> dhcp;
  env e{};
  std::optional<web_app::app<env>> a;
  link_watch link{this};

private:
  static long long ms(time::instant t) { return static_cast<long long>(t.ns / 1'000'000); }
  static void address_changed(void* ctx) noexcept {
    auto& c = *static_cast<composition*>(ctx);
    char text[16];
    text[io::format(c.st->interface().address, text)] = 0;
    c.print("address %s at %lld ms since power-on\n", text, ms(c.ex.now()));
    c.a->address_changed();
  }
};

} // namespace web_app::rpi
