// The simulated twin of sntp-tool (C-I1, C-I2): sntp_app's query and server on two hosts
// running the native stack over the simulator, with fixed seeds: a server 1.5 s ahead, a
// path whose two directions differ, a server clock stepped backwards, and link faults.
#include "sim_network.hpp"
#include "sntp_app.hpp"

#include <cmath>
#include <cstdio>
#include <vector>
#include <vtr/net/host_adapters.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/ntp/ntp.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;

namespace {

using network = net::testing::sim_network;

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
task<void> queries(twin& t, net::legacy::udp_socket& s, std::vector<sntp_app::query_result>& out,
                   int count, time::duration spacing, int step_after, ntp::duration step) {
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
  auto ss = net::legacy::udp_bind(t.server_host.net, ntp::port);
  auto cs = net::legacy::udp_bind(t.client_host.net, client_port);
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

// --- by name (review P9R-13): the resolver in the composition ---------------------------------

// A DNS server: A queries for `name` get `address` with `ttl`, anything else NXDOMAIN.
struct dns_script {
  const char* name;
  io::ipv4_address address;
  std::uint32_t ttl;
  unsigned queries = 0;
};
task<void> dns_server(net::stack& st, dns_script& sc, io::cancel_token stop) {
  auto sock = net::legacy::udp_bind(st, dns::server_port);
  VTR_ASSERT(sock.has_value());
  fixed_buffer_pool<2048, 4> pool;
  dns::name want;
  VTR_ASSERT(want.assign(sc.name));
  while (!stop.requested()) {
    auto c = co_await sock->receive_from(pool.try_acquire(), stop);
    if (!c.status)
      break;
    dns::reader r(c.buffer.bytes());
    const auto h = r.read_header();
    dns::reader::question q;
    if (!h || !r.read_question(q))
      continue;
    ++sc.queries;
    const bool hit = equal(q.qname, want) && q.type == dns::type_a;
    auto l = pool.try_acquire();
    dns::writer w(l.spare());
    w.write_header(
        {h->id,
         static_cast<std::uint16_t>(dns::flag_qr | dns::flag_rd | dns::flag_ra | (hit ? 0 : 3)), 1,
         static_cast<std::uint16_t>(hit ? 1 : 0), 0, 0});
    w.write_question(q.qname, q.type, dns::class_in);
    if (hit) {
      std::byte a[4];
      store_be32(a, sc.address.value);
      w.write_record(q.qname, dns::type_a, dns::class_in, sc.ttl, a);
    }
    l.commit(static_cast<std::uint32_t>(w.size()));
    (void)co_await sock->send_to(std::move(l), c.status->source);
  }
}

// Host 3 serves DNS, host 4 a second NTP server 2.5 s ahead; the client polls "time.test"
// until `samples` samples.
sntp_app::named_outcome run_named(twin& t, dns_script& sc, unsigned samples) {
  auto& dns_host = t.n.add_host(3);
  auto& second = t.n.add_host(4);
  auto ss = net::legacy::udp_bind(t.server_host.net, ntp::port);
  auto s4 = net::legacy::udp_bind(second.net, ntp::port);
  auto cs = net::legacy::udp_bind(t.client_host.net, client_port);
  REQUIRE(ss.has_value());
  REQUIRE(s4.has_value());
  REQUIRE(cs.has_value());
  sim_clock c4{&t.n.w, ntp::duration::ratio(5, 2)};
  fixed_buffer_pool<2048, 16> pool4;
  ntp::server_stats stats4;
  t.n.ex.spawn(sntp_app::serve(*ss, t.n.ex, t.server_clock, leaps, t.server_pool, random::key{1, 2},
                               t.stop.token(), &t.sstats));
  t.n.ex.spawn(
      sntp_app::serve(*s4, t.n.ex, c4, leaps, pool4, random::key{1, 4}, t.stop.token(), &stats4));
  t.n.ex.spawn(dns_server(dns_host.net, sc, t.stop.token()));
  net::legacy::udp_socket_source sockets{net::udp_socket_source{&t.client_host.net}};
  sntp_app::named_outcome out;
  REQUIRE(t.n.run(sntp_app::poll_named(sockets, *cs, t.n.ex, t.client_clock, leaps, t.client_pool,
                                       random::key{3, 9}, random::key{4, 9},
                                       {net::testing::addr(3), dns::server_port}, sc.name,
                                       ntp::port, samples, {}, &out),
                  time::seconds(3600)));
  t.stop.request_cancel();
  REQUIRE(t.n.run_until([&] { return t.n.ex.stats().live_tasks == 0; }, time::seconds(60)));
  return out;
}

} // namespace

TEST_CASE("sntp-sim: the client polls a server given by name, resolved by the DNS resolver over "
          "the native stack") {
  twin t(7);
  dns_script sc{"time.test", net::testing::addr(1), 300};
  const auto out = run_named(t, sc, 2);
  CHECK_EQ(out.samples, 2u);
  CHECK(out.ended == ntp::query_error::canceled); // ended by having its samples
  std::printf("offset %.9f delay %.9f lookups %llu\n", seconds(out.last.offset),
              seconds(out.last.delay), static_cast<unsigned long long>(out.stats.lookups));
  CHECK(std::fabs(seconds(out.last.offset) - 1.5) < 1e-6);
  CHECK_EQ(out.stats.lookups, 1u); // the TTL (300 s) outlasts the two polls
  CHECK_EQ(sc.queries, 1u);
  CHECK_EQ(out.dns.answers, 1u);
}

TEST_CASE("sntp-sim: a name resolved again after its TTL is followed to a new address") {
  twin t(8);
  dns_script sc{"time.test", net::testing::addr(1), 20};
  // After the first answer the name moves to host 4 (2.5 s ahead); polls are 15 s apart,
  // so the third poll (30 s) comes after the TTL and asks again.
  struct mover {
    static task<void> run(twin& t, dns_script& sc) {
      while (sc.queries == 0)
        (void)co_await t.n.ex.sleep_for(time::milliseconds(10));
      sc.address = net::testing::addr(4);
    }
  };
  t.n.ex.spawn(mover::run(t, sc));
  const auto out = run_named(t, sc, 3);
  REQUIRE(out.samples == 3u);
  CHECK(out.stats.lookups >= 2u);
  CHECK(sc.queries >= 2u);
  CHECK(std::fabs(seconds(out.last.offset) - 2.5) < 1e-3);
}

TEST_CASE("sntp-sim: polling by name under link faults: every answer within half its delay") {
  for (std::uint64_t seed = 1; seed <= 3; ++seed) {
    sim::link_config link;
    link.loss = 0.2;
    link.duplicate = 0.05;
    link.jitter = time::microseconds(500);
    twin t(200 + seed, link);
    dns_script sc{"time.test", net::testing::addr(1), 20};
    const auto out = run_named(t, sc, 3);
    std::printf("seed %llu: samples %u lookups %llu failures %llu dns timeouts %llu\n",
                static_cast<unsigned long long>(seed), out.samples,
                static_cast<unsigned long long>(out.stats.lookups),
                static_cast<unsigned long long>(out.stats.lookup_failures),
                static_cast<unsigned long long>(out.dns.timeouts));
    CHECK_EQ(out.samples, 3u);
    CHECK(std::fabs(seconds(out.last.offset) - 1.5) <= seconds(out.last.delay) / 2 + 1e-9);
  }
}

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
