// The sntp-tool composition, generic over the socket, timers and clock: the io_uring tool
// (sntp_tool.cpp) and its simulated twin on the native stack (sim.cpp) run this code.
#pragma once

#include <expected>
#include <vtr/coro/task.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/ntp/ntp.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/random/siphash.hpp>

namespace sntp_app {

using query_result = std::expected<vtr::ntp::sample, vtr::ntp::query_error>;

// One query of `server`; the result goes to *out.
template <class Socket, class Timers, class Clock>
vtr::task<void> query(Socket& s, Timers& t, Clock& clock, const vtr::ntp::leap_table& leaps,
                      vtr::buffer_pool& pool, vtr::random::key seed, vtr::io::ipv4_endpoint server,
                      query_result* out) {
  const vtr::ntp::client_config cfg{.seed = seed, .timeout = vtr::time::seconds(2)};
  vtr::ntp::client_stats stats;
  vtr::ntp::client<Socket, Timers, Clock> c(s, t, clock, leaps, pool, cfg, stats);
  *out = co_await c.query(server);
}

// Answers on `s` until `stop`; counts into *stats.
template <class Socket, class Timers, class Clock>
vtr::task<void> serve(Socket& s, Timers& t, Clock& clock, const vtr::ntp::leap_table& leaps,
                      vtr::buffer_pool& pool, vtr::random::key seed, vtr::io::cancel_token stop,
                      vtr::ntp::server_stats* stats) {
  const vtr::ntp::server_config cfg{.seed = seed};
  vtr::ntp::server<Socket, Timers, Clock> srv(s, t, clock, leaps, pool, cfg, *stats);
  co_await srv.run(stop);
}

inline const char* why(vtr::ntp::query_error e) {
  using vtr::ntp::query_error;
  switch (e) {
  case query_error::timeout:
    return "timeout";
  case query_error::kiss_rate:
    return "kiss RATE";
  case query_error::kiss_deny:
    return "kiss DENY";
  case query_error::kiss_restrict:
    return "kiss RSTR";
  case query_error::kiss_other:
    return "kiss (other)";
  case query_error::unsynchronized:
    return "server unsynchronized";
  case query_error::no_time:
    return "local clock before 1972";
  case query_error::no_buffer:
    return "no buffer";
  case query_error::io:
    return "socket error";
  case query_error::canceled:
    return "canceled";
  case query_error::no_timer:
    return "no timer";
  }
  return "?";
}

} // namespace sntp_app
