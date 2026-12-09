// The per-request work of an SNTP server (decode, rate table, two timestamp conversions,
// encode) and of a client judging a reply (two conversions back, exact offset and delay).
#include <array>
#include <vtr/bench/bench.hpp>
#include <vtr/ntp/ntp.hpp>

using namespace vtr;

namespace {
struct bench_clock {
  ntp::instant now;
  ntp::instant tai_now() const { return now; }
  ntp::server_status status() const { return {.synchronized = true, .stratum = 1}; }
};
const ntp::leap_table leaps = ntp::leap_table::builtin();
const ntp::instant base = *leaps.to_tai({timebase::days_from_civil(2026, 12, 9) * 86400, 0, false});
} // namespace

BENCHMARK("ntp: server answers a request (1024 clients, under their limits)", n) {
  bench_clock clock{base};
  const ntp::server_config cfg{.seed = random::key{1, 2}, .min_interval = time::milliseconds(1)};
  ntp::server_stats stats;
  ntp::responder<io::ipv4_endpoint, bench_clock, 1024> r(clock, leaps, cfg, stats);
  ntp::packet q;
  q.mode = 3;
  q.transmit = {1, 2};
  std::array<std::byte, ntp::packet_size> in{}, out{};
  ntp::encode(q, in);
  for (std::uint64_t i = 0; i < n; ++i) {
    clock.now = base + ntp::duration::nanoseconds(static_cast<std::int64_t>(i) * 1000);
    const io::ipv4_endpoint from{
        io::ipv4_address{static_cast<std::uint32_t>(0x0a000000 + (i & 1023))}, 40000};
    auto len = r.respond(in, from, clock.now, clock.now, out);
    bench::do_not_optimize(len);
    bench::do_not_optimize(out);
  }
}

BENCHMARK("ntp: client judges a reply (offset and delay)", n) {
  ntp::packet r;
  r.mode = 4;
  r.stratum = 2;
  r.origin = {7, 8};
  r.receive = *ntp::to_timestamp(base + ntp::duration::ratio(3, 2), leaps);
  r.transmit =
      *ntp::to_timestamp(base + ntp::duration::ratio(3, 2) + ntp::duration::ratio(1, 1000), leaps);
  const ntp::instant t4 = base + ntp::duration::ratio(1, 50);
  for (std::uint64_t i = 0; i < n; ++i) {
    auto v = ntp::judge_reply(r, {7, 8}, base, t4, leaps);
    bench::do_not_optimize(v);
  }
}

VTR_BENCH_MAIN
