// The sntp-tool composition, generic over the socket, timers and clock: the io_uring tool
// (sntp_tool.cpp) and its simulated twin on the native stack (sim.cpp) run this code.
#pragma once

#include <expected>
#include <vtr/coro/task.hpp>
#include <vtr/dns/resolver.hpp>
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

// What poll_named saw.
struct named_outcome {
  unsigned samples = 0;
  vtr::ntp::sample last{};
  vtr::ntp::query_error ended = vtr::ntp::query_error::canceled;
  vtr::ntp::client_stats stats{};
  vtr::dns::resolver_stats dns{};
};

// Polls the NTP server named `host` (`ntp_port`) until `samples` samples or `stop`: the
// name resolved by a dns::resolver asking `dns_server` on sockets from `sockets` (each
// query its own), and again when its TTL ends (ntp::client::run_named, RFC 4330 10.6).
template <class Sockets, class Socket, class Timers, class Clock>
vtr::task<void>
poll_named(Sockets& sockets, Socket& s, Timers& t, Clock& clock, const vtr::ntp::leap_table& leaps,
           vtr::buffer_pool& pool, vtr::random::key ntp_seed, vtr::random::key dns_seed,
           vtr::io::ipv4_endpoint dns_server, const char* host, std::uint16_t ntp_port,
           unsigned samples, vtr::io::cancel_token stop, named_outcome* out) {
  using resolver_type = vtr::dns::resolver<Sockets, Timers, 1>;
  resolver_type r(sockets, t, pool, vtr::dns::config{.seed = dns_seed});
  const vtr::io::ipv4_endpoint servers[] = {dns_server};
  r.set_servers(servers);
  vtr::dns::named_endpoint<resolver_type> named(r, host, ntp_port);
  const vtr::ntp::client_config cfg{.seed = ntp_seed,
                                    .timeout = vtr::time::seconds(2),
                                    .poll_interval = vtr::ntp::min_poll_interval};
  vtr::ntp::client<Socket, Timers, Clock> c(s, t, clock, leaps, pool, cfg, out->stats);
  vtr::io::linked_cancel_source enough(stop);
  struct context {
    named_outcome* out;
    unsigned want;
    vtr::io::cancel_source* enough;
  } ctx{out, samples, &enough.source()};
  out->ended = co_await c.run_named(
      named,
      [](void* p, const vtr::ntp::sample& smp) noexcept {
        auto* x = static_cast<context*>(p);
        x->out->last = smp;
        if (++x->out->samples >= x->want)
          x->enough->request_cancel();
      },
      &ctx, enough.token());
  out->dns = r.stats();
}

// Answers on `s` until `stop`; counts into *stats. `Interleaved`: answers interleaved
// requests in interleaved mode too (RFC 9769).
template <class Socket, class Timers, class Clock, bool Interleaved = false>
vtr::task<void> serve(Socket& s, Timers& t, Clock& clock, const vtr::ntp::leap_table& leaps,
                      vtr::buffer_pool& pool, vtr::random::key seed, vtr::io::cancel_token stop,
                      vtr::ntp::server_stats* stats) {
  const vtr::ntp::server_config cfg{.seed = seed};
  vtr::ntp::server<Socket, Timers, Clock, 64, vtr::alloc::default_pool, Interleaved> srv(
      s, t, clock, leaps, pool, cfg, *stats);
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
  case query_error::invalid_config:
    return "invalid configuration";
  }
  return "?";
}

} // namespace sntp_app
