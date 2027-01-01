// The twin's host for the GEM kernel image (kernel.cpp on xlnx-zcu102): the image's Cadence
// GEM driver over the GEM's register model (vtr/cadence/testing/sim_gem.hpp, with its
// QEMU-like clause 22 PHY on the MDIO port), the PHY driver, and the image's link path
// (gem_link.hpp: the PHY's bring-up, the PHY poll as a polled source, the gem and phy
// counter groups), with the image's rings (256) and pools. What differs from the image:
// the GEM's interrupt is serviced on every pass (the image acknowledges it on its line),
// DMA goes through the model's host_dma (identity, no cache maintenance), the PHY is the
// first on the port (the image takes the tree's phy-handle, the same PHY on QEMU), and the
// serial counter dump and test services are not run. board_gem.cpp holds the definitions.
#pragma once

#include "../gem_link.hpp"

#include <vtr/cadence/gem.hpp>
#include <vtr/cadence/testing/sim_gem.hpp>
#include <vtr/phy/phy.hpp>

#include "env.hpp"

namespace m1_sim {
using device_model = cadence::testing::sim_gem;
using device_dma = cadence::testing::host_dma;
using nic_type = cadence::gem_device<device_model::space::bus_type, device_dma>;
using mdio_type = cadence::gem_mdio<device_model::space::bus_type>;
using phy_type = phy::c22_phy<mdio_type>;
using watch_type = web_app::gem::link_watch<phy_type, nic_type, dhcp_client, web_app::app<env>>;

// The twin's serial line (what the image would print on its UART).
extern std::string serial;
void print(const char* fmt, ...) noexcept __attribute__((format(printf, 1, 2)));

struct app_host {
  static constexpr const char* nic_group = "gem";
  static constexpr bool device_segments = false;
  static constexpr bool brings_up = false;
  static constexpr unsigned client_divisor = 1;
  static constexpr unsigned idle_polls_per_minute = 60; // the PHY, once a second
  // 60 virtual hours; under ASan (`sanitized`) 8 hours and half the clients (60 took over
  // 270 s there).
  static constexpr duration long_run_period = sanitized ? hours(2) : hours(12);
  static constexpr int long_run_periods = sanitized ? 3 : 4;
  static constexpr unsigned long_run_clients = sanitized ? 10 : 20;
  static constexpr unsigned work_per_frame = 2;   // the bridge, then the driver and stack
  static constexpr std::size_t ring_align = 4096; // as the image's DMA memory
  static constexpr std::uint16_t ring = 256;      // kernel.cpp's
  // pool.rx.count: the 256 buffers posted and the swaps', in slabs of four.
  static constexpr const char* stats_keys[] = {"\ngem.interrupts ", "\nphy.polls ",
                                               "\nphy.interval_s 1 gauge\n",
                                               "\npool.rx.count 260 gauge\n"};

  app_host(network& n, std::uint64_t seed);
  ~app_host() { nic.shutdown(); }
  app_host(const app_host&) = delete;
  app_host& operator=(const app_host&) = delete;

  // One pass: the image's interrupt work (the line acknowledged, the driver polled), the
  // frames the model sent onto the segment, and the PHY poll when it is due.
  bool device_step() { return false; } // the model works inside the driver's accesses
  bool step();
  instant next_deadline() {
    return std::min({st->next_deadline(), nic.next_deadline(), watch->next_deadline()});
  }
  buffer_pool* pool(resource r) noexcept;
  // Whether `p` (one of pool()'s) may take slabs: a starved pool may not, so it stays
  // empty once the twin holds its buffers.
  void refuse_growth(const buffer_pool* p, bool refuse) noexcept;
  unsigned link_changes() const noexcept { return watch->events(); }

  void set_link(bool up) { dev.set_cable(up); }
  void hold_tx() { dev.opts().tx_paused = true; }
  void release_tx() {
    dev.opts().tx_paused = false;
    dev.run_tx();
  }
  bool device_clean() const;
  std::uint64_t gso_pieces() const { return 0; }
  std::uint64_t gso_frames() const { return 0; }

  const io::mac_address mac{{0x02, 0x76, 0x74, 0x72, 0x00, 0x02}};
  // The pages every pool below takes its slabs from (host.hpp), and the request arenas'
  // heap; before the pools, which give their slabs back when destroyed, and the app, whose
  // arena memory gives its spare page back.
  host_pages pages{1};
  host_heap heap{2};
  // Pools first, kernel.cpp's buffer sizes, growing as its pools do: everything below holds
  // leases from them.
  twin_pool conn_pool{16384, {&pages}};
  twin_pool resp_pool{4096, {&pages}};
  twin_pool mdns_pool{2048, {&pages}};
  twin_pool dhcp_pool{2048, {&pages}};
  twin_pool tx_pool{2048, {&pages}};
  twin_pool reasm_pool{9216, {&pages}};
  // 256 posted to the device (one per receive descriptor), the rest for swaps.
  twin_pool rx_pool{2048, {&pages}};
  fixed_buffer_pool<2048, 64> bridge_pool; // the segment's side, not the image's
  sim::packet_port port;
  random::generator rng;
  exec::executor own_ex;
  device_dma dma;
  device_model dev;
  std::vector<std::byte> dma_mem;
  nic_type nic;
  std::optional<mdio_type> mdio;
  std::optional<phy_type> phy_dev;
  net::tcp_buffer_pools<twin_pages> tcp_buffers{native_tcp_rx, native_tcp_tx, {&pages}};
  std::optional<native_stack> st;
  std::optional<net::legacy::tcp_listener> listener;
  std::optional<net::legacy::udp_socket> mdns, dhcp_sock;
  std::optional<notifying_dhcp_host> adapter;
  std::optional<dhcp_client> dhcp;
  env e{};
  std::optional<web_app::app<env>> service;
  std::optional<watch_type> watch;
  bool vouch_all = false;    // the GEM vouches for no checksum: unused
  std::uint64_t bridged = 0; // frames from the segment handed to the device
  port_failures port_failed; // the bridge's sends and receives `port` threw for
};

// kernel.cpp's groups (but the platform's frame pool, which this host has not).
template <class Emit>
void env::report_counters(Emit&& emit) const {
  web_app::report::stack(emit, *h->st);
  web_app::report::dhcp(emit, h->dhcp->stats());
  web_app::gem::report_gem(emit, h->nic);
  web_app::gem::report_phy(emit, *h->watch);
  web_app::report::executor(emit, h->own_ex);
  web_app::report::pool(emit, "pool.conn", h->conn_pool);
  web_app::report::pool(emit, "pool.resp", h->resp_pool);
  web_app::report::pool(emit, "pool.mdns", h->mdns_pool);
  web_app::report::pool(emit, "pool.dhcp", h->dhcp_pool);
  web_app::report::pool(emit, "pool.tx", h->tx_pool);
  web_app::report::pool(emit, "pool.rx", h->rx_pool);
  web_app::report::pool(emit, "pool.reasm", h->reasm_pool);
}

// The app's tasks: the receive loop, the bridge from the segment and the app itself.
task<void> run_app(app_host& h, io::cancel_token stop);
} // namespace m1_sim
