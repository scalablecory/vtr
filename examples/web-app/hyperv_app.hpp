// The Hyper-V composition's machine above the network device, shared by the image (hyperv.cpp) and
// its simulated twin (sim/board_hyperv.hpp) so that both run this code: the pools at the image's
// sizes, the stack built with the device's MAC address, the DHCP client, the app and its
// environment, and what serves on NetVSC (<vtr/web_host/hyperv_adapter.hpp>) with the boot disk
// beside it (hyperv_disk.hpp). What stays in hyperv.cpp is the platform's: the hypervisor's clock
// and timer, the bus, the choice of the device at boot, virtio-net, the entropy and the resets.
//
// The machine does not know which device it is on: the stack calls the device through the
// function attach_device() gave it, and the receive loop is the device's own. So the choice
// of a device at boot costs no branch for a packet.
//
// The environment and build_stack are mirrored in rpi_app.hpp: change both.
//
// Under VTR_WEB_APP_TEST_SERVICES the app also serves TCP discard, chargen and /stats, and the
// machine TCP echo (hyperv_echo.hpp): the test image; the twin is built that way.
#pragma once

#include "app.hpp"
#include "hyperv_disk.hpp"
#include "native.hpp"
#include "report_net.hpp"
#ifdef VTR_WEB_APP_TEST_SERVICES
#include "hyperv_echo.hpp"
#endif

#include <optional>
#include <string_view>
#include <utility>
#include <vtr/dhcp/dhcp.hpp>
#include <vtr/net/device.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/web_host/hyperv_adapter.hpp>
#include <vtr/web_host/hyperv_boot.hpp>

namespace web_app::hyperv {

namespace dhcp = vtr::dhcp;
namespace mdns = vtr::mdns;
namespace net = vtr::net;
namespace random = vtr::random;

// `Extra` reports the device's and the platform's counter groups. `Pages` is what the pools
// take slabs from: the system pages, or the twin's refusing ones (sim/host.hpp's twin_pages).
template <class Extra, alloc::allocator Pages = alloc::pages>
class composition {
public:
  using pool_type = vtr::paged_buffer_pool<Pages>;
  using dhcp_client = dhcp::client<net::legacy::udp_socket, exec::executor, notifying_dhcp_host>;

  // The app's environment: the executor, the sockets, the pools and the DHCP client.
  struct env {
    composition* machine;
#ifdef VTR_WEB_APP_TEST_SERVICES
    static constexpr bool stats_route = true;
    net::legacy::tcp_listener& discard_listener() { return *machine->discard; }
    net::legacy::tcp_listener& chargen_listener() { return *machine->chargen; }
#endif
    static constexpr bool address_events = true;
    void on_mdns_state(mdns::state s, const char* hostname) noexcept {
      // A ready line at the first serving state, and a fresh one after a conflict's rename.
      const std::string_view name(hostname);
      if (s != mdns::state::serving || name == std::string_view(machine->ready_name))
        return;
      machine->ready_name[name.copy(machine->ready_name, sizeof machine->ready_name - 1)] = 0;
      machine->print("ready: %s.local serving HTTP at %lld ms since power-on\n", hostname,
                     ms(machine->ex.now()));
    }
    exec::executor& timers() { return machine->ex; }
    exec::executor& spawner() { return machine->ex; }
    net::legacy::tcp_listener& http_listener() { return *machine->listener; }
    net::legacy::udp_socket& mdns_socket() { return *machine->mdns_sock; }
    io::ipv4_address address() const noexcept { return machine->st->interface().address; }
    bool on_link(io::ipv4_address to) const noexcept {
      return machine->st->interface().on_link(to);
    }
    vtr::buffer_pool& conn_pool() { return machine->conn_pool; }
    vtr::buffer_pool& resp_pool() { return machine->resp_pool; }
    vtr::buffer_pool& mdns_pool() { return machine->mdns_pool; }
    const char* name() const { return machine->name; }
    const char* hostname() const { return "vtr"; }
    random::generator& rng() { return *machine->rng; }
    task<void> configure_network(io::cancel_token stop) { co_await machine->dhcp->run(stop); }
    template <class Emit>
    void report_counters(Emit&& emit) const {
      web_app::report::stack(emit, *machine->st);
      web_app::report::dhcp(emit, machine->dhcp->stats());
      machine->extra(emit);
      web_app::report::executor(emit, machine->ex);
      web_app::report::pool(emit, "pool.conn", machine->conn_pool);
      web_app::report::pool(emit, "pool.resp", machine->resp_pool);
      web_app::report::pool(emit, "pool.mdns", machine->mdns_pool);
      web_app::report::pool(emit, "pool.dhcp", machine->dhcp_pool);
      web_app::report::pool(emit, "pool.tx", machine->tx_pool);
      web_app::report::pool(emit, "pool.rx", machine->rx_pool);
      web_app::report::pool(emit, "pool.reasm", machine->reasm_pool);
    }
  };

  // `source`: what every pool takes its slabs from, copied into each. `composition_name` is
  // the greeting's.
  composition(exec::executor& executor, random::generator& generator, print_fn out, Extra more,
              const char* composition_name, Pages source = {}) noexcept
      : ex(executor), rng(&generator), print(out), extra(more), name(composition_name),
        pages(source) {}
  composition(const composition&) = delete;
  composition& operator=(const composition&) = delete;

  // The stack on `device`, its sockets, the DHCP client and the app; false if a socket cannot
  // be had. `tcp_buffers`: the connections' pools (a net::tcp_buffer_pools), which outlive
  // the stack, as `device` does.
  template <io::packet_device Device>
  bool build_stack(Device& device, time::clock_ref clock, net::tcp_pools tcp_buffers) {
    const io::mac_address mac = device.mac();
    net::stack_config scfg{.secret = random::key{rng->next(), rng->next()}};
    scfg.mac = mac;
    apply_native_config(scfg);
    st.emplace(scfg, native_limits, clock, tx_pool, tcp_buffers);
    net::attach_device(*st, device);
    st->enable_reassembly(reasm_pool);
    auto http_port = net::legacy::tcp_listen(*st, 80);
    auto mdns_port = net::legacy::udp_bind(*st, mdns::port);
    auto dhcp_port = net::legacy::udp_bind(*st, dhcp::client_port);
    if (!http_port || !mdns_port || !dhcp_port)
      return false;
    listener.emplace(std::move(*http_port));
    mdns_sock.emplace(std::move(*mdns_port));
    dhcp_sock.emplace(std::move(*dhcp_port));
#ifdef VTR_WEB_APP_TEST_SERVICES
    auto ds = net::legacy::tcp_listen(*st, 9);
    auto cg = net::legacy::tcp_listen(*st, 19);
    auto es = net::legacy::tcp_listen(*st, echo_port);
    if (!ds || !cg || !es)
      return false;
    discard.emplace(std::move(*ds));
    chargen.emplace(std::move(*cg));
    echo.emplace(std::move(*es));
#endif
    st->join_group(mdns::group);
    host.emplace(*st);
    dhcp::config dc{.seed = random::key{rng->next(), rng->next()}};
    dc.hostname = "vtr";
    dhcp.emplace(*dhcp_sock, ex, *host, mac, dhcp_pool, dc);
    net::report_address_loss(*st, *dhcp);
    surroundings.machine = this;
    service.emplace(surroundings);
    host->on_change(&composition::address_changed, this);
    return true;
  }

  // The services, each a task of its own, on the stack that build_stack made.
  void start_services(io::cancel_token stop) {
    ex.spawn(service->run(stop));
#ifdef VTR_WEB_APP_TEST_SERVICES
    ex.spawn(serve_echo(*echo, ex, conn_pool, stop));
#endif
  }

  // The device's link came or went: DHCP confirms the lease, and mDNS probes again.
  void link_changed(bool up) noexcept {
    ++link_changes;
    print("link %s\n", up ? "up" : "down");
    dhcp->link_changed(up);
    service->responder.link_changed(up);
  }

  exec::executor& ex;
  random::generator* rng;
  print_fn print;
  [[no_unique_address]] Extra extra;
  const char* name;
  [[no_unique_address]] Pages pages; // the pools' source, given to each below
  // Pools first: everything below holds leases from them. Each takes slabs from `Pages` as
  // it is used and gives them back with one spare (decision 0113 item 7); the stack's and
  // the server's limits bound them.
  pool_type conn_pool{16384, pages};
  pool_type resp_pool{8192, pages}; // a /stats page is over the 4 KiB buffer's body
  pool_type mdns_pool{2048, pages};
  pool_type dhcp_pool{2048, pages};
  pool_type tx_pool{2048, pages};
  pool_type reasm_pool{9216, pages};
  pool_type rx_pool{2048, pages};
  unsigned link_changes = 0;
  char ready_name[64] = {}; // the last ready line's name, the responder's label size
  std::optional<native_stack> st;
  std::optional<net::legacy::tcp_listener> listener;
  std::optional<net::legacy::udp_socket> mdns_sock, dhcp_sock;
#ifdef VTR_WEB_APP_TEST_SERVICES
  std::optional<net::legacy::tcp_listener> discard, chargen, echo;
#endif
  std::optional<notifying_dhcp_host> host;
  std::optional<dhcp_client> dhcp;
  env surroundings{};
  std::optional<web_app::app<env>> service;

private:
  static long long ms(time::instant t) { return static_cast<long long>(t.ns / 1'000'000); }
  static void address_changed(void* ctx) noexcept {
    auto& self = *static_cast<composition*>(ctx);
    char text[16];
    text[io::format(self.st->interface().address, text)] = 0;
    self.print("address %s at %lld ms since power-on\n", text, ms(self.ex.now()));
    self.service->address_changed();
  }
};

// The machine as a link_watch's `Tell`, from when its app is there.
template <class Composition>
struct tell_machine {
  Composition* machine;
  bool operator()(bool up, io::mac_address address) const noexcept {
    if (!machine->service)
      return false;
    if (up)
      take_address(*machine->st, *machine->dhcp, address);
    machine->link_changed(up);
    return true;
  }
};

// Serves on the adapter, started and with the stack built on it, until `stop` or an end it
// cannot recover from, which is returned; the app goes on without a link then, until `stop`.
template <class Composition, class Memory>
task<adapter_end> serve(Composition& machine, adapter<Memory>& network, boot_disk<Memory>& disk,
                        io::cancel_token stop) {
  machine.ex.spawn(disk.keep(stop));
  machine.start_services(stop);
  co_return co_await network.keep(*machine.st, machine.rx_pool, stop);
}

// serve(), and what the host does about an end it cannot recover from: `ending(end)`, a
// task. The app runs on beside it, without a link.
template <class Composition, class Memory, class Ending>
task<void> serve_to_end(Composition& machine, adapter<Memory>& network, boot_disk<Memory>& disk,
                        Ending ending, io::cancel_token stop) {
  const adapter_end end = co_await serve(machine, network, disk, stop);
  if (end != adapter_end::canceled)
    co_await ending(end);
}

} // namespace web_app::hyperv
