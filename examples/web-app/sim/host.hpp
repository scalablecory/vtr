// The simulated twin's application host (twin.hpp has the whole picture): what every board's
// host shares, and the board the build selects. Each board header defines `app_host`, the
// app's machine: the device model and the image's driver, the native stack, the DHCP client
// and the app, with the image's pool sizes. What the world and the scenarios use of it:
//
//   app_host(network&, std::uint64_t seed)
//   static constexpr: nic_group (the /stats group of the device), device_segments (the
//     stack hands the device large frames), brings_up (the stack waits for a bring-up:
//     bring_up(), brought_up and build_stack(network&), as the Pi images do),
//     client_divisor (the world's clients divided by it), idle_polls_per_minute (the
//     board's own wakeups when idle), long_run_period, long_run_periods and
//     long_run_clients (`_long`'s shape, smaller under ASan), work_per_frame (passes a
//     frame may cost)
//   own_ex (the app's executor), st, dhcp, service (the app), mac, port, bridge_pool,
//     bridged (frames from the segment), vouch_all (checksum vouching where the device offers it)
//   link_changes(): the link changes the board's link path passed to DHCP and mDNS
//   pool(resource): the pool of that name, or nullptr where the board has none
//   pages (host_pages: every pool's slabs, the TCP pools' included), heap (host_heap: the
//     request arenas'), refuse_growth(pool, refuse): one of pool()'s refused slabs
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
// composition over the DWC2 register model), VTR_WEB_APP_SIM_HYPERV (board_hyperv.hpp:
// hyperv.cpp's composition over the simulated VMBus host), otherwise virtio-net
// (board_nic.hpp).
#pragma once

#include "../app.hpp"
#include "../native.hpp"
#include "../report_net.hpp"

#include <vtr/net/testing/sim_network.hpp>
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
#include <initializer_list>
#include <memory>
#include <string>
#include <string_view>
#include <vtr/dhcp/dhcp.hpp>
#include <vtr/net/device.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/sim/memory.hpp>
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

using network = net::testing::sim_network;
using dhcp_client = dhcp::client<net::legacy::udp_socket, exec::executor, notifying_dhcp_host>;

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
// the device's transmit ring, every page of the app host (app_pages: each pool may keep
// what it holds, none may grow) and the request arenas' heap (request_arenas). (Not the
// timer heap: it has no capacity, decision 0093; nor the coroutine frames: they come from
// the default pool, and a refused frame panics, decision 0113 item 9.)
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
  tx_ring,
  app_pages,
  request_arenas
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
// The app host's HTTPS server (the web host's): the test credentials, a DRBG from the seed.
struct server_tls {
  server_tls(std::uint64_t seed, exec::executor& ex) : entropy(seed ^ 0x746c73), clock{&ex} {}
  random::seeded_source entropy;
  virtual_wall_clock clock;
  // The leaf and its intermediate: the clients trust the root alone, so every handshake
  // checks that the server sends the whole chain.
  std::array<std::span<const std::byte>, web_app::compiled_chain_length> chain =
      web_app::compiled_chain();
  web_app::https_server<net::legacy::tcp_listener> server{
      web::tls_credentials(chain, web_app::compiled_key()), random::entropy_ref(entropy),
      tls::clock_ref(clock)};
};
#endif

// The twin's own sends and receives on a segment port (the boards' bridges, the flood's
// raw port). A port's failures throw (decision 0096); these catch them as a service loop
// does (.claude/rules/errors.md, "Coroutines"), so a failed port is counted, not a panic.
struct port_failures {
  std::uint64_t sends = 0;    // frames try_transmit threw for: dropped
  std::uint64_t receives = 0; // receives that threw, each followed by a pause
};
// The pause after a receive that failed, before the next.
inline constexpr vtr::time::duration port_retry = vtr::time::milliseconds(10);

// try_transmit; a thrown failure drops the frame and is counted. True when it was queued.
inline bool send_frame(sim::packet_port& port, lease frame, port_failures& failed) {
  try {
    return port.try_transmit(std::move(frame)).has_value();
  } catch (const vtr::failure&) {
    ++failed.sends;
  }
  return false;
}

// One receive on `port`: its completion, or a thrown failure counted and returned as its
// code with no lease (the port released it).
inline task<io::completion<std::size_t>>
receive_frame(sim::packet_port& port, lease buffer, io::cancel_token stop, port_failures& failed) {
  vtr::errc code{};
  try {
    co_return co_await port.receive(std::move(buffer), stop);
  } catch (const vtr::failure& e) {
    ++failed.receives;
    code = e.code();
  }
  co_return io::completion<std::size_t>{std::unexpected(code), {}};
}

// Whether a receive loop ends on `code`: cancellation and a closed port end it; anything
// else (exhaustion, a failed port) is waited out, port_retry at a time.
constexpr bool ends_receive_loop(vtr::errc code) noexcept {
  return code == vtr::errc::canceled || code == vtr::errc::closed;
}

// Frames the device sent, from `sent` (front first) onto the segment through `bridge`;
// true if any moved (a frame the port refused or failed for is dropped and counted in
// `failed`).
template <class Queue>
bool pump_frames(Queue& sent, buffer_pool& bridge, sim::packet_port& port, port_failures& failed) {
  bool moved = false;
  while (!sent.empty()) {
    auto f = std::move(sent.front());
    sent.erase(sent.begin());
    lease l = bridge.try_acquire();
    if (l.empty())
      break;
    std::memcpy(l.append(static_cast<std::uint32_t>(f.size())).data(), f.data(), f.size());
    (void)send_frame(port, std::move(l), failed);
    moved = true;
  }
  return moved;
}

// The app host's pages (decision 0113 item 11): every pool of a board takes its slabs from
// one sim::faulty_allocator, the host's `pages`, so a scenario refuses the whole host at
// once (its page_limit, then recover()). twin_pages is one pool's view of it, which can
// also refuse that pool alone: a starved pool (sim_world::starve) is refused growth, so it
// stays empty once the twin holds its buffers. One allocator does both because a pool's
// refusal needs to know the pool, which the shared allocator is not told.
using host_pages = sim::faulty_allocator<>;
struct twin_pages {
  host_pages* host = nullptr; // the app host's pages; outlive the pool
  bool refuse = false;        // this pool's slabs refused (sim_world::starve)
  void* allocate(std::size_t bytes, std::size_t align) noexcept {
    return refuse ? nullptr : host->allocate(bytes, align);
  }
  void deallocate(void* run, std::size_t bytes, std::size_t align) noexcept {
    host->deallocate(run, bytes, align);
  }
};
static_assert(alloc::allocator<twin_pages>);
using twin_pool = paged_buffer_pool<twin_pages>;

// The request arenas' heap through a refusing allocator: arena_memory's take and give over
// a host_heap, which must outlive the memory (it gives its spare page back when destroyed).
using host_heap = sim::faulty_allocator<alloc::default_pool>;
inline void* heap_take(void* ctx, std::size_t bytes, std::size_t align) noexcept {
  return static_cast<host_heap*>(ctx)->allocate(bytes, align);
}
inline void heap_give(void* ctx, void* block, std::size_t bytes, std::size_t align) noexcept {
  static_cast<host_heap*>(ctx)->deallocate(block, bytes, align);
}
// Routes `memory`'s heap through `heap`, before any arena over it takes a block.
inline void route_arenas(alloc::arena_memory& memory, host_heap& heap) noexcept {
  memory.take = heap_take;
  memory.give = heap_give;
  memory.ctx = &heap;
}

// Each of `pools` (the board's, as twin_pools) refused growth when it is `p`.
inline void refuse_growth_of(std::initializer_list<twin_pool*> pools, const buffer_pool* p,
                             bool refuse) noexcept {
  for (twin_pool* q : pools)
    if (q == p)
      q->source().refuse = refuse;
}
} // namespace m1_sim

#if defined(VTR_WEB_APP_SIM_GEM)
#include "board_gem.hpp"
#elif defined(VTR_WEB_APP_BOARD_RPI_3B) || defined(VTR_WEB_APP_BOARD_RPI_ZERO_2W)
#include "board_rpi.hpp"
#elif defined(VTR_WEB_APP_SIM_HYPERV)
#include "board_hyperv.hpp"
#else
#include "board_nic.hpp"
#endif
