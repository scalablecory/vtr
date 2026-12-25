// An office for the examples that need no real network: hosts on a simulated Ethernet, where an
// hour takes a moment and the true time is known. Host 10.0.0.N is `office::add_host(N)`.
#pragma once

#include <vtr/net/host_adapters.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/net/testing/sim_network.hpp>
#include <vtr/ntp/server.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>

using office = vtr::net::testing::sim_network;

inline const vtr::ntp::leap_table leaps = vtr::ntp::leap_table::builtin();

// The simulation's clock, as TAI: a fixed midnight, plus the simulated seconds; `error`
// ahead of that at the start and `rate` faster (30e-6: 30 parts per million).
struct office_clock {
  const vtr::exec::executor* loop;
  vtr::ntp::duration error{};
  double rate = 0.0;
  vtr::ntp::instant tai_now() const {
    const auto midnight =
        *leaps.to_tai({vtr::timebase::days_from_civil(2026, 12, 24) * 86400, 0, false});
    const std::int64_t elapsed_ns = loop->now().ns;
    const auto gained = static_cast<std::int64_t>(rate * static_cast<double>(elapsed_ns));
    return midnight + error + vtr::ntp::duration::nanoseconds(elapsed_ns + gained);
  }
  // What a server on this clock says of it: synchronized to a GPS receiver.
  vtr::ntp::server_status status() const {
    return {.synchronized = true, .stratum = 1, .reference_id = vtr::ntp::code("GPS\0")};
  }
};

// A time server on host 10.0.0.`host`, `error` off the true time, until `stop`; what it did goes
// to `stats`.
inline vtr::task<void> time_server(office& net, std::uint8_t host, vtr::ntp::duration error,
                                   vtr::ntp::server_stats& stats, vtr::io::cancel_token stop) {
  auto socket = vtr::net::legacy::udp_bind(net.add_host(host).net, vtr::ntp::port);
  if (!socket)
    co_return;
  office_clock clock{&net.ex, error};
  vtr::paged_buffer_pool<> buffers{2048};
  // A test may take any seed; a real server takes it from vtr::random::make_key. The server
  // keeps a pointer to the config, so it is a variable, not a temporary.
  const vtr::ntp::server_config config{.seed = vtr::random::key{host, 7}};
  vtr::ntp::server server(*socket, net.ex, clock, leaps, buffers, config, stats);
  co_await server.run(stop);
}
