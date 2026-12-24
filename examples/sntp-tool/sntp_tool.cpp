// SNTP client and server on io_uring UDP sockets (ntp::client, ntp::server).
//
//   sntp_tool query ADDRESS [PORT]     one query; prints "offset S delay S stratum N" (exit 0)
//                                      or the reason it failed (exit 1)
//   sntp_tool serve PORT SECONDS       answers on 0.0.0.0:PORT for SECONDS; prints "ready" when
//                                      bound and the counters at the end
//   sntp_tool poll-name HOST DNS DNS_PORT NTP_PORT SAMPLES
//                                      polls the server named HOST (resolved by the DNS server
//                                      at DNS:DNS_PORT, again when the TTL ends) until SAMPLES
//                                      samples (exit 0), at most 90 s (exit 1)
//   serve PORT SECONDS [ADDRESS] [skew=S] [ppm=P] [xleave]
//                                      as serve, with a clock S seconds ahead and P ppm fast
//                                      (a time to discover), in interleaved mode too
//   sync SECONDS MINPOLL MAXPOLL [xleave] ADDRESS:PORT...
//                                      the full NTP client (ntp::full_client) disciplining a
//                                      software clock over the system's for SECONDS; prints
//                                      each sample (sync_trace.hpp), each adjustment and the
//                                      final state
//
// The local clock is the system's UTC clock (timespec_get), taken to TAI with the built-in
// leap table. The server says stratum 2 and synchronized: it is a test tool, not a time
// source (it does not know whether the system clock is synchronized). The query and the
// server are sntp_app.hpp's, which the simulated twin (sim.cpp) runs on the native stack.
#include "sntp_app.hpp"
#include "sync_trace.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/scope.hpp>
#include <vtr/ntp/full_client.hpp>
#include <vtr/ntp/ntp.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/random/getrandom.hpp>
#include <vtr/uring/legacy.hpp>
#include <vtr/uring/net.hpp>

using namespace vtr;

namespace {
const ntp::leap_table leaps = ntp::leap_table::builtin();
paged_buffer_pool<> pool{2048}; // from the system pages as used (decision 0113 item 7)

random::key fresh_key();
task<void> stop_after(exec::executor& ex, io::cancel_source& stop, time::duration d);

ntp::instant system_tai() {
  std::timespec ts{};
  std::timespec_get(&ts, TIME_UTC);
  const timebase::utc_time u{static_cast<std::int64_t>(ts.tv_sec), 0, false};
  return leaps.to_tai(u).value_or(ntp::instant{}) + ntp::duration::nanoseconds(ts.tv_nsec);
}

// The system clock, or (serve with skew= and ppm=) a synthetic one that is `skew` seconds
// ahead of it and runs `ppm` fast from the start: a server whose time a client must
// discover, for the comparison with chrony.
struct system_clock {
  double skew = 0.0, rate = 0.0;
  ntp::instant start = system_tai();
  ntp::instant tai_now() const {
    const ntp::instant t = system_tai();
    if (skew == 0.0 && rate == 0.0)
      return t;
    return t + ntp::from_seconds(skew + rate * ntp::to_seconds(t - start));
  }
  ntp::server_status status() const {
    return {.synchronized = true, .stratum = 2, .reference_id = ntp::code("LOCL")};
  }
};

constexpr std::size_t sync_servers = 8; // at most
using sync_recorder = sync_trace::recorder<io::ipv4_endpoint, sync_servers>;

// The full client's clock: the system clock steered in software (the system clock is
// never touched).
struct steered_system_clock {
  sync_recorder* trace;
  ntp::steered_clock steer{system_tai()};
  ntp::instant tai_now() const {
    const ntp::instant raw = system_tai();
    const ntp::instant steered = steer.at(raw);
    trace->clock_read(raw, steered);
    return steered;
  }
};
struct sync_log {
  steered_system_clock* clock;
  ntp::instant start;
  const ntp::clock_discipline* discipline = nullptr;
};
// `frequency` is the discipline's estimate of the correction the clock needs (without
// the part steering out the time error), `correction` what it applies now.
void on_adjust(void* ctx, const ntp::adjustment& a) noexcept {
  auto* log = static_cast<sync_log*>(ctx);
  const ntp::instant raw = system_tai();
  log->clock->steer.apply(a, raw);
  log->clock->trace->applied(raw);
  std::printf("adjust t %.3f offset %.9f frequency %.9e correction %.9e%s\n",
              ntp::to_seconds(raw - log->start), ntp::to_seconds(log->clock->steer.at(raw) - raw),
              log->discipline->frequency_estimate(), a.frequency,
              a.what == ntp::adjustment::kind::stepped ? " stepped" : "");
  std::fflush(stdout);
}

// Runs the full client against `servers` for `seconds`, printing every sample
// (sync_trace.hpp), every adjustment and the final state.
template <bool Interleaved>
task<void> sync(uring::ring& ring, exec::executor& ex, std::span<const io::ipv4_endpoint> servers,
                int seconds, int min_poll, int max_poll, int* result) {
  auto s = uring::legacy::bind(ring, {io::ipv4_address::any(), 0});
  if (!s) {
    *result = 2;
    co_return;
  }
  sync_recorder trace(servers, Interleaved);
  using traced_socket = sync_trace::socket<uring::legacy::udp_socket, sync_recorder>;
  traced_socket traced(*s, trace);
  steered_system_clock clock{&trace};
  ntp::engine_config cfg{.seed = fresh_key()};
  cfg.min_poll = min_poll;
  cfg.max_poll = max_poll;
  ntp::full_client_stats stats;
  using client = ntp::full_client<traced_socket, exec::executor, steered_system_clock, sync_servers,
                                  alloc::default_pool, Interleaved>;
  client c(traced, ex, clock, leaps, pool, cfg, stats);
  struct reporter {
    sync_recorder* trace;
    const client* polled;
  } report{&trace, &c};
  traced.on_dealt_with(
      [](const void* ctx) {
        const auto& r = *static_cast<const reporter*>(ctx);
        r.trace->report(r.polled->state(), leaps);
      },
      &report);
  for (const auto& ep : servers)
    if (!c.add_server(ep)) {
      *result = 2;
      co_return;
    }
  io::cancel_source stop;
  ex.spawn(stop_after(ex, stop, time::seconds(seconds)));
  sync_log log{&clock, system_tai(), &c.state().discipline()};
  co_await c.run(&on_adjust, &log, stop.token());
  const auto& e = c.state();
  std::uint64_t interleaved = 0;
  for (std::size_t i = 0; i < servers.size(); ++i)
    interleaved += e.stats(i).interleaved;
  const ntp::instant raw = system_tai();
  std::printf("final offset %.9f frequency %.9e updates %llu steps %llu peer %d stratum %u "
              "sent %llu received %llu interleaved %llu\n",
              ntp::to_seconds(clock.steer.at(raw) - raw), e.discipline().frequency_estimate(),
              static_cast<unsigned long long>(e.stats().clock_updates),
              static_cast<unsigned long long>(e.stats().steps),
              e.has_system_peer() ? static_cast<int>(e.system_peer()) : -1,
              static_cast<unsigned>(c.status().stratum),
              static_cast<unsigned long long>(stats.sent),
              static_cast<unsigned long long>(stats.received),
              static_cast<unsigned long long>(interleaved));
  *result = e.stats().clock_updates > 0 ? 0 : 1;
}

random::key fresh_key() {
  random::getrandom_source src;
  std::uint64_t k[2]{};
  if (!src.fill(std::as_writable_bytes(std::span(k))))
    std::abort();
  return {k[0], k[1]};
}

task<void> query(uring::ring& ring, exec::executor& ex, io::ipv4_endpoint server, int* result) {
  auto s = uring::legacy::bind(ring, {io::ipv4_address::any(), 0});
  if (!s) {
    *result = 2;
    co_return;
  }
  system_clock clock;
  sntp_app::query_result r = std::unexpected(ntp::query_error::io);
  co_await sntp_app::query(*s, ex, clock, leaps, pool, fresh_key(), server, &r);
  if (!r) {
    std::printf("failed: %s\n", sntp_app::why(r.error()));
    *result = 1;
    co_return;
  }
  std::printf("offset %.9f delay %.9f stratum %u leap %u\n", r->offset.seconds_double(),
              r->delay.seconds_double(), static_cast<unsigned>(r->stratum),
              static_cast<unsigned>(r->leap));
  *result = 0;
}

task<void> stop_after(exec::executor& ex, io::cancel_source& stop, time::duration d) {
  (void)co_await ex.sleep_for(d, stop.token());
  stop.request_cancel();
}

// Polls the server named `host` until `samples` samples, at most `limit`; the name resolved
// by the DNS resolver over kernel sockets (`uring::legacy::udp_socket_source`).
task<void> poll_name(uring::ring& ring, exec::executor& ex, const char* host,
                     io::ipv4_endpoint dns_server, std::uint16_t ntp_port, unsigned samples,
                     int* result) {
  auto s = uring::legacy::bind(ring, {io::ipv4_address::any(), 0});
  if (!s) {
    *result = 2;
    co_return;
  }
  uring::legacy::udp_socket_source sockets{uring::udp_socket_source{&ring}};
  system_clock clock;
  io::cancel_source stop;
  ex.spawn(stop_after(ex, stop, time::seconds(90)));
  sntp_app::named_outcome out;
  co_await sntp_app::poll_named(sockets, *s, ex, clock, leaps, pool, fresh_key(), fresh_key(),
                                dns_server, host, ntp_port, samples, stop.token(), &out);
  stop.request_cancel(); // ends stop_after
  std::printf("samples %u offset %.9f delay %.9f stratum %u lookups %llu lookup_failures %llu "
              "dns_queries %llu dns_answers %llu\n",
              out.samples, out.last.offset.seconds_double(), out.last.delay.seconds_double(),
              static_cast<unsigned>(out.last.stratum),
              static_cast<unsigned long long>(out.stats.lookups),
              static_cast<unsigned long long>(out.stats.lookup_failures),
              static_cast<unsigned long long>(out.dns.queries),
              static_cast<unsigned long long>(out.dns.answers));
  *result = out.samples >= samples ? 0 : 1;
}

bool parse_ipv4(const char* text, io::ipv4_address* out) {
  unsigned a = 0, b = 0, c = 0, d = 0;
  char tail = 0;
  if (std::sscanf(text, "%u.%u.%u.%u%c", &a, &b, &c, &d, &tail) != 4 || a > 255 || b > 255 ||
      c > 255 || d > 255)
    return false;
  *out = io::ipv4_address::from_octets(static_cast<std::uint8_t>(a), static_cast<std::uint8_t>(b),
                                       static_cast<std::uint8_t>(c), static_cast<std::uint8_t>(d));
  return true;
}
} // namespace

int main(int argc, char** argv) {
  uring::ring ring;
  if (!ring.init())
    return 2;
  uring::monotonic_clock mono;
  exec::executor ex{time::clock_ref(mono)};
  if (argc >= 3 && std::strcmp(argv[1], "query") == 0) {
    io::ipv4_address addr;
    if (!parse_ipv4(argv[2], &addr))
      return 2;
    const auto port = static_cast<std::uint16_t>(argc > 3 ? std::atoi(argv[3]) : ntp::port);
    int result = 1;
    exec::run(ex, query(ring, ex, {addr, port}, &result), ring);
    exec::drain(ex, ring);
    return result;
  }
  if (argc == 7 && std::strcmp(argv[1], "poll-name") == 0) {
    io::ipv4_address dns;
    if (!parse_ipv4(argv[3], &dns))
      return 2;
    const auto dns_port = static_cast<std::uint16_t>(std::atoi(argv[4]));
    const auto ntp_port = static_cast<std::uint16_t>(std::atoi(argv[5]));
    const auto samples = static_cast<unsigned>(std::atoi(argv[6]));
    int result = 1;
    exec::run(ex, poll_name(ring, ex, argv[2], {dns, dns_port}, ntp_port, samples, &result), ring);
    exec::drain(ex, ring);
    return result;
  }
  if (argc >= 4 && std::strcmp(argv[1], "serve") == 0) {
    const auto port = static_cast<std::uint16_t>(std::atoi(argv[2]));
    io::ipv4_address addr = io::ipv4_address::any(); // or one address (beside an ntpd)
    system_clock clock;
    bool xleave = false;
    for (int k = 4; k < argc; ++k) {
      if (std::strncmp(argv[k], "skew=", 5) == 0)
        clock.skew = std::atof(argv[k] + 5);
      else if (std::strncmp(argv[k], "ppm=", 4) == 0)
        clock.rate = std::atof(argv[k] + 4) * 1e-6;
      else if (std::strcmp(argv[k], "xleave") == 0)
        xleave = true;
      else if (!parse_ipv4(argv[k], &addr))
        return 2;
    }
    auto s = uring::legacy::bind(ring, {addr, port});
    if (!s)
      return 2;
    ntp::server_stats stats;
    io::cancel_source stop;
    ex.spawn(stop_after(ex, stop, time::seconds(std::atoi(argv[3]))));
    std::printf("ready\n");
    std::fflush(stdout);
    if (xleave)
      exec::run(ex,
                sntp_app::serve<uring::legacy::udp_socket, exec::executor, system_clock, true>(
                    *s, ex, clock, leaps, pool, fresh_key(), stop.token(), &stats),
                ring);
    else
      exec::run(ex, sntp_app::serve(*s, ex, clock, leaps, pool, fresh_key(), stop.token(), &stats),
                ring);
    exec::drain(ex, ring);
    std::printf("requests %llu replies %llu kisses %llu dropped %llu interleaved %llu\n",
                static_cast<unsigned long long>(stats.requests),
                static_cast<unsigned long long>(stats.replies),
                static_cast<unsigned long long>(stats.kisses),
                static_cast<unsigned long long>(stats.dropped),
                static_cast<unsigned long long>(stats.interleaved));
    return 0;
  }
  if (argc >= 6 && std::strcmp(argv[1], "sync") == 0) {
    const int seconds = std::atoi(argv[2]), min_poll = std::atoi(argv[3]),
              max_poll = std::atoi(argv[4]);
    bool xleave = false;
    io::ipv4_endpoint servers[8];
    std::size_t n = 0;
    for (int k = 5; k < argc; ++k) {
      if (std::strcmp(argv[k], "xleave") == 0) {
        xleave = true;
        continue;
      }
      char host[32]{};
      unsigned p = 0;
      if (n == 8 || std::sscanf(argv[k], "%31[0-9.]:%u", host, &p) != 2 || p > 65535)
        return 2;
      io::ipv4_address a;
      if (!parse_ipv4(host, &a))
        return 2;
      servers[n++] = {a, static_cast<std::uint16_t>(p)};
    }
    int result = 1;
    const std::span<const io::ipv4_endpoint> list(servers, n);
    if (xleave)
      exec::run(ex, sync<true>(ring, ex, list, seconds, min_poll, max_poll, &result), ring);
    else
      exec::run(ex, sync<false>(ring, ex, list, seconds, min_poll, max_poll, &result), ring);
    exec::drain(ex, ring);
    return result;
  }
  std::fprintf(stderr,
               "usage: %s query ADDRESS [PORT] | serve PORT SECONDS [ADDRESS] [skew=S] [ppm=P] "
               "[xleave] | poll-name HOST DNS_ADDRESS DNS_PORT NTP_PORT SAMPLES | "
               "sync SECONDS MINPOLL MAXPOLL [xleave] ADDRESS:PORT...\n",
               argv[0]);
  return 2;
}
