// The simulated twin's application host (twin.hpp has the whole picture): what every board's
// host shares, and the board the build selects. Each board header defines `app_host`, the
// app's machine: the device model and the image's driver, the native stack, the DHCP client
// and the app, with the image's pool sizes. What the world and the scenarios use of it:
//
//   app_host(network&, std::uint64_t seed)
//   static constexpr: nic_group (the /stats group of the device), device_segments (the
//     stack hands the device large frames), brings_up (the stack waits for a bring-up:
//     bring_up(), usb_up and build_stack(network&), as the Pi images do), client_divisor
//     (the world's clients divided by it), idle_polls_per_minute (the board's own wakeups
//     when idle), full_timer_heap_ok (the board survives a full timer heap without a
//     spin), long_run_period, long_run_periods and long_run_clients (`_long`'s shape,
//     smaller under ASan), work_per_frame
//     (passes a frame may cost)
//   own_ex (the app's executor), st, dhcp, a, mac, port, bridge_pool, bridged (frames
//     from the segment), vouch_all (checksum vouching where the device offers it)
//   link_changes(): the link changes the board's link path passed to DHCP and mDNS
//   pool(resource): the pool of that name, or nullptr where the board has none
//   device_step(): the device model's own progress (none where it works inside the
//     driver's register accesses)
//   step(): one pass of the driver (the image's interrupt work) and the board's polled
//     sources, the frames the device sent moved onto the segment; true if anything moved
//   next_deadline(): the earliest the host's polled sources (the stack, a PHY poll) need a
//     pass
//   set_link(up), hold_tx(), release_tx(): what the scenarios do to the device
//   device_clean(): the model saw no broken device rule (printing those it did)
//   gso_pieces(), gso_frames(): large frames the device cut, and the pieces
//   stats_keys: lines the board's /stats must hold
//   run_app(app_host&, stop): the app's tasks
//
// Boards: VTR_WEB_APP_SIM_E1000E or VTR_WEB_APP_SIM_IGB (board_nic.hpp: the Intel driver
// of the image of that name over its register model), VTR_WEB_APP_SIM_GEM (board_gem.hpp:
// the GEM driver and the PHY over the GEM's register model, as kernel.cpp on
// xlnx-zcu102), VTR_WEB_APP_BOARD_RPI_3B or _ZERO_2W (board_rpi.hpp: rpi.cpp's
// composition over the DWC2 register model), otherwise virtio-net (board_nic.hpp).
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

using namespace vtr;
using namespace vtr::time;
using net::testing::addr;

namespace m1_sim {
constexpr duration minutes(std::int64_t v) noexcept { return seconds(v * 60); }
constexpr duration hours(std::int64_t v) noexcept { return seconds(v * 3600); }
constexpr duration days(std::int64_t v) noexcept { return seconds(v * 86400); }

using network = net::testing::basic_sim_network<4096>;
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

// What a scenario can exhaust: the app's pools, the driver's (where the board has them),
// the coroutine frame classes, the device's transmit ring and the app's timer heap.
enum class resource : std::uint8_t {
  conn_pool,
  resp_pool,
  mdns_pool,
  dhcp_pool,
  tx_pool,
  nic_rx_pool, // posted to the device, where the board posts from its own pool
  rx_pool,     // the receive loop's swaps (and on boards without nic_rx_pool, what is posted)
  reasm_pool,
  tso_pool,
  usb_pool, // the USB requests' scratch (the Pi boards)
  frame_pools,
  tx_ring,
  timer_heap
};
constexpr resource pool_resources[] = {
    resource::conn_pool, resource::resp_pool,   resource::mdns_pool, resource::dhcp_pool,
    resource::tx_pool,   resource::nic_rx_pool, resource::rx_pool,   resource::reasm_pool,
    resource::tso_pool,  resource::usb_pool};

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

// Frames the device sent, from `sent` (front first) onto the segment through `bridge`;
// true if any moved.
template <class Queue>
bool pump_frames(Queue& sent, buffer_pool& bridge, sim::packet_port& port) {
  bool moved = false;
  while (!sent.empty()) {
    auto f = std::move(sent.front());
    sent.erase(sent.begin());
    lease l = bridge.try_acquire();
    if (l.empty())
      break;
    std::memcpy(l.append(static_cast<std::uint32_t>(f.size())).data(), f.data(), f.size());
    (void)port.try_transmit(std::move(l));
    moved = true;
  }
  return moved;
}
} // namespace m1_sim

#if defined(VTR_WEB_APP_SIM_GEM)
#include "board_gem.hpp"
#elif defined(VTR_WEB_APP_BOARD_RPI_3B) || defined(VTR_WEB_APP_BOARD_RPI_ZERO_2W)
#include "board_rpi.hpp"
#else
#include "board_nic.hpp"
#endif
