// SNTP: the codec and timestamp conversions (eras, leap seconds), then client and server in
// the simulator with skewed clocks, and every way a reply or a request can go wrong.
#include <vector>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/testing/counting_frames.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/ntp/ntp.hpp>
#include <vtr/sim/devices.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using ntp::duration;
using ntp::instant;

namespace {
const ntp::leap_table leaps = ntp::leap_table::builtin();
constexpr random::key key{0x0123456789abcdef, 0xfedcba9876543210};

// TAI of a UTC date and time (no leap second at that moment).
instant tai(std::int64_t y, unsigned mo, unsigned d, std::int64_t secs_of_day = 0) {
  const timebase::utc_time u{timebase::days_from_civil(y, mo, d) * 86400 + secs_of_day, 0, false};
  return *leaps.to_tai(u);
}
std::int64_t abs_ns(duration d) {
  const auto n = d.ns_nearest();
  return n < 0 ? -n : n;
}
} // namespace

TEST_CASE("ntp: a header encodes and decodes field for field; short datagrams are refused") {
  ntp::packet p;
  p.leap = 1;
  p.version = 4;
  p.mode = 4;
  p.stratum = 2;
  p.poll = 6;
  p.precision = -23;
  p.root_delay = 0x00012345;
  p.root_dispersion = 0x00006789;
  p.reference_id = ntp::rate_code;
  p.reference = {1, 2};
  p.origin = {3, 4};
  p.receive = {5, 6};
  p.transmit = {0xfffffffe, 0xffffffff};
  std::array<std::byte, 60> buf{};
  REQUIRE(ntp::encode(p, buf) == ntp::packet_size);
  CHECK(std::to_integer<int>(buf[0]) == (1 << 6 | 4 << 3 | 4));
  auto q = ntp::decode(buf); // 12 trailing bytes (an extension or MAC) are ignored
  REQUIRE(q.has_value());
  CHECK_EQ(q->leap, 1);
  CHECK_EQ(q->mode, 4);
  CHECK_EQ(q->stratum, 2);
  CHECK_EQ(q->poll, 6);
  CHECK_EQ(q->precision, -23);
  CHECK_EQ(q->root_delay, 0x00012345u);
  CHECK(q->reference_id == ntp::rate_code);
  CHECK(q->origin == (ntp::timestamp{3, 4}));
  CHECK(q->transmit == (ntp::timestamp{0xfffffffe, 0xffffffff}));
  CHECK(!ntp::decode(std::span(buf).first(47)).has_value());
  CHECK_EQ(ntp::encode(p, std::span(buf).first(47)), 0u);
}

TEST_CASE("ntp: timestamps round-trip within 2^-32 s and know their era (2036)") {
  for (const instant t :
       {tai(2026, 12, 9, 12345), tai(2036, 2, 7, 6 * 3600 + 28 * 60 + 15),
        tai(2036, 2, 7, 6 * 3600 + 28 * 60 + 16), tai(2090, 1, 1), tai(1999, 12, 31, 86399)}) {
    const auto ts = ntp::to_timestamp(t + duration::ratio(1, 3), leaps);
    REQUIRE(ts.has_value());
    const auto back = ntp::to_instant(*ts, t, leaps); // the pivot: a nearby time
    REQUIRE(back.has_value());
    CHECK(abs_ns(*back - (t + duration::ratio(1, 3))) <= 1); // 2^-32 s < 1 ns
  }
  // 2036-02-07 06:28:16 UTC is NTP second 2^32: the seconds field wraps to 0.
  const auto wrap = ntp::to_timestamp(tai(2036, 2, 7, 6 * 3600 + 28 * 60 + 16), leaps);
  REQUIRE(wrap.has_value());
  CHECK_EQ(wrap->seconds, 0u);
  // The same field is read in the era nearest the pivot.
  const auto in_2100 = ntp::to_instant(*wrap, tai(2100, 1, 1), leaps);
  REQUIRE(in_2100.has_value());
  CHECK(*in_2100 == tai(2036, 2, 7, 6 * 3600 + 28 * 60 + 16));
  // 2040's seconds field is small (era 1); read about 2030 it is still 2040, not 1904.
  const auto ts2040 = ntp::to_timestamp(tai(2040, 1, 1), leaps);
  REQUIRE(ts2040.has_value());
  CHECK(ts2040->seconds < 0x1000'0000u);
  CHECK(*ntp::to_instant(*ts2040, tai(2030, 1, 1), leaps) == tai(2040, 1, 1));
  // 0x7fffffff is 1968 (era 0), nearer 2026 than 2104 is: before UTC, so no instant.
  CHECK(!ntp::to_instant(ntp::timestamp{0x7fff'ffff, 0}, tai(2026, 1, 1), leaps).has_value());
  // Before 1972 there is no UTC to convert to.
  CHECK(!ntp::to_timestamp(instant::from_seconds(0), leaps).has_value());
}

TEST_CASE("ntp: during an inserted second the timestamp repeats 23:59:59") {
  const instant before = tai(2016, 12, 31, 86399);    // 23:59:59
  const instant leap = before + duration::seconds(1); // 23:59:60
  const auto a = ntp::to_timestamp(before, leaps), b = ntp::to_timestamp(leap, leaps);
  REQUIRE(a.has_value() && b.has_value());
  CHECK_EQ(a->seconds, b->seconds);
  const auto after = ntp::to_timestamp(leap + duration::seconds(1), leaps); // 00:00:00
  REQUIRE(after.has_value());
  CHECK_EQ(after->seconds, a->seconds + 1);
}

TEST_CASE("ntp: the short format saturates at both ends") {
  CHECK_EQ(ntp::to_short(duration::ratio(1, 2)), 0x8000u);
  CHECK_EQ(ntp::to_short(duration::seconds(-1)), 0u);
  CHECK_EQ(ntp::to_short(duration::seconds(70000)), 0xffffffffu);
  CHECK(ntp::from_short(0x00018000) == duration::ratio(3, 2));
}

// --- the reply judge, sans I/O -------------------------------------------------------------

namespace {
ntp::packet reply_to(ntp::timestamp nonce, instant t2, instant t3) {
  ntp::packet r;
  r.mode = 4;
  r.version = 4;
  r.stratum = 2;
  r.origin = nonce;
  r.receive = *ntp::to_timestamp(t2, leaps);
  r.transmit = *ntp::to_timestamp(t3, leaps);
  return r;
}
} // namespace

TEST_CASE("ntp: the offset and delay of a reply (RFC 4330 5)") {
  const instant t1 = tai(2026, 12, 9, 1000);
  const ntp::timestamp nonce{0x1234, 0x5678};
  // The server is 1.5 s ahead; 10 ms each way; 1 ms in the server.
  const instant t2 = t1 + duration::ratio(3, 2) + duration::ratio(1, 100);
  const instant t3 = t2 + duration::ratio(1, 1000);
  const instant t4 = t3 - duration::ratio(3, 2) + duration::ratio(1, 100);
  auto v = ntp::judge_reply(reply_to(nonce, t2, t3), nonce, t1, t4, leaps);
  REQUIRE(v.what == ntp::verdict::accepted);
  CHECK(abs_ns(v.s.offset - duration::ratio(3, 2)) <= 1);
  CHECK(abs_ns(v.s.delay - duration::ratio(2, 100)) <= 1);
}

TEST_CASE("ntp: replies that are not for this request, or make no sense, are ignored") {
  const instant t1 = tai(2026, 12, 9, 1000), t4 = t1 + duration::ratio(1, 10);
  const ntp::timestamp nonce{0x1234, 0x5678};
  const auto good = reply_to(nonce, t1, t1);
  auto expect_ignored = [&](ntp::packet r) {
    CHECK(ntp::judge_reply(r, nonce, t1, t4, leaps).what == ntp::verdict::ignore);
  };
  auto r = good;
  r.origin = {0x1234, 0x5679}; // another request's (or a spoofer's guess)
  expect_ignored(r);
  r = good;
  r.mode = 3; // a request, not a reply
  expect_ignored(r);
  r = good;
  r.version = 2;
  expect_ignored(r);
  r = good;
  r.transmit = {};
  expect_ignored(r);
  r = good;
  r.receive = *ntp::to_timestamp(t1 + duration::seconds(1), leaps); // sent before received
  expect_ignored(r);
  r = good;
  r.root_dispersion = 16u << 16;
  expect_ignored(r);
  CHECK(ntp::judge_reply(good, nonce, t4, t1, leaps).what ==
        ntp::verdict::ignore); // clock ran back
}

TEST_CASE("ntp: kisses and an unsynchronized server are told apart") {
  const instant t1 = tai(2026, 12, 9, 1000);
  const ntp::timestamp nonce{1, 2};
  auto r = reply_to(nonce, t1, t1);
  r.stratum = 0;
  r.reference_id = ntp::deny_code;
  auto v = ntp::judge_reply(r, nonce, t1, t1, leaps);
  CHECK(v.what == ntp::verdict::kiss);
  CHECK(v.kiss_code == ntp::deny_code);
  r = reply_to(nonce, t1, t1);
  r.leap = 3;
  CHECK(ntp::judge_reply(r, nonce, t1, t1, leaps).what == ntp::verdict::unsynchronized);
  r.leap = 0;
  r.stratum = 16;
  CHECK(ntp::judge_reply(r, nonce, t1, t1, leaps).what == ntp::verdict::unsynchronized);
}

// --- the server's answers, sans I/O ---------------------------------------------------------

namespace {
struct fixed_clock {
  instant now{};
  ntp::server_status st{.synchronized = true, .stratum = 1, .reference_id = ntp::code("GPS\0")};
  instant tai_now() { return now; }
  ntp::server_status status() { return st; }
};
using sans_io_server = ntp::responder<io::ipv4_endpoint, fixed_clock, 16>;

std::array<std::byte, 48> request(std::uint8_t version = 4, std::uint8_t mode = 3) {
  ntp::packet q;
  q.version = version;
  q.mode = mode;
  q.poll = 6;
  q.transmit = {0xaaaa, 0xbbbb};
  std::array<std::byte, 48> b{};
  ntp::encode(q, b);
  return b;
}
struct server_bench {
  fixed_clock clock;
  ntp::server_config cfg{.seed = key};
  ntp::server_stats stats;
  sans_io_server s{clock, leaps, cfg, stats};
};
const io::ipv4_endpoint client_a{io::ipv4_address::from_octets(10, 0, 0, 2), 40000};
} // namespace

TEST_CASE("ntp server: a reply echoes the request and gives the time") {
  server_bench sb;
  sb.clock.now = tai(2026, 12, 9, 500);
  std::array<std::byte, 48> out{};
  const auto rq = request(3);
  const instant rx = sb.clock.now - duration::ratio(1, 1000);
  REQUIRE(sb.s.respond(rq, client_a, rx, sb.clock.now, out) == 48u);
  auto r = ntp::decode(out);
  REQUIRE(r.has_value());
  CHECK_EQ(r->version, 3); // the client's version
  CHECK_EQ(r->mode, 4);
  CHECK_EQ(r->stratum, 1);
  CHECK_EQ(r->leap, 0);
  CHECK_EQ(r->poll, 6);
  CHECK(r->origin == (ntp::timestamp{0xaaaa, 0xbbbb}));
  CHECK(r->receive == *ntp::to_timestamp(rx, leaps));
  CHECK(r->transmit == *ntp::to_timestamp(sb.clock.now, leaps));
  CHECK(r->reference_id == ntp::code("GPS\0"));
}

TEST_CASE("ntp server: the leap indicator announces a second inserted today") {
  server_bench sb;
  sb.clock.now = tai(2016, 12, 31, 3600);
  std::array<std::byte, 48> out{};
  REQUIRE(sb.s.respond(request(), client_a, sb.clock.now, sb.clock.now, out) == 48u);
  CHECK_EQ(ntp::decode(out)->leap, 1);
  sb.clock.now = tai(2017, 1, 1, 3600);
  REQUIRE(sb.s.respond(request(), {client_a.address(), 40001}, sb.clock.now, sb.clock.now, out) ==
          48u);
  CHECK_EQ(ntp::decode(out)->leap, 0);
}

TEST_CASE("ntp server: unsynchronized, it says leap 3 and stratum 16") {
  server_bench sb;
  sb.clock.now = tai(2026, 12, 9);
  sb.clock.st.synchronized = false;
  std::array<std::byte, 48> out{};
  REQUIRE(sb.s.respond(request(), client_a, sb.clock.now, sb.clock.now, out) == 48u);
  CHECK_EQ(ntp::decode(out)->leap, 3);
  CHECK_EQ(ntp::decode(out)->stratum, 16);
}

TEST_CASE("ntp server: only client requests from a real port are answered") {
  server_bench sb;
  sb.clock.now = tai(2026, 12, 9);
  std::array<std::byte, 48> out{};
  CHECK_EQ(sb.s.respond(request(4, 4), client_a, sb.clock.now, sb.clock.now, out), 0u); // a reply
  CHECK_EQ(sb.s.respond(request(4, 5), client_a, sb.clock.now, sb.clock.now, out), 0u);
  CHECK_EQ(sb.s.respond(request(0, 3), client_a, sb.clock.now, sb.clock.now, out), 0u);
  CHECK_EQ(sb.s.respond(request(5, 3), client_a, sb.clock.now, sb.clock.now, out), 0u);
  const auto full = request();
  CHECK_EQ(sb.s.respond(std::span(full).first(47), client_a, sb.clock.now, sb.clock.now, out), 0u);
  CHECK_EQ(sb.s.respond(request(), {client_a.address(), 0}, sb.clock.now, sb.clock.now, out), 0u);
  CHECK_EQ(sb.stats.dropped, 6u);
  CHECK_EQ(sb.stats.replies, 0u);
  sb.clock.now = instant::from_seconds(1000); // 1970: no UTC to give
  CHECK_EQ(sb.s.respond(request(), client_a, sb.clock.now, sb.clock.now, out), 0u);
  CHECK_EQ(sb.stats.no_time, 1u);
}

TEST_CASE("ntp server: valid refuses no rate limit, no burst, an overflowing tolerance and a "
          "negative kiss interval") {
  using sc = ntp::server_config;
  CHECK(sc{.seed = key}.valid());
  CHECK(sc{.seed = key, .kiss_interval = time::duration{}}.valid()); // a kiss every time
  CHECK(!sc{.seed = key, .min_interval = time::duration{}}.valid());
  CHECK(!sc{.seed = key, .burst = 0}.valid());
  CHECK(!sc{.seed = key, .min_interval = time::duration::max(), .burst = 2}.valid());
  CHECK(!sc{.seed = key, .kiss_interval = time::seconds(-1)}.valid());
}

TEST_CASE("ntp server: with an invalid config every request is dropped unanswered") {
  server_bench sb;
  sb.cfg.burst = 0;
  sb.clock.now = tai(2026, 12, 9);
  std::array<std::byte, 48> out{};
  CHECK_EQ(sb.s.respond(request(), client_a, sb.clock.now, sb.clock.now, out), 0u);
  CHECK_EQ(sb.stats.dropped, 1u);
  CHECK_EQ(sb.stats.replies, 0u);
  sb.cfg.burst = 1;
  CHECK_EQ(sb.s.respond(request(), client_a, sb.clock.now, sb.clock.now, out), 48u);
}

TEST_CASE("ntp server: a client over its rate gets one kiss, then silence, then replies again") {
  server_bench sb; // 2 s average, bursts of 8, a kiss per 10 s
  sb.clock.now = tai(2026, 12, 9);
  std::array<std::byte, 48> out{};
  int replies = 0, kisses = 0, silent = 0;
  for (int i = 0; i < 20; ++i) { // 20 requests at once
    const auto n = sb.s.respond(request(), client_a, sb.clock.now, sb.clock.now, out);
    if (n == 0)
      ++silent;
    else if (ntp::decode(out)->stratum == 0)
      ++kisses;
    else
      ++replies;
  }
  CHECK_EQ(replies, 8);
  CHECK_EQ(kisses, 1);
  CHECK_EQ(silent, 11);
  // Another client is not affected.
  CHECK(sb.s.respond(request(), {io::ipv4_address::from_octets(10, 0, 0, 3), 1}, sb.clock.now,
                     sb.clock.now, out) == 48u);
  // 2 s later one more conforms.
  sb.clock.now = sb.clock.now + duration::seconds(2);
  REQUIRE(sb.s.respond(request(), client_a, sb.clock.now, sb.clock.now, out) == 48u);
  CHECK_EQ(ntp::decode(out)->stratum, 1);
  // Over the limit again within 10 s of the kiss: dropped.
  CHECK_EQ(sb.s.respond(request(), client_a, sb.clock.now, sb.clock.now, out), 0u);
  // At t0 + 11 s the schedule (18 s) is 7 s ahead: four more fit the burst window (14 s),
  // the fifth is over it, and the last kiss was 11 s ago: kissed once more.
  sb.clock.now = sb.clock.now + duration::seconds(9);
  for (int i = 0; i < 4; ++i) {
    REQUIRE(sb.s.respond(request(), client_a, sb.clock.now, sb.clock.now, out) == 48u);
    CHECK_EQ(ntp::decode(out)->stratum, 1);
  }
  REQUIRE(sb.s.respond(request(), client_a, sb.clock.now, sb.clock.now, out) == 48u);
  const auto k = ntp::decode(out);
  CHECK_EQ(k->stratum, 0);
  CHECK(k->reference_id == ntp::rate_code);
  CHECK(k->origin == (ntp::timestamp{0xaaaa, 0xbbbb})); // so the client can match it
  CHECK_EQ(sb.stats.kisses, 2u);
}

TEST_CASE("ntp server: a clock stepped backwards does not silence a known client") {
  server_bench sb;
  sb.clock.now = tai(2026, 12, 9);
  std::array<std::byte, 48> out{};
  for (int i = 0; i < 20; ++i) // over its limit, kissed
    (void)sb.s.respond(request(), client_a, sb.clock.now, sb.clock.now, out);
  // The clock is stepped back an hour (a correction): the slot's schedule and last kiss
  // are in a future the client cannot reach, which silenced it for the hour.
  sb.clock.now = sb.clock.now - duration::seconds(3600);
  REQUIRE(sb.s.respond(request(), client_a, sb.clock.now, sb.clock.now, out) == 48u);
  CHECK_EQ(ntp::decode(out)->stratum, 1);
  // And the slot limits again from there: the burst, then one kiss.
  int replies = 1, kisses = 0;
  for (int i = 0; i < 10; ++i)
    if (sb.s.respond(request(), client_a, sb.clock.now, sb.clock.now, out))
      ++(ntp::decode(out)->stratum == 0 ? kisses : replies);
  CHECK_EQ(replies, 8);
  CHECK_EQ(kisses, 1);
}

TEST_CASE("ntp server: a request from a broadcast or multicast source is not answered") {
  server_bench sb;
  sb.clock.now = tai(2026, 12, 9);
  std::array<std::byte, 48> out{};
  CHECK_EQ(sb.s.respond(request(), {io::ipv4_address::from_octets(224, 0, 1, 1), 123}, sb.clock.now,
                        sb.clock.now, out),
           0u);
  CHECK_EQ(sb.s.respond(request(), {io::ipv4_address::from_octets(255, 255, 255, 255), 123},
                        sb.clock.now, sb.clock.now, out),
           0u);
  CHECK_EQ(sb.stats.dropped, 2u);
  CHECK_EQ(sb.stats.replies, 0u);
}

// --- client and server in the simulator ------------------------------------------------------

namespace {
// A clock `skew` ahead of the world's, from a base TAI.
struct skewed_clock {
  const sim::world* w;
  instant base;
  duration skew{};
  ntp::server_status st{.synchronized = true, .stratum = 1};
  instant tai_now() const { return base + skew + duration::nanoseconds(w->now().ns); }
  ntp::server_status status() const { return st; }
};

using client_t = ntp::client<sim::legacy::datagram_socket, exec::executor, skewed_clock>;
using server_t = ntp::server<sim::legacy::datagram_socket, exec::executor, skewed_clock>;

struct sim_fixture {
  explicit sim_fixture(sim::datagram_config dc = {}, std::uint64_t seed = 7)
      : w(seed), b(w), net(b, dc), vc(w), ex(time::clock_ref(vc)),
        server_clock{&w, tai(2026, 12, 9), duration::ratio(3, 2)},
        client_clock{&w, tai(2026, 12, 9)} {}
  sim::world w;
  sim::io_backend b;
  sim::datagram_network net;
  sim::virtual_clock vc;
  exec::executor ex;
  fixed_buffer_pool<2048, 8> pool;
  skewed_clock server_clock, client_clock;
  ntp::client_config ccfg{.seed = key};
  ntp::client_stats cstats;
  ntp::server_config scfg{.seed = random::key{1, 2}};
  ntp::server_stats sstats;
  io::cancel_source stop;
  const io::ipv4_endpoint server_ep{io::ipv4_address::from_octets(10, 0, 0, 1), ntp::port};

  // Spawned tasks (servers, timers) end on `stop` before the executor goes.
  ~sim_fixture() {
    stop.request_cancel();
    (void)run_until([this] { return ex.stats().live_tasks == 0; }, time::seconds(60));
  }
  bool run(task<void> t, time::duration limit = time::seconds(3600)) {
    struct hook_t : detached_hook {
      bool done = false;
    } hook;
    hook.on_done = [](detached_hook* hk) noexcept { static_cast<hook_t*>(hk)->done = true; };
    start_detached(std::move(t), &hook);
    return run_until([&] { return hook.done; }, limit);
  }
  template <class Done>
  bool run_until(Done&& done, time::duration limit) {
    const auto end = w.now() + limit;
    while (!done()) {
      bool progress = ex.fire_timers() > 0;
      progress |= ex.run_ready(64) > 0;
      progress |= w.poll();
      if (progress)
        continue;
      const auto d = std::min(ex.next_timer(), w.next_event());
      if (d == time::instant::max() || d > end)
        return false;
      w.wait(d);
    }
    return true;
  }
};

task<void> serve(sim_fixture& f, sim::legacy::datagram_socket& s) {
  server_t srv(s, f.ex, f.server_clock, leaps, f.pool, f.scfg, f.sstats);
  co_await srv.run(f.stop.token());
}

task<void> one_query(sim_fixture& f, std::expected<ntp::sample, ntp::query_error>* out) {
  auto cs =
      sim::legacy::datagram_socket::bind(f.net, {io::ipv4_address::from_octets(10, 0, 0, 2), 0});
  VTR_ASSERT(cs.has_value());
  client_t c(*cs, f.ex, f.client_clock, leaps, f.pool, f.ccfg, f.cstats);
  *out = co_await c.query(f.server_ep);
  f.stop.request_cancel();
}
} // namespace

TEST_CASE("ntp: a client measures a server 1.5 s ahead over a symmetric path") {
  sim_fixture f; // 100 us each way
  auto ss = sim::legacy::datagram_socket::bind(f.net, f.server_ep);
  REQUIRE(ss.has_value());
  f.ex.spawn(serve(f, *ss));
  std::expected<ntp::sample, ntp::query_error> r = std::unexpected(ntp::query_error::io);
  REQUIRE(f.run(one_query(f, &r)));
  REQUIRE(r.has_value());
  CHECK(abs_ns(r->offset - duration::ratio(3, 2)) <= 1);
  CHECK(abs_ns(r->delay - duration::ratio(2, 10000)) <= 1);
  CHECK_EQ(r->stratum, 1);
  CHECK_EQ(f.cstats.accepted, 1u);
  CHECK_EQ(f.sstats.replies, 1u);
}

TEST_CASE("ntp: with jitter the offset error stays within half the delay") {
  for (std::uint64_t seed = 1; seed <= 5; ++seed) {
    sim_fixture f({time::microseconds(100), time::microseconds(900), 0.0, 0.0}, seed);
    auto ss = sim::legacy::datagram_socket::bind(f.net, f.server_ep);
    REQUIRE(ss.has_value());
    f.ex.spawn(serve(f, *ss));
    std::expected<ntp::sample, ntp::query_error> r = std::unexpected(ntp::query_error::io);
    REQUIRE(f.run(one_query(f, &r)));
    REQUIRE(r.has_value());
    const auto err = abs_ns(r->offset - duration::ratio(3, 2));
    CHECK(err <= r->delay.ns_nearest() / 2 + 1);
  }
}

TEST_CASE("ntp: no server: every attempt times out, then the query fails") {
  sim_fixture f;
  f.ccfg.attempts = 3;
  f.ccfg.timeout = time::seconds(2);
  const auto start = f.w.now();
  std::expected<ntp::sample, ntp::query_error> r;
  REQUIRE(f.run(one_query(f, &r)));
  REQUIRE(!r.has_value());
  CHECK(r.error() == ntp::query_error::timeout);
  CHECK_EQ(f.cstats.sent, 3u);
  CHECK_EQ(f.cstats.timeouts, 3u);
  CHECK((f.w.now() - start) >= time::seconds(6));
}

TEST_CASE("ntp: with no buffer the client waits out each attempt instead of spinning") {
  sim_fixture f;
  std::vector<lease> held;
  for (auto l = f.pool.try_acquire(); !l.empty(); l = f.pool.try_acquire())
    held.push_back(std::move(l));
  const auto start = f.w.now();
  std::expected<ntp::sample, ntp::query_error> r;
  REQUIRE(f.run(one_query(f, &r)));
  REQUIRE(!r.has_value());
  CHECK(r.error() == ntp::query_error::no_buffer);
  CHECK_EQ(f.cstats.no_buffer, 3u);
  CHECK((f.w.now() - start) >= time::seconds(15)); // three attempts of 5 s
}

namespace {
// A fake server: answers each request with the replies `make` builds from it.
struct fake_server {
  std::vector<ntp::packet> (*make)(const ntp::packet& rq, const skewed_clock& c);
  io::ipv4_endpoint from_override{}; // a different source for the first reply when set
};
task<void> fake_serve(sim_fixture& f, sim::legacy::datagram_socket& s, fake_server fs) {
  auto spoof =
      sim::legacy::datagram_socket::bind(f.net, {io::ipv4_address::from_octets(10, 0, 0, 9), 123});
  for (;;) {
    auto c = co_await s.receive_from(f.pool.try_acquire(), f.stop.token());
    if (!c.status)
      co_return;
    auto rq = ntp::decode(c.buffer.bytes());
    if (!rq)
      continue;
    bool first = true;
    for (const auto& reply : fs.make(*rq, f.server_clock)) {
      lease l = f.pool.try_acquire();
      l.commit(static_cast<std::uint32_t>(ntp::encode(reply, l.spare())));
      if (first && fs.from_override.port())
        (void)co_await spoof->send_to(std::move(l), c.status->source);
      else
        (void)co_await s.send_to(std::move(l), c.status->source);
      first = false;
    }
  }
}
ntp::packet good_reply(const ntp::packet& rq, const skewed_clock& c) {
  ntp::packet r;
  r.mode = 4;
  r.stratum = 2;
  r.origin = rq.transmit;
  r.receive = r.transmit = *ntp::to_timestamp(c.tai_now(), leaps);
  return r;
}
template <std::uint32_t Kiss>
std::vector<ntp::packet> kiss_reply(const ntp::packet& rq, const skewed_clock& c) {
  auto r = good_reply(rq, c);
  r.stratum = 0;
  r.reference_id = Kiss;
  return {r};
}
task<void> spoof_then_real(sim_fixture& f, std::expected<ntp::sample, ntp::query_error>* out) {
  co_await one_query(f, out);
}
} // namespace

TEST_CASE("ntp: forged replies (wrong nonce, wrong source) are ignored; the real one counts") {
  sim_fixture f;
  auto ss = sim::legacy::datagram_socket::bind(f.net, f.server_ep);
  REQUIRE(ss.has_value());
  fake_server fs{[](const ntp::packet& rq, const skewed_clock& c) {
                   auto wrong_nonce = good_reply(rq, c);
                   wrong_nonce.origin = {rq.transmit.seconds, rq.transmit.fraction ^ 1};
                   return std::vector<ntp::packet>{good_reply(rq, c), wrong_nonce,
                                                   good_reply(rq, c)};
                 },
                 {io::ipv4_address::from_octets(10, 0, 0, 9), 123}};
  f.ex.spawn(fake_serve(f, *ss, fs));
  std::expected<ntp::sample, ntp::query_error> r;
  REQUIRE(f.run(spoof_then_real(f, &r)));
  REQUIRE(r.has_value());
  CHECK_EQ(f.cstats.ignored, 2u); // the one from another address, the one with a wrong nonce
  CHECK(abs_ns(r->offset - duration::ratio(3, 2)) < 1'000'000);
}

TEST_CASE("ntp: a RATE kiss ends the query; DENY ends run(), RATE backs it off") {
  {
    sim_fixture f;
    auto ss = sim::legacy::datagram_socket::bind(f.net, f.server_ep);
    REQUIRE(ss.has_value());
    f.ex.spawn(fake_serve(f, *ss, {&kiss_reply<ntp::rate_code>, {}}));
    std::expected<ntp::sample, ntp::query_error> r;
    REQUIRE(f.run(one_query(f, &r)));
    CHECK(!r && r.error() == ntp::query_error::kiss_rate);
    CHECK_EQ(f.cstats.sent, 1u); // no further attempt after a kiss
  }
}

namespace {
struct run_result {
  ntp::query_error end = ntp::query_error::io;
  std::vector<time::instant> sent_at;
};
// Cancels `s` after `d`, unless the fixture stops first (`s` is gone by then).
task<void> cancel_after(sim_fixture& f, io::cancel_source& s, time::duration d) {
  (void)co_await f.ex.sleep_for(d, f.stop.token());
  if (!f.stop.requested())
    s.request_cancel();
}
task<void> run_client(sim_fixture& f, run_result* out, time::duration for_how_long) {
  auto cs =
      sim::legacy::datagram_socket::bind(f.net, {io::ipv4_address::from_octets(10, 0, 0, 2), 0});
  VTR_ASSERT(cs.has_value());
  client_t c(*cs, f.ex, f.client_clock, leaps, f.pool, f.ccfg, f.cstats);
  io::cancel_source local;
  struct ctx_t {
    sim_fixture* f;
    run_result* out;
  } ctx{&f, out};
  auto on_sample = [](void* p, const ntp::sample&) noexcept {
    auto* x = static_cast<ctx_t*>(p);
    x->out->sent_at.push_back(x->f->w.now());
  };
  f.ex.spawn(cancel_after(f, local, for_how_long));
  out->end = co_await c.run(f.server_ep, on_sample, &ctx, local.token());
  f.stop.request_cancel();
}
} // namespace

TEST_CASE("ntp: run() polls no faster than every 15 s, and DENY ends it") {
  {
    sim_fixture f;
    f.ccfg.poll_interval = time::seconds(1); // raised to 15 s
    auto ss = sim::legacy::datagram_socket::bind(f.net, f.server_ep);
    REQUIRE(ss.has_value());
    f.ex.spawn(serve(f, *ss));
    run_result r;
    REQUIRE(f.run(run_client(f, &r, time::seconds(100))));
    CHECK(r.end == ntp::query_error::canceled);
    REQUIRE(r.sent_at.size() >= 6u);
    CHECK(r.sent_at.size() <= 7u);
    for (std::size_t i = 1; i < r.sent_at.size(); ++i)
      CHECK((r.sent_at[i] - r.sent_at[i - 1]) >= time::seconds(15));
  }
  {
    sim_fixture f;
    auto ss = sim::legacy::datagram_socket::bind(f.net, f.server_ep);
    REQUIRE(ss.has_value());
    f.ex.spawn(fake_serve(f, *ss, {&kiss_reply<ntp::deny_code>, {}}));
    run_result r;
    REQUIRE(f.run(run_client(f, &r, time::seconds(1000))));
    CHECK(r.end == ntp::query_error::kiss_deny);
    CHECK_EQ(f.cstats.sent, 1u); // never asked again
  }
  {
    sim_fixture f;
    f.ccfg.poll_interval = time::seconds(16);
    auto ss = sim::legacy::datagram_socket::bind(f.net, f.server_ep);
    REQUIRE(ss.has_value());
    f.ex.spawn(fake_serve(f, *ss, {&kiss_reply<ntp::rate_code>, {}}));
    run_result r;
    REQUIRE(f.run(run_client(f, &r, time::seconds(16 + 32 + 64 + 1))));
    // At 0, 32 and 96 s: each kiss doubles the pause that follows it (applying it one
    // round late polled at 16, 48 and 112 s: four queries in this window).
    CHECK_EQ(f.cstats.sent, 3u);
  }
}

namespace {
// A server name that resolves as scripted: each lookup takes the next answer (nullopt: the
// lookup fails), the last repeated; it records when it was asked.
struct scripted_name {
  struct answer {
    std::optional<io::ipv4_address> address;
    time::duration ttl{};
  };
  sim_fixture* f;
  std::vector<answer> answers;
  std::vector<time::instant> asked = {};
  struct located {
    io::ipv4_endpoint server;
    time::instant expires;
  };
  task<std::optional<located>> resolve(io::cancel_token) {
    asked.push_back(f->w.now());
    const auto& a = answers[std::min(asked.size(), answers.size()) - 1];
    if (!a.address)
      co_return std::nullopt;
    co_return located{{*a.address, ntp::port}, f->ex.now() + a.ttl};
  }
};
task<void> serve_counted(sim_fixture& f, sim::legacy::datagram_socket& s, ntp::server_stats& st) {
  server_t srv(s, f.ex, f.server_clock, leaps, f.pool, f.scfg, st);
  co_await srv.run(f.stop.token());
}
task<void> run_named_client(sim_fixture& f, scripted_name& name, std::size_t* samples,
                            time::duration for_how_long) {
  auto cs =
      sim::legacy::datagram_socket::bind(f.net, {io::ipv4_address::from_octets(10, 0, 0, 2), 0});
  VTR_ASSERT(cs.has_value());
  client_t c(*cs, f.ex, f.client_clock, leaps, f.pool, f.ccfg, f.cstats);
  io::cancel_source local;
  auto on_sample = [](void* p, const ntp::sample&) noexcept { ++*static_cast<std::size_t*>(p); };
  f.ex.spawn(cancel_after(f, local, for_how_long));
  (void)co_await c.run_named(name, on_sample, samples, local.token());
  f.stop.request_cancel();
}
} // namespace

TEST_CASE("ntp: run_named() resolves the server's name again only when its TTL ends, and "
          "follows a new address (RFC 4330 10.6, 10.7)") {
  sim_fixture f;
  f.ccfg.poll_interval = time::seconds(16);
  const auto second = io::ipv4_address::from_octets(10, 0, 0, 3);
  auto s1 = sim::legacy::datagram_socket::bind(f.net, f.server_ep);
  auto s2 = sim::legacy::datagram_socket::bind(f.net, {second, ntp::port});
  REQUIRE(s1.has_value());
  REQUIRE(s2.has_value());
  ntp::server_stats st1, st2;
  f.ex.spawn(serve_counted(f, *s1, st1));
  f.ex.spawn(serve_counted(f, *s2, st2));
  scripted_name name{&f,
                     {{f.server_ep.address(), time::seconds(40)}, {second, time::seconds(3600)}}};
  std::size_t samples = 0;
  REQUIRE(f.run(run_named_client(f, name, &samples, time::seconds(100))));
  // Polls at 0, 16, 32, 48, 64, 80, 96 s; lookups at 0 and at the first poll past 40 s.
  REQUIRE(name.asked.size() == 2u);
  CHECK(name.asked[1] - name.asked[0] >= time::seconds(40));
  CHECK(name.asked[1] - name.asked[0] < time::seconds(49));
  CHECK_EQ(st1.replies, 3u);
  CHECK_EQ(st2.replies, 4u);
  CHECK_EQ(samples, 7u);
  CHECK_EQ(f.cstats.lookups, 2u);
}

TEST_CASE("ntp: run_named() retries a failed lookup with backoff, and keeps the last address "
          "when a later lookup fails") {
  sim_fixture f;
  f.ccfg.poll_interval = time::seconds(16);
  auto s1 = sim::legacy::datagram_socket::bind(f.net, f.server_ep);
  REQUIRE(s1.has_value());
  ntp::server_stats st1;
  f.ex.spawn(serve_counted(f, *s1, st1));
  scripted_name name{&f,
                     {{std::nullopt, {}},
                      {std::nullopt, {}},
                      {f.server_ep.address(), time::seconds(20)},
                      {std::nullopt, {}}}};
  std::size_t samples = 0;
  REQUIRE(f.run(run_named_client(f, name, &samples, time::seconds(200))));
  REQUIRE(name.asked.size() >= 4u);
  // Failed lookups back off: 32 s, then 64 s (no faster than the 15 s floor in any case).
  CHECK(name.asked[1] - name.asked[0] >= time::seconds(32));
  CHECK(name.asked[2] - name.asked[1] >= time::seconds(64));
  // Found at 96 s and polled every 16 s to 200 s: the address kept after the fourth lookup
  // (at 128 s, past the 20 s TTL) failed, and the ones after it.
  CHECK(samples >= 6u);
  // Every lookup failed but the third; the last one asked may be the one stop cut short.
  CHECK(f.cstats.lookup_failures + 2 >= name.asked.size());
  CHECK(f.cstats.lookup_failures + 1 <= name.asked.size());
}

namespace {
// The default pool, counting requests with an explicit alignment: a coroutine frame asks
// for `natural`, the poll loop's single-instance pool for its block's alignment.
struct counting_frames {
  std::size_t aligned_requests = 0;
  void* allocate(std::size_t n, std::size_t a = vtr::alloc::natural) noexcept {
    if (a != vtr::alloc::natural)
      ++aligned_requests;
    return vtr::alloc::default_pool::allocate(n, a);
  }
  void deallocate(void* p, std::size_t n, std::size_t a = vtr::alloc::natural) noexcept {
    vtr::alloc::default_pool::deallocate(p, n, a);
  }
};
using counted_client_t =
    ntp::client<sim::legacy::datagram_socket, exec::executor, skewed_clock, counting_frames>;

task<void> run_counted(sim_fixture& f, counting_frames& frames, std::size_t* samples) {
  auto cs =
      sim::legacy::datagram_socket::bind(f.net, {io::ipv4_address::from_octets(10, 0, 0, 2), 0});
  VTR_ASSERT(cs.has_value());
  counted_client_t c(*cs, f.ex, f.client_clock, leaps, f.pool, f.ccfg, f.cstats, frames);
  io::cancel_source local;
  auto on_sample = [](void* p, const ntp::sample&) noexcept { ++*static_cast<std::size_t*>(p); };
  f.ex.spawn(cancel_after(f, local, time::seconds(100)));
  (void)co_await c.run(f.server_ep, on_sample, samples, local.token());
  f.stop.request_cancel();
}
} // namespace

TEST_CASE("ntp: run()'s polls share one frame block") {
  // CA-8: each poll's query takes its frame from the loop's single-instance pool; without
  // the reuse each of the six polls would take a block.
  sim_fixture f;
  f.ccfg.poll_interval = time::seconds(15);
  auto ss = sim::legacy::datagram_socket::bind(f.net, f.server_ep);
  REQUIRE(ss.has_value());
  f.ex.spawn(serve(f, *ss));
  counting_frames frames;
  std::size_t samples = 0;
  REQUIRE(f.run(run_counted(f, frames, &samples)));
  REQUIRE(samples >= 6u);
  // Under an optimizing Clang each query, awaited at once, is elided into run's frame
  // (coro's VTR_CORO_AWAIT_ELIDABLE), so the block is never taken.
  CHECK_EQ(frames.aligned_requests, (vtr::testing::elides_awaited_frames ? 0u : 1u));
}

namespace {
// Silent for the first 50 s, then a good server.
std::vector<ntp::packet> late_reply(const ntp::packet& rq, const skewed_clock& c) {
  if (c.w->now().ns < 50'000'000'000)
    return {};
  return {good_reply(rq, c)};
}
} // namespace

TEST_CASE("ntp: run() backs off while the server is silent or kisses, and recovers (RFC 4330 10)") {
  // RFC 4330 5: by default no faster than a minute (the 15 s floor is the hard limit).
  CHECK(ntp::client_config{.seed = key}.poll_interval >= time::seconds(60));
  {
    sim_fixture f;
    f.ccfg.poll_interval = time::seconds(16); // queries of 3 attempts of 5 s when silent
    auto ss = sim::legacy::datagram_socket::bind(f.net, f.server_ep);
    REQUIRE(ss.has_value());
    f.ex.spawn(fake_serve(f, *ss, {&late_reply, {}}));
    run_result r;
    REQUIRE(f.run(run_client(f, &r, time::seconds(150))));
    // Silent at 0 and 32 s (the interval doubles each time), answered at 96 s; then every
    // 16 s again. Without the backoff: queries at 0, 16, 32 and 48 s, answered from 64 s.
    REQUIRE(r.sent_at.size() == 4u);
    CHECK(r.sent_at[0] >= time::instant{} + time::seconds(96));
    for (std::size_t i = 1; i < r.sent_at.size(); ++i)
      CHECK((r.sent_at[i] - r.sent_at[i - 1]) < time::seconds(17));
    CHECK_EQ(f.cstats.sent, 3u + 3u + 4u);
  }
  {
    sim_fixture f; // a kiss other than RATE, DENY or RSTR backs off too (RFC 4330 8)
    f.ccfg.poll_interval = time::seconds(16);
    auto ss = sim::legacy::datagram_socket::bind(f.net, f.server_ep);
    REQUIRE(ss.has_value());
    f.ex.spawn(fake_serve(f, *ss, {&kiss_reply<ntp::code("INIT")>, {}}));
    run_result r;
    REQUIRE(f.run(run_client(f, &r, time::seconds(16 + 32 + 64 + 1))));
    CHECK_EQ(f.cstats.sent, 3u); // at 0, 32 and 96 s
  }
}

namespace {
task<void> canceled_query(sim_fixture& f, std::expected<ntp::sample, ntp::query_error>* out) {
  auto cs =
      sim::legacy::datagram_socket::bind(f.net, {io::ipv4_address::from_octets(10, 0, 0, 2), 0});
  VTR_ASSERT(cs.has_value());
  client_t c(*cs, f.ex, f.client_clock, leaps, f.pool, f.ccfg, f.cstats);
  io::cancel_source local;
  f.ex.spawn(cancel_after(f, local, time::seconds(1))); // mid-attempt
  *out = co_await c.query(f.server_ep, local.token());
  f.stop.request_cancel();
}
} // namespace

TEST_CASE("ntp: a query canceled while it waits is canceled, not timed out") {
  sim_fixture f; // no server
  std::expected<ntp::sample, ntp::query_error> r;
  REQUIRE(f.run(canceled_query(f, &r)));
  REQUIRE(!r.has_value());
  CHECK(r.error() == ntp::query_error::canceled);
  CHECK_EQ(f.cstats.sent, 1u);
  CHECK_EQ(f.cstats.timeouts, 0u);
}

TEST_CASE("ntp: an unsynchronized server's time is not used") {
  sim_fixture f;
  f.server_clock.st.synchronized = false;
  auto ss = sim::legacy::datagram_socket::bind(f.net, f.server_ep);
  REQUIRE(ss.has_value());
  f.ex.spawn(serve(f, *ss));
  std::expected<ntp::sample, ntp::query_error> r;
  REQUIRE(f.run(one_query(f, &r)));
  CHECK(!r && r.error() == ntp::query_error::unsynchronized);
}

// Phase 7 review findings (2026-12-09). With the executor's bounded heap full, run()
// once polled within milliseconds and then hung, and a query went out with no deadline;
// arming cannot fail now (decision 0093).
namespace {
// Holds a timer of another subsystem's.
task<void> hog(sim_fixture& f) {
  (void)co_await f.ex.sleep_for(time::seconds(100000), f.stop.token());
}
} // namespace

TEST_CASE("ntp: with many other timers armed, run() polls on its interval") {
  sim_fixture f;
  f.ccfg.poll_interval = time::seconds(16);
  auto ss = sim::legacy::datagram_socket::bind(f.net, f.server_ep);
  REQUIRE(ss.has_value());
  f.ex.spawn(serve(f, *ss));
  for (int i = 0; i < 1000; ++i) // more than any bound the executor once had
    f.ex.spawn(hog(f));
  run_result r;
  REQUIRE(f.run(run_client(f, &r, time::seconds(100))));
  CHECK(r.end == ntp::query_error::canceled);
  REQUIRE(r.sent_at.size() >= 6u); // at 0, 16, ... 96 s
  for (std::size_t i = 1; i < r.sent_at.size(); ++i)
    CHECK(r.sent_at[i] - r.sent_at[i - 1] >= time::seconds(15));
}

TEST_CASE("ntp: a reply stamped in an announced leap second is not used") {
  // Client and server agree exactly; the exchange is during 2016-12-31 23:59:60 UTC, which
  // the server stamps 23:59:59: decoded, it is a second early.
  const instant leap = tai(2016, 12, 31, 86399) + duration::seconds(1);
  const instant t1 = leap + duration::ratio(1, 10);
  const instant t2 = t1 + duration::ratio(1, 100), t4 = t2 + duration::ratio(1, 100);
  const ntp::timestamp nonce{1, 2};
  ntp::packet r = reply_to(nonce, t2, t2);
  r.leap = 1;
  CHECK(ntp::judge_reply(r, nonce, t1, t4, leaps).what == ntp::verdict::ignore);
  // The same second without the announcement, and the second before it, are used.
  r.leap = 0;
  CHECK(ntp::judge_reply(r, nonce, t1, t4, leaps).what == ntp::verdict::accepted);
  const instant earlier = tai(2016, 12, 31, 86398);
  ntp::packet e = reply_to(nonce, earlier, earlier);
  e.leap = 1;
  CHECK(ntp::judge_reply(e, nonce, earlier, earlier, leaps).what == ntp::verdict::accepted);
}

TEST_CASE("ntp: client_config::valid refuses no timeout, no attempts, no poll interval and a "
          "longest interval under the poll") {
  using cc = ntp::client_config;
  CHECK(cc{.seed = key}.valid());
  CHECK(cc{
      .seed = key, .poll_interval = time::seconds(1), .max_poll_interval = ntp::min_poll_interval}
            .valid()); // the poll raised to 15 s fits under the longest
  CHECK(!cc{.seed = key, .timeout = time::duration{}}.valid());
  CHECK(!cc{.seed = key, .attempts = 0}.valid());
  CHECK(!cc{.seed = key, .poll_interval = time::seconds(-1)}.valid());
  CHECK(!cc{.seed = key, .poll_interval = time::seconds(1), .max_poll_interval = time::seconds(14)}
             .valid());
  CHECK(!cc{.seed = key, .poll_interval = time::seconds(64), .max_poll_interval = time::seconds(32)}
             .valid());
}

TEST_CASE("ntp: a client with an invalid config sends nothing; query, run and run_named end at "
          "once with invalid_config") {
  {
    sim_fixture f;
    f.ccfg.attempts = 0;
    std::expected<ntp::sample, ntp::query_error> r;
    REQUIRE(f.run(one_query(f, &r)));
    REQUIRE(!r.has_value());
    CHECK(r.error() == ntp::query_error::invalid_config);
    CHECK_EQ(f.cstats.sent, 0u);
  }
  {
    sim_fixture f;
    f.ccfg.timeout = time::duration{};
    const auto start = f.w.now();
    run_result r;
    REQUIRE(f.run(run_client(f, &r, time::seconds(1000))));
    CHECK(r.end == ntp::query_error::invalid_config);
    CHECK_EQ(f.cstats.sent, 0u);
    CHECK(f.w.now() - start < time::seconds(1));
  }
  {
    sim_fixture f;
    f.ccfg.timeout = time::duration{};
    scripted_name name{&f, {{f.server_ep.address(), time::seconds(40)}}};
    std::size_t samples = 0;
    const auto start = f.w.now();
    REQUIRE(f.run(run_named_client(f, name, &samples, time::seconds(1000))));
    CHECK(name.asked.empty());
    CHECK_EQ(f.cstats.sent, 0u);
    CHECK(f.w.now() - start < time::seconds(1));
  }
}
