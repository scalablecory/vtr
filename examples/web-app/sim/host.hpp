// The simulated twin's application host (twin.hpp has the whole picture): the device model
// and driver the build selects, the native stack, the DHCP client and the app, with the
// same pool sizes as the bootable image. Built with VTR_WEB_APP_SIM_E1000E or
// VTR_WEB_APP_SIM_IGB, the Intel driver of the image of that name over its register model;
// otherwise virtio-net over its device model. host.cpp holds the definitions.
#pragma once

#include "../app.hpp"
#include "../native.hpp"
#include "../report_net.hpp"
#include "sim_network.hpp"
#ifdef VTR_WEB_APP_SIM_HTTPS
#include "../https.hpp"
#include "../test_credentials.hpp"

#include "../credentials_check.hpp"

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
#include <vtr/dhcp/dhcp.hpp>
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

namespace m1_sim {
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
inline void set_device_link(device_model& d, bool up) { d.set_link(up); }
inline void hold_device_tx(device_model& d) { d.tx_paused = true; }
inline void release_device_tx(device_model& d) {
  d.tx_paused = false;
  d.run_tx();
}
inline std::uint64_t device_gso_pieces(const device_model&) { return 0; }
[[maybe_unused]] inline std::uint64_t device_gso_frames(const device_model&) { return 0; }
#else
using device_model = virtio::testing::sim_net_device;
using device_dma = virtio::testing::host_dma;
using nic_type = virtio::net_device<device_model, device_dma>;
constexpr const char* nic_group = "virtio";
constexpr bool device_segments = true;
constexpr std::size_t ring_align = 64;
inline void set_device_link(device_model& d, bool up) { d.link = up; }
inline void hold_device_tx(device_model& d) { d.hold_tx = true; }
inline void release_device_tx(device_model& d) { d.release_tx(); }
inline std::uint64_t device_gso_pieces(const device_model& d) { return d.gso_pieces; }
[[maybe_unused]] inline std::uint64_t device_gso_frames(const device_model& d) {
  return d.gso_frames;
}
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
crypto::hmac_drbg make_drbg(random::seeded_source& s);
web_app::tls_signer test_key();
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
  app_host(network& n, std::uint64_t seed);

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

// The app's tasks: the receive loop, the bridge from the segment, the link watch and the
// app itself.
task<void> run_app(app_host& h, io::cancel_token stop);
} // namespace m1_sim
