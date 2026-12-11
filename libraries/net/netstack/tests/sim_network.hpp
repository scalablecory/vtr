// Simulated hosts running the native stack on a shared Ethernet segment, plus a driver that
// runs the executor, the world and every stack together. Used by the netstack, dhcp and
// mdns tests.
#pragma once

#include <memory>
#include <vector>
#include <vtr/coro/detached.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/net/device.hpp>
#include <vtr/net/stack.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/sim/devices.hpp>
#include <vtr/sim/world.hpp>

namespace vtr::net::testing {

inline io::ipv4_address addr(std::uint8_t d) { return io::ipv4_address::from_octets(10, 0, 0, d); }

// A host whose stack has limits `L` (IPv6 tests give it IPv6 addresses).
template <stack_limits L = stack_limits{}>
struct basic_sim_host {
  basic_sim_host(sim::ethernet_segment& seg, time::clock_ref clk, io::mac_address mac,
                 ip::interface_config ipc, std::uint64_t seed, std::uint32_t rx_buffer = 8192,
                 std::uint32_t tx_buffer = 8192, const tcp::config& tcp_cfg = {},
                 bool syn_cookies = true, void (*configure)(stack_config&) = nullptr)
      : port(seg, mac),
        tcp_mem(sized_stack<L>::tcp_memory_needed(
            config(mac, ipc, seed, rx_buffer, tx_buffer, tcp_cfg, syn_cookies, configure))),
        net(config(mac, ipc, seed, rx_buffer, tx_buffer, tcp_cfg, syn_cookies, configure), clk, tx,
            tcp_mem) {
    attach_device(net, port);
  }
  // `configure`, when given, changes the configuration last (a test's own settings).
  static stack_config config(io::mac_address mac, ip::interface_config ipc, std::uint64_t seed,
                             std::uint32_t rx_buffer = 8192, std::uint32_t tx_buffer = 8192,
                             const tcp::config& tcp_cfg = {}, bool syn_cookies = true,
                             void (*configure)(stack_config&) = nullptr) {
    random::seeded_source entropy(seed * 131 + mac.bytes[5]); // per host
    random::key k{0, 0};
    (void)random::make_key(entropy, k);
    stack_config c{.secret = k};
    c.mac = mac;
    c.ip = ipc;
    c.tcp = tcp_cfg;
    c.tcp_rx_buffer = rx_buffer;
    c.tcp_tx_buffer = tx_buffer;
    c.syn_cookies = syn_cookies;
    if (configure)
      configure(c);
    return c;
  }
  sim::packet_port port;
  fixed_buffer_pool<2048, 256> tx, rx;
  std::vector<std::byte> tcp_mem;
  sized_stack<L> net;
  io::cancel_source stop;
  struct hook_t : detached_hook {
    basic_sim_host* host = nullptr;
  } loop_hook{};
  bool loop_running = false;
};
using sim_host = basic_sim_host<>;

// `Timers` is the executor's timer capacity (one per sleeping task or deadline); `L`, the
// limits of every host's stack.
template <std::size_t Timers = 256, stack_limits L = stack_limits{}>
class basic_sim_network {
public:
  using host_type = basic_sim_host<L>;
  explicit basic_sim_network(std::uint64_t seed = 1, sim::link_config link = {})
      : w(seed), b(w), clock(w), seg(b, link), ex(time::clock_ref(clock)) {}
  basic_sim_network(const basic_sim_network&) = delete;
  ~basic_sim_network() {
    for (auto& h : hosts)
      h->stop.request_cancel();
    for (int i = 0; i < 1000 && running_loops() > 0; ++i) {
      w.wait(time::instant::max());
      for (auto& h : hosts)
        h->net.poll();
    }
  }

  host_type& add_host(std::uint8_t last_octet, bool configured = true) {
    ip::interface_config ipc{};
    if (configured)
      ipc = {addr(last_octet), 24, {}};
    return add_host(last_octet, ipc);
  }
  // A host with MAC 02:00:00:00:00:`last_octet` and its own address, prefix and gateway.
  host_type& add_host(std::uint8_t last_octet, ip::interface_config ipc) {
    io::mac_address mac{{0x02, 0, 0, 0, 0, last_octet}};
    hosts.push_back(std::make_unique<host_type>(seg, time::clock_ref(clock), mac, ipc, last_octet,
                                                tcp_rx_buffer, tcp_tx_buffer, tcp_config,
                                                syn_cookies, configure));
    auto& h = *hosts.back();
    h.loop_running = true;
    h.loop_hook.host = &h;
    h.loop_hook.on_done = [](detached_hook* hk) noexcept {
      static_cast<typename host_type::hook_t*>(hk)->host->loop_running = false;
    };
    start_detached(receive_loop(h.net, h.port, h.rx, h.stop.token()), &h.loop_hook);
    return h;
  }

  std::size_t running_loops() const {
    std::size_t n = 0;
    for (auto& h : hosts)
      n += h->loop_running ? 1 : 0;
    return n;
  }

  // One pass; false if nothing happened.
  bool pass() {
    bool progress = ex.fire_timers() > 0;
    progress |= ex.run_ready(64) > 0;
    progress |= w.poll();
    for (auto& h : hosts)
      progress |= h->net.poll();
    return progress;
  }
  time::instant deadline() const {
    time::instant d = ex.next_timer();
    for (auto& h : hosts)
      d = std::min(d, h->net.next_deadline());
    return d;
  }
  // Runs until `done` or the virtual time limit; false on timeout or stall.
  template <class Done>
  bool run_until(Done&& done, time::duration limit = time::seconds(600)) {
    const time::instant end = w.now() + limit;
    while (!done()) {
      if (pass())
        continue;
      const time::instant d = deadline();
      if (d == time::instant::max() && w.pending_events() == 0)
        return false; // stall
      if (std::min(d, w.next_event()) > end)
        return false;
      w.wait(d);
    }
    return true;
  }
  bool run(task<void> t, time::duration limit = time::seconds(600)) {
    struct hook_t : detached_hook {
      bool done = false;
    } hook;
    hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
    start_detached(std::move(t), &hook);
    return run_until([&] { return hook.done; }, limit);
  }

  sim::world w;
  sim::io_backend b;
  sim::virtual_clock clock;
  sim::ethernet_segment seg;
  exec::fixed_executor<Timers> ex;
  std::vector<std::unique_ptr<host_type>> hosts;
  std::uint32_t tcp_rx_buffer = 8192, tcp_tx_buffer = 8192; // for hosts added after a change
  tcp::config tcp_config{};                                 // likewise
  bool syn_cookies = true;                                  // likewise
  void (*configure)(stack_config&) = nullptr; // likewise: any other setting, applied last
};
using sim_network = basic_sim_network<>;

} // namespace vtr::net::testing
