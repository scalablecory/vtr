// The twin's host for the UEFI images (uefi.cpp): virtio-net over its device model (with
// event indexes, checksum offload and segmentation offload negotiated, the large frames
// from the image's pool) or, built with VTR_WEB_APP_SIM_E1000E or VTR_WEB_APP_SIM_IGB, the
// Intel driver of the image of that name over its register model (hal/e1000/tests/
// sim_nic.hpp), without segmentation offload (the driver offers none) or checksum
// vouching. board_nic.cpp holds the definitions.
#pragma once

#if defined(VTR_WEB_APP_SIM_E1000E) || defined(VTR_WEB_APP_SIM_IGB)
#define VTR_WEB_APP_SIM_INTEL 1
#include "sim_nic.hpp"
#else
#include "sim_device.hpp"

#include <vtr/virtio/net.hpp>
#endif

#include "env.hpp"

#include <memory>

namespace m1_sim {
#ifdef VTR_WEB_APP_SIM_INTEL
#ifdef VTR_WEB_APP_SIM_E1000E
using nic_chip = e1000::e1000e_chip;
#else
using nic_chip = e1000::igb_chip;
#endif
using device_model = e1000::testing::sim_nic<nic_chip>;
using device_dma = e1000::testing::host_dma;
using nic_type = e1000::nic_device<device_model::space::bus_type, device_dma, nic_chip>;
#else
using device_model = virtio::testing::sim_net_device;
using device_dma = virtio::testing::host_dma;
using nic_type = virtio::net_device<device_model, device_dma>;
#endif

// The app's machine: the device model, the driver, the stack, the DHCP client and the app,
// with growing pools of the bootable image's buffer sizes over the host's refusing pages
// (host.hpp), except on the receive side, which is split in two here (posted and swapped;
// see rx_pool below) where the image has one pool.
struct app_host {
#ifdef VTR_WEB_APP_SIM_INTEL
#ifdef VTR_WEB_APP_SIM_E1000E
  static constexpr const char* nic_group = "e1000e";
#else
  static constexpr const char* nic_group = "igb";
#endif
  static constexpr bool device_segments = false;
  static constexpr std::size_t ring_align = 128;
  // The large frames' pool never grew: the driver offers no segmentation offload.
  static constexpr const char* stats_keys[] = {"\npool.tso.count 0 gauge\n", ".interrupt_rearms "};
#else
  static constexpr const char* nic_group = "virtio";
  static constexpr bool device_segments = true;
  static constexpr std::size_t ring_align = 64;
  // The large frames' pool grew for /stats (a slab a buffer: the one this response holds
  // and the spare its predecessor gave back).
  static constexpr const char* stats_keys[] = {"\npool.tso.count 2 gauge\n",
                                               "\nvirtio.needs_reset 0\n"};
#endif
  static constexpr bool brings_up = false;
  static constexpr unsigned client_divisor = 1;
  static constexpr unsigned idle_polls_per_minute = 0; // link changes interrupt
  // 60 virtual hours; under ASan (`sanitized`) 8 hours and half the clients (60 took over
  // 270 s there on the Intel twins).
  static constexpr duration long_run_period = sanitized ? hours(2) : hours(12);
  static constexpr int long_run_periods = sanitized ? 3 : 4;
  static constexpr unsigned long_run_clients = sanitized ? 10 : 20;
  static constexpr unsigned work_per_frame = 2; // the bridge, then the driver and stack

  app_host(network& n, std::uint64_t seed);

  // One pass: the driver's interrupt work, the device's frames onto the segment, and what
  // the image does on a link-change interrupt (here checked on every pass).
  bool device_step() { return false; } // the model works inside the driver's accesses
  bool step();
  instant next_deadline() { return st->next_deadline(); }
  buffer_pool* pool(resource r) noexcept;
  // Whether `p` (one of pool()'s) may take slabs: a starved pool may not, so it stays
  // empty once the twin holds its buffers.
  void refuse_growth(const buffer_pool* p, bool refuse) noexcept;
  unsigned link_changes() const noexcept { return link_events; }

  void set_link(bool up) {
#ifdef VTR_WEB_APP_SIM_INTEL
    dev->set_link(up);
#else
    dev->link = up;
#endif
  }
  void hold_tx() {
#ifdef VTR_WEB_APP_SIM_INTEL
    dev->tx_paused = true;
#else
    dev->hold_tx = true;
#endif
  }
  void release_tx() {
#ifdef VTR_WEB_APP_SIM_INTEL
    dev->tx_paused = false;
    dev->run_tx();
#else
    dev->release_tx();
#endif
  }
  bool device_clean() const {
    for (const char* v : dev->violations)
      std::fprintf(stderr, "  the driver broke a device rule: %s\n", v);
    return dev->violations.empty();
  }
#ifdef VTR_WEB_APP_SIM_INTEL
  std::uint64_t gso_pieces() const { return 0; }
  std::uint64_t gso_frames() const { return 0; }
#else
  std::uint64_t gso_pieces() const { return dev->gso_pieces; }
  std::uint64_t gso_frames() const { return dev->gso_frames; }
#endif

  const io::mac_address mac{{0x02, 0x76, 0x74, 0x72, 0x00, 0x02}};
  // The pages every pool below takes its slabs from (host.hpp), and the request arenas'
  // heap; before the pools, which give their slabs back when destroyed, and the app, whose
  // arena memory gives its spare page back.
  host_pages pages{1};
  host_heap heap{2};
  // Pools first: the driver, the stack and the sockets declared below hold their leases
  // until they are destroyed, so the pools must outlive them. They grow as the image's do
  // (paged_buffer_pool, decision 0113 item 7), with the image's buffer sizes.
#ifdef VTR_WEB_APP_SIM_WAITS
  twin_pages conn_pages{&pages}, resp_pages{&pages};
  http_buffers buffers{own_ex, 16384, 4096, conn_pages, resp_pages}; // keeps own_ex's address
  buffer_pool& conn_pool = buffers.conn_pool();
  buffer_pool& resp_pool = buffers.resp_pool();
#else
  twin_pool conn_pool{16384, {&pages}};
  twin_pool resp_pool{4096, {&pages}};
#endif
  twin_pool mdns_pool{2048, {&pages}};
  twin_pool dhcp_pool{2048, {&pages}};
  twin_pool tx_pool{2048, {&pages}};
  twin_pool nic_rx_pool{2048, {&pages}}; // posted to the device (128, MRG_RXBUF)
  // Swapped in by the receive loop for the frames the stack keeps (the image has one pool
  // for both).
  twin_pool rx_pool{2048, {&pages}};
  twin_pool reasm_pool{9216, {&pages}};
  // Segmentation offload, as the image (review P9R-5): the device model offers HOST_TSO4/6
  // and cuts each large frame; a response longer than one segment (/stats) uses it.
  twin_pool tso_pool{65536, {&pages}};
  fixed_buffer_pool<2048, 64> bridge_pool; // the segment's side, not the image's
  sim::packet_port port;
  random::generator rng;
  // The app's own executor: its tasks and timers only (the simulated hosts run on the
  // network's).
  exec::executor own_ex;
  exec::executor* ex;
  std::unique_ptr<device_model> dev;
  device_dma dma;
  std::vector<std::byte> dma_mem;
  nic_type nic;
  net::tcp_buffer_pools<twin_pages> tcp_buffers{native_tcp_rx, native_tcp_tx, {&pages}};
  std::optional<native_stack> st;
  std::optional<http_listener_type> listener;
  std::optional<net::legacy::udp_socket> mdns, dhcp_sock;
  std::optional<notifying_dhcp_host> adapter;
  std::optional<dhcp_client> dhcp;
#ifdef VTR_WEB_APP_SIM_HTTPS
  std::unique_ptr<server_tls> tls;
  std::optional<net::legacy::tcp_listener> secure;
#endif
  env e{};
  std::optional<web_app::app<env>> a;
  unsigned link_events = 0;
  // Mark every frame DATA_VALID, corrupted ones included: what the stack sees of a hostile
  // peer that sends garbage headers with correct checksums (virtio-net only).
  bool vouch_all = false;
  std::uint64_t bridged = 0; // frames from the segment handed to the device
  port_failures port_failed; // the bridge's sends and receives `port` threw for
};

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
  emit(app_host::nic_group, std::span<const telemetry::counter>(vc));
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

// The app's tasks: the receive loop, the bridge from the segment and the app itself.
task<void> run_app(app_host& h, io::cancel_token stop);
} // namespace m1_sim
