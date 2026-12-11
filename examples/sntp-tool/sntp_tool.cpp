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
//
// The local clock is the system's UTC clock (timespec_get), taken to TAI with the built-in
// leap table. The server says stratum 2 and synchronized: it is a test tool, not a time
// source (it does not know whether the system clock is synchronized). The query and the
// server are sntp_app.hpp's, which the simulated twin (sim.cpp) runs on the native stack.
#include "sntp_app.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/scope.hpp>
#include <vtr/ntp/ntp.hpp>
#include <vtr/random/getrandom.hpp>
#include <vtr/uring/net.hpp>

using namespace vtr;

namespace {
const ntp::leap_table leaps = ntp::leap_table::builtin();
fixed_buffer_pool<2048, 16> pool;

struct system_clock {
  ntp::instant tai_now() const {
    std::timespec ts{};
    std::timespec_get(&ts, TIME_UTC);
    const timebase::utc_time u{static_cast<std::int64_t>(ts.tv_sec), 0, false};
    return leaps.to_tai(u).value_or(ntp::instant{}) + ntp::duration::nanoseconds(ts.tv_nsec);
  }
  ntp::server_status status() const {
    return {.synchronized = true, .stratum = 2, .reference_id = ntp::code("LOCL")};
  }
};

random::key fresh_key() {
  random::getrandom_source src;
  std::uint64_t k[2]{};
  if (!src.fill(std::as_writable_bytes(std::span(k))))
    std::abort();
  return {k[0], k[1]};
}

task<void> query(uring::ring& ring, exec::executor& ex, io::ipv4_endpoint server, int* result) {
  auto s = uring::udp_socket::bind(ring, {io::ipv4_address::any(), 0});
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
// by the DNS resolver over kernel sockets (`uring::udp_socket_source`).
task<void> poll_name(uring::ring& ring, exec::executor& ex, const char* host,
                     io::ipv4_endpoint dns_server, std::uint16_t ntp_port, unsigned samples,
                     int* result) {
  auto s = uring::udp_socket::bind(ring, {io::ipv4_address::any(), 0});
  if (!s) {
    *result = 2;
    co_return;
  }
  uring::udp_socket_source sockets{&ring};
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
  uring::sized_ring<> ring;
  if (!ring.init())
    return 2;
  uring::monotonic_clock mono;
  exec::fixed_executor<16> ex{time::clock_ref(mono)};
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
  if ((argc == 4 || argc == 5) && std::strcmp(argv[1], "serve") == 0) {
    const auto port = static_cast<std::uint16_t>(std::atoi(argv[2]));
    io::ipv4_address addr = io::ipv4_address::any(); // or one address (beside an ntpd)
    if (argc == 5 && !parse_ipv4(argv[4], &addr))
      return 2;
    auto s = uring::udp_socket::bind(ring, {addr, port});
    if (!s)
      return 2;
    system_clock clock;
    ntp::server_stats stats;
    io::cancel_source stop;
    ex.spawn(stop_after(ex, stop, time::seconds(std::atoi(argv[3]))));
    std::printf("ready\n");
    std::fflush(stdout);
    exec::run(ex, sntp_app::serve(*s, ex, clock, leaps, pool, fresh_key(), stop.token(), &stats),
              ring);
    exec::drain(ex, ring);
    std::printf("requests %llu replies %llu kisses %llu dropped %llu\n",
                static_cast<unsigned long long>(stats.requests),
                static_cast<unsigned long long>(stats.replies),
                static_cast<unsigned long long>(stats.kisses),
                static_cast<unsigned long long>(stats.dropped));
    return 0;
  }
  std::fprintf(stderr,
               "usage: %s query ADDRESS [PORT] | serve PORT SECONDS [ADDRESS] | "
               "poll-name HOST DNS_ADDRESS DNS_PORT NTP_PORT SAMPLES\n",
               argv[0]);
  return 2;
}
