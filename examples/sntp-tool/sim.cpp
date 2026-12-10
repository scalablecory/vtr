// The simulated twin of sntp-tool (C-I1, C-I2): sntp_app's query and server on two hosts
// running the native stack over the simulator, with fixed seeds: a server 1.5 s ahead, a
// path whose two directions differ, a server clock stepped backwards, and link faults.
#include "sim_network.hpp"
#include "sntp_app.hpp"

#include <cmath>
#include <cstdio>
#include <vector>
#include <vtr/ntp/ntp.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;

namespace {

using network = net::testing::basic_sim_network<256>;

const ntp::leap_table leaps = ntp::leap_table::builtin();
constexpr std::int64_t day = 1796774400; // 2026-12-09 00:00:00 UTC
constexpr std::uint16_t client_port = 40000;

// TAI as a host would read it: the world's time, a base, and a settable skew.
struct sim_clock {
  const sim::world* w;
  ntp::duration skew{};
  ntp::instant tai_now() const {
    return leaps.to_tai({day, 0, false}).value_or(ntp::instant{}) + skew +
           ntp::duration::nanoseconds(w->now().ns);
  }
  ntp::server_status status() const {
    return {.synchronized = true, .stratum = 1, .reference_id = ntp::code("GPS\0")};
  }
};

struct twin {
  explicit twin(std::uint64_t seed, sim::link_config link = {})
      : n(seed, link), server_host(n.add_host(1)), client_host(n.add_host(2)),
        server_clock{&n.w, ntp::duration::ratio(3, 2)}, client_clock{&n.w} {}
  ~twin() {
    stop.request_cancel();
    (void)n.run_until([this] { return n.ex.stats().live_tasks == 0; }, time::seconds(60));
  }
  network n;
  net::testing::sim_host& server_host;
  net::testing::sim_host& client_host;
  sim_clock server_clock, client_clock;
  fixed_buffer_pool<2048, 16> server_pool, client_pool;
  ntp::server_stats sstats;
  io::cancel_source stop;
  const io::ipv4_endpoint server_ep{net::testing::addr(1), ntp::port};
};

// `count` queries `spacing` apart; after query `step_after`, the server's clock steps by
// `step`.
task<void> queries(twin& t, net::udp_socket& s, std::vector<sntp_app::query_result>& out, int count,
                   time::duration spacing, int step_after, ntp::duration step) {
  for (int i = 0; i < count; ++i) {
    sntp_app::query_result r = std::unexpected(ntp::query_error::io);
    // A fresh key per client: the transmit timestamps are the key's sequence, so a client
    // with a reused key would accept a stale (duplicated) reply to an earlier client's
    // first request (seen here: offset -14.5 s, delay 0).
    co_await sntp_app::query(s, t.n.ex, t.client_clock, leaps, t.client_pool,
                             random::key{3, static_cast<std::uint64_t>(i)}, t.server_ep, &r);
    out.push_back(r);
    if (i == step_after)
      t.server_clock.skew = t.server_clock.skew + step;
    if (i + 1 < count)
      (void)co_await t.n.ex.sleep_for(spacing);
  }
}

// Runs the server and the queries; the results in order.
std::vector<sntp_app::query_result> run(twin& t, int count, int step_after = -1,
                                        ntp::duration step = {}) {
  std::vector<sntp_app::query_result> out;
  auto ss = t.server_host.net.udp_bind(ntp::port);
  auto cs = t.client_host.net.udp_bind(client_port);
  REQUIRE(ss.has_value());
  REQUIRE(cs.has_value());
  t.n.ex.spawn(sntp_app::serve(*ss, t.n.ex, t.server_clock, leaps, t.server_pool, random::key{1, 2},
                               t.stop.token(), &t.sstats));
  REQUIRE(t.n.run(queries(t, *cs, out, count, time::seconds(16), step_after, step),
                  time::seconds(3600)));
  t.stop.request_cancel();
  REQUIRE(t.n.run_until([&] { return t.n.ex.stats().live_tasks == 0; }, time::seconds(60)));
  return out;
}

double seconds(ntp::duration d) { return d.seconds_double(); }

} // namespace

// The first query waits for ARP before its request leaves (20 us each way for the
// exchange), so its outbound path is 40 us longer: offset +20 us, delay 80 us. The second
// finds the address cached and measures exactly.
TEST_CASE("sntp-sim: the client measures a server 1.5 s ahead over the native stack") {
  twin t(1); // 20 us each way
  const auto r = run(t, 2);
  REQUIRE(r.size() == 2u);
  REQUIRE(r[0].has_value());
  REQUIRE(r[1].has_value());
  std::printf("offset %.9f / %.9f delay %.9f / %.9f\n", seconds(r[0]->offset),
              seconds(r[1]->offset), seconds(r[0]->delay), seconds(r[1]->delay));
  CHECK(std::fabs(seconds(r[0]->offset) - 1.50002) < 1e-6);
  CHECK(std::fabs(seconds(r[0]->delay) - 80e-6) < 1e-6);
  CHECK(std::fabs(seconds(r[1]->offset) - 1.5) < 1e-6);
  CHECK(std::fabs(seconds(r[1]->delay) - 40e-6) < 1e-6);
  CHECK_EQ(r[1]->stratum, 1);
  CHECK_EQ(t.sstats.replies, 2u);
}

// The offset is wrong by half the asymmetry, the one error NTP cannot see (RFC 5905 8).
TEST_CASE("sntp-sim: a path 10 ms slower from the server shifts the offset by 5 ms") {
  twin t(2);
  t.server_host.port.set_egress_delay(time::milliseconds(10));
  const auto r = run(t, 2);
  REQUIRE(r[1].has_value());
  std::printf("offset %.9f delay %.9f\n", seconds(r[1]->offset), seconds(r[1]->delay));
  CHECK(std::fabs(seconds(r[1]->offset) - (1.5 - 0.005)) < 1e-6);
  CHECK(std::fabs(seconds(r[1]->delay) - (40e-6 + 0.010)) < 1e-6);
}

// The server's clock steps back 60 s between two queries 16 s apart: the second still
// gets an answer with the new offset. The rate table's times are then 44 s in the
// server's future; without its step-back reset the client would be taken for a flood
// and kissed (M3 review M3N-9).
TEST_CASE("sntp-sim: a server stepping backwards keeps answering with its new time") {
  twin t(3);
  const auto r = run(t, 3, 0, ntp::duration::seconds(-60));
  REQUIRE(r.size() == 3u);
  for (const auto& q : r)
    REQUIRE(q.has_value());
  CHECK(std::fabs(seconds(r[0]->offset) - 1.50002) < 1e-6); // the first waited for ARP
  CHECK(std::fabs(seconds(r[1]->offset) + 58.5) < 1e-6);
  CHECK(std::fabs(seconds(r[2]->offset) + 58.5) < 1e-6);
  CHECK_EQ(t.sstats.replies, 3u);
  CHECK_EQ(t.sstats.limited, 0u);
}

// Loss, duplication and jitter, fixed seeds: the queries that succeed are within half
// their delay of the truth, and most succeed.
TEST_CASE("sntp-sim: under link faults every answer is within half its delay") {
  for (std::uint64_t seed = 1; seed <= 5; ++seed) {
    sim::link_config link;
    link.loss = 0.2;
    link.duplicate = 0.05;
    link.jitter = time::microseconds(500);
    twin t(100 + seed, link);
    const auto r = run(t, 20);
    int ok = 0;
    for (const auto& q : r) {
      if (!q) {
        CHECK(q.error() == ntp::query_error::timeout);
        continue;
      }
      ++ok;
      if (std::fabs(seconds(q->offset) - 1.5) > seconds(q->delay) / 2 + 1e-9)
        std::printf("  seed %llu: offset %.9f delay %.9f\n", static_cast<unsigned long long>(seed),
                    seconds(q->offset), seconds(q->delay));
      CHECK(std::fabs(seconds(q->offset) - 1.5) <= seconds(q->delay) / 2 + 1e-9);
    }
    std::printf("seed %llu: %d of 20 answered\n", static_cast<unsigned long long>(seed), ok);
    CHECK(ok >= 12);
  }
}
