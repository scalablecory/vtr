// The full NTP client: the clock filter, selection, clustering and combining, the
// discipline, and the engine against its simulated twin (decision 0056's criteria).
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vector>

#include <vtr/ntp/engine.hpp>
#include <vtr/ntp/full_client.hpp> // steered_clock
#include <vtr/testing/testing.hpp>

#include "twin.hpp"

using namespace vtr;

namespace {
std::vector<twin::server_model> four_servers() {
  std::vector<twin::server_model> s(4);
  s[0].p = {.forward = 0.002, .back = 0.0025, .queue = 0.0002, .loss = 0.02};
  s[1].p = {.forward = 0.011, .back = 0.0105, .queue = 0.0002, .loss = 0.02};
  s[2].p = {.forward = 0.019, .back = 0.0195, .queue = 0.0002, .loss = 0.02};
  s[3].p = {.forward = 0.007, .back = 0.0068, .queue = 0.0002, .loss = 0.02};
  s[1].stratum = 2;
  s[2].stratum = 2;
  return s;
}
// The largest path asymmetry / 2 of the four servers: the bias no client can see.
constexpr double asymmetry = 0.00025;

// Decision 0056's bounds on a 12-hour record. The scenarios widen some (B5, B6).
struct limits {
  double step_by = 10;        // B1: the one step within (s)
  double within_1ms_by = 300; // B2: |TE| < 1 ms from (s)
  double after_30 = 400e-6;   // B2: largest |TE| from 30 minutes on (s)
  double f_1 = 1500;          // B3: the 900-s frequency below 1e-6 from (s)
  double f_2 = 3600;          // B3: below 5e-7 from (s)
  double rms = 50e-6;         // B4
};
// Each scenario runs on these seeds (review P13T-1: the bounds held on the two or three
// seeds each scenario ran, and B6 on 5 of 12).
constexpr std::uint64_t seeds = 12;
void check_bounds(const char* what, const twin::world<8>& w, const limits& l = {}) {
  const auto& r = w.record();
  const auto st = twin::summarize(r, 7200);
  const double t_1ms = twin::settled_after(r, 0.0, 1e-3);
  const double big_after_30 = twin::largest_after(r, 1800);
  const double f_1 = twin::frequency_settled_after(r, 900, 1e-6);
  const double f_2 = twin::frequency_settled_after(r, 900, 5e-7);
  std::printf("%s: step at %.1f s (%u); |TE| < 1 ms after %.0f s; largest |TE| after "
              "30 min %.1f us; 900-s frequency < 1e-6 after %.0f s, < 5e-7 after %.0f s; "
              "2-12 h mean %.1f us, rms %.1f us; poll %d, updates %llu (held %llu)\n",
              what, w.first_step_at(), w.steps(), t_1ms, big_after_30 * 1e6, f_1, f_2,
              st.mean * 1e6, st.rms * 1e6, w.engine().poll(),
              static_cast<unsigned long long>(w.engine().stats().clock_updates),
              static_cast<unsigned long long>(w.engine().stats().held));
  // B1
  CHECK_EQ(w.steps(), 1u);
  CHECK(w.first_step_at() >= 0 && w.first_step_at() <= l.step_by);
  // B2
  CHECK(t_1ms <= l.within_1ms_by);
  CHECK(big_after_30 <= l.after_30);
  // B3: the frequency averaged over 900 s (the first window ends at 15 minutes)
  CHECK(f_1 <= l.f_1);
  CHECK(f_2 <= l.f_2);
  // B4
  CHECK(st.rms < l.rms);
  CHECK(std::fabs(st.mean) <= asymmetry);
}
} // namespace

namespace {
// Interleaved mode without a network: a responder whose reply leaves `late` after the
// time it stamps in basic mode, a client 10 ms behind, 1 ms each way.
struct xl_server_clock {
  ntp::instant now;
  bool synchronized = true;
  std::int8_t precision = -20;
  std::uint32_t reference_id = 0;
  ntp::instant tai_now() const { return now; }
  ntp::server_status status() const {
    return {.synchronized = synchronized,
            .stratum = 1,
            .precision = precision,
            .reference_id = reference_id};
  }
};
template <bool ServerInterleaved, bool ClientInterleaved>
struct xleave_rig {
  ntp::leap_table leaps = ntp::leap_table::builtin();
  ntp::instant base = *leaps.to_tai({timebase::days_from_civil(2026, 12, 11) * 86400, 0, false});
  xl_server_clock sc{};
  ntp::server_config scfg{.seed = random::key{3, 4}};
  ntp::server_stats sstats;
  ntp::responder<io::ipv4_endpoint, xl_server_clock, 64, ServerInterleaved> srv{sc, leaps, scfg,
                                                                                sstats};
  // By default min_sources is above the count: the discipline never runs, so the filter
  // keeps raw offsets. With `discipline` the discipline runs (one source) and its
  // adjustments steer the client's clock.
  ntp::engine_config ecfg;
  ntp::engine<4, ClientInterleaved> eng;
  std::size_t id;
  io::ipv4_endpoint client{io::ipv4_address::from_octets(10, 0, 0, 2), 40000};
  double late = 100e-6, behind = 0.010, one_way = 0.001;
  double server_error = 0.0; // the server's time minus true time (s)
  bool lose_next_reply = false;
  ntp::steered_clock steer{base};
  unsigned steps = 0;

  explicit xleave_rig(bool discipline = false)
      : ecfg{.seed = random::key{5, 6}, .min_sources = discipline ? 1u : 99u}, eng{ecfg},
        id{*eng.add()} {}

  ntp::instant at(double t) const { return base + ntp::from_seconds(t); }
  // The client's clock at true time t: `behind` slow, then steered.
  ntp::instant local(double t) const { return steer.at(at(t - behind)); }
  // One exchange of association `a` (the first by default) starting at true time t;
  // returns the outcome (ignore when lost).
  ntp::reply_outcome exchange(double t, std::size_t a = SIZE_MAX) {
    if (a == SIZE_MAX)
      a = id;
    auto rq = eng.request(a, local(t), leaps);
    REQUIRE(rq.has_value());
    eng.transmitted(a, local(t));
    std::array<std::byte, ntp::packet_size> wire{}, out{};
    ntp::encode(*rq, wire);
    const double t2 = t + one_way, t3 = t2 + 1e-3; // stamped; leaves at t3 + late
    const double e = server_error;
    sc.now = at(t3 + e);
    const std::size_t n = srv.respond(wire, client, at(t2 + e), at(t3 + e), out);
    REQUIRE(n == ntp::packet_size);
    srv.transmitted(client, at(t3 + late + e));
    if (lose_next_reply) {
      lose_next_reply = false;
      return {};
    }
    const auto reply = ntp::decode(out);
    const double t4 = t3 + late + one_way;
    auto o = eng.reply(a, *reply, local(t4), leaps);
    if (o.adjust) {
      steps += o.adjust->what == ntp::adjustment::kind::stepped ? 1 : 0;
      steer.apply(*o.adjust, at(t4 - behind));
    }
    return o;
  }
  // The client's true offset (server minus local, s) at true time t.
  double true_offset(double t) const { return ntp::to_seconds(at(t) - local(t)); }
};
} // namespace

TEST_CASE("ntp filter: a precision or poll exponent's seconds are the exact power of two") {
  double up = 1, down = 1;
  for (int p = 0; p <= 128; ++p, up *= 2, down /= 2) { // the wire's exponents are 8 bits
    CHECK_EQ(ntp::exp2_seconds(p), up);
    CHECK_EQ(ntp::exp2_seconds(-p), down);
  }
}

TEST_CASE("ntp xleave: interleaved replies carry the real transmit time; the offset is exact") {
  xleave_rig<true, true> r;
  for (int k = 0; k < 6; ++k)
    CHECK(r.exchange(16.0 * k).what == ntp::verdict::accepted);
  CHECK_EQ(r.eng.stats(r.id).interleaved, 5u); // all but the first
  CHECK_EQ(r.sstats.interleaved, 5u);
  // Exact to the 2^-32 s of the timestamps; basic mode would be 50 us off.
  CHECK(std::abs(r.eng.filter(r.id).offset() - r.behind) < 1e-8);
}

TEST_CASE("ntp xleave: in basic mode the late transmit time biases the offset by half of it") {
  xleave_rig<true, false> r;
  for (int k = 0; k < 6; ++k)
    CHECK(r.exchange(16.0 * k).what == ntp::verdict::accepted);
  CHECK_EQ(r.sstats.interleaved, 0u);
  CHECK(std::abs(r.eng.filter(r.id).offset() - (r.behind - r.late / 2)) < 1e-8);
}

TEST_CASE("ntp xleave: a server without interleaved mode is used in basic mode") {
  xleave_rig<false, true> r;
  for (int k = 0; k < 6; ++k)
    CHECK(r.exchange(16.0 * k).what == ntp::verdict::accepted);
  CHECK_EQ(r.eng.stats(r.id).interleaved, 0u);
  CHECK(std::abs(r.eng.filter(r.id).offset() - (r.behind - r.late / 2)) < 1e-8);
}

TEST_CASE("ntp xleave: after a lost reply the next exchange is still interleaved and exact") {
  xleave_rig<true, true> r;
  CHECK(r.exchange(0).what == ntp::verdict::accepted);
  CHECK(r.exchange(16).what == ntp::verdict::accepted);
  r.lose_next_reply = true;
  (void)r.exchange(32);
  // The request at 48 s repeats the origin of the reply at 16 s; the server's saved pair
  // is now the one of 32 s, so it answers in basic mode (RFC 9769 2), and then
  // interleaved again.
  CHECK(r.exchange(48).what == ntp::verdict::accepted);
  CHECK(r.exchange(64).what == ntp::verdict::accepted);
  CHECK(r.exchange(80).what == ntp::verdict::accepted);
  CHECK_EQ(r.eng.stats(r.id).interleaved, 3u); // 16, 64, 80
  CHECK(std::abs(r.eng.filter(r.id).offset() - r.behind) < 1e-8);
}

TEST_CASE("ntp xleave: a basic reply to an interleaved request and a stale echo are told apart") {
  xleave_rig<true, true> r;
  CHECK(r.exchange(0).what == ntp::verdict::accepted);
  // A reply echoing neither nonce of the outstanding request is ignored.
  auto rq = r.eng.request(r.id, r.at(16 - r.behind), r.leaps);
  REQUIRE(rq.has_value());
  ntp::packet forged;
  forged.mode = 4;
  forged.stratum = 1;
  forged.origin = rq->origin; // the previous reply's receive time: known to an observer
  forged.receive = forged.transmit = *ntp::to_timestamp(r.at(16), r.leaps);
  CHECK(r.eng.reply(r.id, forged, r.at(16.01), r.leaps).what == ntp::verdict::ignore);
  CHECK(!r.eng.outstanding(r.id, rq->origin));
  CHECK(r.eng.outstanding(r.id, rq->transmit));
  CHECK(r.eng.outstanding(r.id, rq->receive));
}

// P13T-7, P13T-14 (RFC 9769 row 1): an interleaved request carries a receive nonce; a
// basic one has none. After four unanswered polls the client starts again in basic mode.
TEST_CASE("ntp xleave: four unanswered polls, not three, return the client to basic mode") {
  xleave_rig<true, true> r;
  CHECK(r.exchange(0).what == ntp::verdict::accepted);
  CHECK(r.exchange(16).what == ntp::verdict::accepted);
  for (int k = 0; k < 4; ++k) { // unanswered requests at 32, 48, 64 and 80 s
    auto rq = r.eng.request(r.id, r.local(32.0 + 16.0 * k), r.leaps);
    REQUIRE(rq.has_value());
    CHECK(!rq->receive.zero()); // three or fewer unanswered before it: still interleaved
  }
  auto rq = r.eng.request(r.id, r.local(96), r.leaps);
  REQUIRE(rq.has_value());
  CHECK(rq->receive.zero()); // four unanswered: basic
}

// P13T-7 (RFC 9769 row 1): after a step the saved timestamps are on the old time; the next
// request is basic, so no interleaved sample carries the step as an offset.
TEST_CASE("ntp xleave: a step of the clock returns the client to basic mode") {
  xleave_rig<true, true> r(true);
  r.behind = 0.5;
  // The first selection needs a few samples (the filter's dispersion), as the burst
  // gives them; the exchanges after the first are interleaved.
  double t = 0;
  for (; t < 16 && r.steps == 0; t += 2)
    CHECK(r.exchange(t).what == ntp::verdict::accepted);
  REQUIRE(r.steps == 1u);
  REQUIRE(r.eng.stats(r.id).interleaved > 0u);
  auto rq = r.eng.request(r.id, r.local(t + 16), r.leaps);
  REQUIRE(rq.has_value());
  CHECK(rq->receive.zero());
}

// P13T-7 (RFC 9769 row 5): an interleaved sample measures the previous exchange; it is
// moved to now with the discipline's frequency (here the correction steering out the
// first offset, 16 s of it: 1.25 ms at a 128 s time constant).
TEST_CASE("ntp xleave: an interleaved sample is moved to now with the clock's frequency") {
  xleave_rig<true, true> r(true);
  double t = 0;
  for (; t < 16 && r.eng.discipline().updates() == 0; t += 2)
    CHECK(r.exchange(t).what == ntp::verdict::accepted);
  REQUIRE(r.steps == 0u);
  REQUIRE(r.eng.discipline().frequency() > 1e-5);
  const auto before = r.eng.stats(r.id).interleaved;
  t += 14;
  CHECK(r.exchange(t).what == ntp::verdict::accepted);
  REQUIRE(r.eng.stats(r.id).interleaved == before + 1);
  const double t4 = t + r.one_way + 1e-3 + r.late + r.one_way;
  CHECK(std::abs(r.eng.filter(r.id).offset() - r.true_offset(t4)) < 1e-6);
}

namespace {
// A kiss from the server in answer to association i's next request.
ntp::reply_outcome kiss(ntp::engine<4>& eng, std::size_t i, ntp::instant t,
                        const ntp::leap_table& leaps, std::uint32_t code) {
  auto rq = eng.request(i, t, leaps);
  REQUIRE(rq.has_value());
  ntp::packet k;
  k.mode = 4;
  k.stratum = 0;
  k.reference_id = code;
  k.origin = rq->transmit;
  k.receive = k.transmit = *ntp::to_timestamp(t, leaps);
  return eng.reply(i, k, t + ntp::from_seconds(0.01), leaps);
}
} // namespace

// P13T-3: a responder whose two clock reads give the same value (received == now). An RFC
// 5905 client in basic mode (A.5.3 peer_xmit: origin = the last reply's transmit, receive
// = its arrival) must get every reply in basic mode, its origin the request's transmit.
TEST_CASE("ntp xleave: a basic RFC 5905 client is answered in basic mode when T2 equals T3") {
  xleave_rig<true, false> r;
  const io::ipv4_endpoint from{io::ipv4_address::from_octets(10, 0, 0, 3), 123};
  ntp::packet last{};
  for (int k = 0; k < 6; ++k) {
    const ntp::instant t = r.at(64.0 * k);
    ntp::packet rq;
    rq.mode = 3;
    rq.version = 4;
    rq.origin = last.transmit;
    rq.receive =
        k == 0 ? ntp::timestamp{} : *ntp::to_timestamp(t - ntp::from_seconds(63.99), r.leaps);
    rq.transmit = *ntp::to_timestamp(t, r.leaps);
    std::array<std::byte, ntp::packet_size> in{}, out{};
    ntp::encode(rq, in);
    const ntp::instant at = t + ntp::from_seconds(0.001);
    REQUIRE(r.srv.respond(in, from, at, at, out) == ntp::packet_size);
    r.srv.transmitted(from, at + ntp::from_seconds(20e-6));
    const auto reply = ntp::decode(out);
    REQUIRE(reply.has_value());
    CHECK(reply->origin == rq.transmit);
    CHECK(reply->transmit != reply->receive);
    last = *reply;
  }
  CHECK_EQ(r.sstats.interleaved, 0u);
}

TEST_CASE(
    "ntp engine: DENY and RSTR end an association's polling; RATE lengthens it (RFC 5905 7.4)") {
  const auto leaps = ntp::leap_table::builtin();
  const ntp::instant t = *leaps.to_tai({timebase::days_from_civil(2026, 12, 11) * 86400, 0, false});
  ntp::engine<4> eng(ntp::engine_config{.seed = random::key{1, 2}});
  const std::size_t deny = *eng.add(), rstr = *eng.add(), rate = *eng.add();
  CHECK(kiss(eng, deny, t, leaps, ntp::deny_code).what == ntp::verdict::kiss);
  CHECK(kiss(eng, rstr, t, leaps, ntp::rstr_code).what == ntp::verdict::kiss);
  CHECK(eng.refused(deny) && eng.refused(rstr));
  CHECK(!eng.request(deny, t + ntp::from_seconds(100), leaps).has_value());
  CHECK(!eng.request(rstr, t + ntp::from_seconds(100), leaps).has_value());
  CHECK_EQ(eng.interval(rate), 2.0); // in its burst
  CHECK(kiss(eng, rate, t, leaps, ntp::rate_code).what == ntp::verdict::kiss);
  CHECK(!eng.refused(rate));
  CHECK_EQ(eng.interval(rate), 128.0); // the burst ended, the poll one longer than 64 s
  CHECK(kiss(eng, rate, t + ntp::from_seconds(128), leaps, ntp::rate_code).what ==
        ntp::verdict::kiss);
  CHECK_EQ(eng.interval(rate), 256.0);
}

// The chrony comparison's setting (ntp_full_interop_chrony): one server over a loopback
// path, polled every 2 s, the clock 30 ppm slow and 0.25 s behind.
TEST_CASE("ntp twin: at poll 1 a 30 ppm clock steps once, then holds its time and frequency") {
  for (std::uint64_t seed : {1, 2}) {
    twin::config c;
    c.seed = seed;
    c.osc.y0 = -30e-6;
    c.initial_offset = -0.25;
    c.engine.min_poll = 1;
    c.engine.max_poll = 1;
    std::vector<twin::server_model> s(1);
    s[0].p = {.forward = 30e-6, .back = 30e-6, .queue = 30e-6, .loss = 0.0};
    twin::world<8> w(c, s);
    double worst_te = 0, worst_y = 0;
    for (double t = 2; t <= 120; t += 2) {
      w.run(t, 1.0);
      const double est = w.engine().discipline().frequency_estimate();
      if (t >= 12)
        worst_te = std::max(worst_te, std::fabs(w.time_error()));
      if (t >= 40)
        worst_y = std::max(worst_y, std::fabs(est - 30e-6));
    }
    std::printf("poll 1, seed %llu: largest |TE| from 12 s %.1f us, largest frequency "
                "estimate error from 40 s %.2f ppm\n",
                static_cast<unsigned long long>(seed), worst_te * 1e6, worst_y * 1e6);
    CHECK_EQ(w.steps(), 1u);
    // The step's offset is a burst old: without its age in the variance after the step,
    // the next sample's departure read as frequency (90 ppm, 135 us off at 14 s).
    CHECK(worst_te < 100e-6);
    CHECK(worst_y < 1e-6);
  }
}

// P13T-2: the comparison with chrony at the noise of chrony's own samples. chronyd settled
// its frequency within 1 ppm 8 to 12 s after its start on loopback (kernel receive
// stamps, a few microseconds of noise); ntp_full_interop_chrony cannot assert ours
// against it (our stamps are user-space, tens to hundreds of microseconds late on a
// loaded host). Here the same setting with 2 us of queueing each way: within 1 ppm from
// chrony's 12 s plus 20 s at most (12 to 28 s on these seeds; with the 30 us above, 22
// to 42 s, the least-squares limit of that noise).
TEST_CASE("ntp twin: at poll 1 with chrony's noise the frequency settles as chrony's does") {
  for (std::uint64_t seed = 1; seed <= 6; ++seed) {
    twin::config c;
    c.seed = seed;
    c.osc.y0 = -30e-6;
    c.initial_offset = -0.25;
    c.engine.min_poll = 1;
    c.engine.max_poll = 1;
    std::vector<twin::server_model> s(1);
    s[0].p = {.forward = 30e-6, .back = 30e-6, .queue = 2e-6, .loss = 0.0};
    twin::world<8> w(c, s);
    double settle = -1;
    for (double t = 2; t <= 120; t += 2) {
      w.run(t, 1.0);
      const double e = w.engine().discipline().frequency_estimate() - 30e-6;
      if (std::fabs(e) >= 1e-6)
        settle = -1;
      else if (settle < 0)
        settle = t;
    }
    std::printf("poll 1, 2 us queueing, seed %llu: within 1 ppm from %.0f s\n",
                static_cast<unsigned long long>(seed), settle);
    CHECK(settle > 0 && settle <= 12 + 20);
  }
}

TEST_CASE("ntp twin: four servers, a 40 ppm clock 0.5 s off: bounds B1 to B4 (decision 0056)") {
  for (std::uint64_t seed = 1; seed <= seeds; ++seed) {
    twin::config c;
    c.seed = seed;
    twin::world<8> w(c, four_servers());
    w.run(12 * 3600);
    check_bounds("typical", w);
  }
}

TEST_CASE("ntp twin: a server 20 ms off is never a survivor, and the bounds hold (B5)") {
  for (std::uint64_t seed = 1; seed <= seeds; ++seed) {
    twin::config c;
    c.seed = seed;
    auto s = four_servers();
    s[3].bias = 0.020;
    twin::world<8> w(c, s);
    w.count_from(600);
    w.run(12 * 3600);
    // In the first seconds every interval is wide and the liar intersects: the first
    // step carries its share, which the first minutes take out.
    check_bounds("liar", w, {.within_1ms_by = 900});
    CHECK_EQ(w.chosen(3), 0u);
    CHECK(w.chosen(0) > 0 && w.chosen(1) > 0 && w.chosen(2) > 0);
  }
}

TEST_CASE("ntp twin: a server stepping 1 s is a falseticker; the clock does not step (B5)") {
  for (std::uint64_t seed = 1; seed <= seeds; ++seed) {
    twin::config c;
    c.seed = seed;
    auto s = four_servers();
    s[1].step_at = 4 * 3600;
    s[1].step_by = 1.0;
    twin::world<8> w(c, s);
    w.count_from(4 * 3600 + 30);
    w.run(12 * 3600);
    check_bounds("stepping server", w);
    // Never on a sample of its step (decision 0056 B5 as amended): for up to two polls
    // after it the popcorn suppressor holds the stepped samples back and the server's
    // filter keeps its last good choice, on which it may still survive (seed 4: ten
    // updates).
    CHECK_EQ(w.chosen_wrong(1), 0u);
    CHECK(w.engine().verdict_of(w.id(1)) == ntp::candidate::verdict::falseticker);
  }
}

TEST_CASE("ntp twin: with 30% loss each way the bounds hold, widened as B6 says") {
  for (std::uint64_t seed = 1; seed <= seeds; ++seed) {
    twin::config c;
    c.seed = seed;
    auto s = four_servers();
    for (auto& m : s)
      m.p.loss = 0.30;
    twin::world<8> w(c, s);
    w.run(12 * 3600);
    // Half the exchanges fail: the burst may not deliver the four samples the first
    // selection needs even with its lost requests made up for, so the step may wait for
    // the first polls (decision 0056 B6 as amended; seeds 1 to 12: the step at up to
    // 12 s, 1 ms from up to 560 s, up to 289 us from 30 minutes, the frequency within
    // 1e-6 from up to 1440 s).
    check_bounds(
        "30% loss", w,
        {.step_by = 300, .within_1ms_by = 900, .after_30 = 600e-6, .f_1 = 2000, .rms = 100e-6});
  }
}

// Unit tests of the filter, the selection and the discipline, and of the engine's rules
// the twin's bounds do not see (review P13T-6, P13T-4).
namespace {
ntp::instant day() {
  const auto l = ntp::leap_table::builtin();
  return *l.to_tai({timebase::days_from_civil(2026, 12, 11) * 86400, 0, false});
}
ntp::instant after(double s) { return day() + ntp::from_seconds(s); }
using kind = ntp::adjustment::kind;
} // namespace

TEST_CASE("ntp filter: the least-delay sample is chosen; jitter is the RMS difference from it") {
  ntp::clock_filter f;
  f.set_poll_hint(64);
  const double off[] = {0.003, 0.001, 0.002}, del[] = {0.030, 0.010, 0.020};
  for (int k = 0; k < 3; ++k)
    (void)f.add({off[k], del[k], 1e-6, after(64.0 * k)}, 1e-6);
  CHECK_EQ(f.offset(), 0.001);
  CHECK_EQ(f.delay(), 0.010);
  CHECK_EQ(f.valid_samples(), 3u);
  CHECK(std::abs(f.jitter() - std::sqrt((1e-6 + 4e-6) / 2)) < 1e-12);
}

TEST_CASE("ntp filter: moving the times by a step keeps every sample's age and dispersion") {
  ntp::clock_filter f;
  f.set_poll_hint(64);
  (void)f.add({0.001, 0.030, 1e-3, after(0)}, 1e-6);  // offsets alike: no popcorn hold
  (void)f.add({0.001, 0.010, 1e-3, after(64)}, 1e-6); // the least delay: chosen
  const double before = f.dispersion(after(128));
  const ntp::duration by = ntp::from_seconds(1e8); // about three years
  f.move_times(by);
  CHECK(f.time() == after(64) + by);               // the chosen sample's time
  CHECK_EQ(f.dispersion(after(128) + by), before); // grown from the update
  // A later sample of more delay: the chosen one stays, at its moved time, not new.
  const auto out = f.add({0.002, 0.020, 1e-3, after(128) + by}, 1e-6);
  CHECK(out.time == after(64) + by);
  CHECK(!out.fresh);
  CHECK_EQ(f.offset(), 0.001);
}

// A step after the clock was slewed is the system's last update, at the new time.
TEST_CASE("ntp engine: a step after slews is the last update, on the stepped clock") {
  xleave_rig<false, false> r(true);
  double t = 0;
  for (; t < 64 && r.eng.discipline().updates() == 0; t += 2)
    CHECK(r.exchange(t).what == ntp::verdict::accepted);
  REQUIRE(r.steps == 0u);
  REQUIRE(r.eng.discipline().updates() > 0u);
  r.server_error = 10.0; // persists past the stepout: stepped
  for (; t < 4000 && r.steps == 0; t += 64)
    (void)r.exchange(t);
  REQUIRE(r.steps == 1u);
  const double t4 = t - 64 + r.one_way + 1e-3 + r.late + r.one_way; // the step's reply
  const auto sys = r.eng.system(r.local(t4));
  REQUIRE(sys.since_update.has_value());
  CHECK(*sys.since_update >= 0.0);
  CHECK(*sys.since_update < 1.0);
}

TEST_CASE("ntp engine: after a step the frequency correction runs from the step, not over it") {
  xleave_rig<false, false> r(true);
  constexpr double drift = 20e-6; // the server gains on true time: a frequency to learn
  double t = 0;
  for (; t < 64 && r.eng.discipline().updates() == 0; t += 2) {
    r.server_error = drift * t;
    (void)r.exchange(t);
  }
  REQUIRE(r.eng.discipline().updates() > 0u);
  constexpr double jump = 100.0; // persists past the stepout: stepped
  for (; t < 4000 && r.steps == 0; t += 64) {
    r.server_error = drift * t + (r.eng.discipline().updates() > 4 ? jump : 0.0);
    (void)r.exchange(t);
  }
  REQUIRE(r.steps == 1u);
  const double fe = r.eng.discipline().frequency_error();
  REQUIRE(std::fabs(fe) > 1e-8); // learned before the step, kept by it
  const double t_step = t - 64 + r.one_way + 1e-3 + r.late + r.one_way; // the step's reply
  const ntp::instant stepped_at = r.local(t_step);
  // Two replies lost; the third request, finding three polls unanswered, moves the
  // filter's offset to its time with the frequency error (the engine's advance).
  for (int k = 0; k < 2; ++k, t += 64) {
    r.server_error = drift * t + jump;
    r.lose_next_reply = true;
    (void)r.exchange(t);
  }
  const double before = r.eng.filter(r.id).offset();
  const ntp::instant t1 = r.local(t);
  REQUIRE(r.eng.request(r.id, t1, r.leaps).has_value());
  const double moved = r.eng.filter(r.id).offset() - before;
  const double expected = -fe * ntp::to_seconds(t1 - stepped_at);
  std::printf("frequency error %.3g; moved %.3g s, expected %.3g s\n", fe, moved, expected);
  // Measured over the step's span too, it would move by the frequency error times the step.
  CHECK(std::fabs(moved - expected) < std::fabs(fe) * jump / 10);
}

TEST_CASE("ntp filter: a large departure soon after the last output waits (popcorn)") {
  ntp::clock_filter f;
  f.set_poll_hint(64);
  for (int k = 0; k < 4; ++k)
    (void)f.add({k % 2 == 0 ? 1e-6 : -1e-6, 0.010, 1e-6, after(64.0 * k)}, 1e-6);
  REQUIRE(std::abs(f.offset()) <= 1e-6);
  // Less delay, so the new choice, but 500 us away within two polls: held.
  const auto out = f.add({0.0005, 0.009, 1e-6, after(64.0 * 4)}, 1e-6);
  CHECK(!out.fresh);
  CHECK(std::abs(f.offset()) <= 1e-6);
  CHECK_EQ(f.spikes(), 1u);
  // Confirmed by the next: the jitter now includes it, and it is taken.
  const auto next = f.add({0.0005, 0.009, 1e-6, after(64.0 * 5)}, 1e-6);
  CHECK(next.fresh);
  CHECK_EQ(f.offset(), 0.0005);
}

TEST_CASE("ntp select: a source outside the others' intersection is a falseticker") {
  std::array<ntp::candidate, 4> c{{{0.0010, 1e-4, 0.01, 1},
                                   {0.0012, 1e-4, 0.01, 1},
                                   {0.0009, 1e-4, 0.01, 1},
                                   {0.5000, 1e-4, 0.01, 1}}};
  const auto s = ntp::select_sources<4>(c);
  REQUIRE(s.ok);
  CHECK_EQ(s.truechimers, 3u);
  CHECK(c[3].result == ntp::candidate::verdict::falseticker);
  CHECK(c[0].result != ntp::candidate::verdict::falseticker);
  CHECK(s.offset > 0.0008 && s.offset < 0.0013);
}

TEST_CASE("ntp discipline: past the initial steps an offset over STEPT steps after the stepout") {
  ntp::clock_discipline d(ntp::discipline_config{.initial_steps = 0});
  CHECK(d.update(day(), 0.001, 1e-8, 64).what == kind::slewed);
  CHECK(d.update(after(64), 0.2, 1e-8, 64).what == kind::held);
  CHECK(d.update(after(64 + 899), 0.2, 1e-8, 64).what == kind::held); // not yet 900 s
  const auto a = d.update(after(64 + 900), 0.2, 1e-8, 64);
  CHECK(a.what == kind::stepped);
  CHECK_EQ(a.step, 0.2);
  CHECK_EQ(d.steps(), 1u);
}

TEST_CASE("ntp discipline: an offset over PANICT is refused, then and after the stepout") {
  ntp::clock_discipline d(ntp::discipline_config{.initial_steps = 0});
  CHECK(d.update(day(), 0.001, 1e-8, 64).what == kind::slewed);
  const double f = d.frequency();
  CHECK(d.update(after(64), 2000.0, 1e-8, 64).what == kind::refused);
  CHECK(d.update(after(64 + 1000), 2000.0, 1e-8, 64).what == kind::refused);
  CHECK_EQ(d.refusals(), 2u);
  CHECK_EQ(d.steps(), 0u);
  CHECK_EQ(d.frequency(), f);
}

TEST_CASE("ntp discipline: a spike is held; three in a row re-open the phase and are taken") {
  ntp::clock_discipline d;
  for (int k = 0; k < 50; ++k)
    REQUIRE(d.update(after(16.0 * k), 0.0, 1e-10, 16).what == kind::slewed);
  // 5 ms against a time error known to some microseconds: far outside the gate.
  CHECK(d.update(after(16.0 * 50), 0.005, 1e-10, 16).what == kind::held);
  CHECK(d.update(after(16.0 * 51), 0.005, 1e-10, 16).what == kind::held);
  CHECK(d.update(after(16.0 * 52), 0.005, 1e-10, 16).what == kind::slewed);
  CHECK_EQ(d.held(), 2u);
}

// A server whose reference ID is the client's own (RFC 5905 13: it is synchronized to us)
// would close a timing loop: never a candidate.
TEST_CASE("ntp engine: a server synchronized to us (a loop) is never selected") {
  for (bool loop : {false, true}) {
    xleave_rig<false, false> r(true);
    r.scfg.burst = 64;
    r.sc.reference_id = 0x0a000002u;
    if (loop)
      r.eng.set_own_reference_id(0x0a000002u);
    for (int k = 0; k < 8; ++k)
      CHECK(r.exchange(2.0 * k).what == ntp::verdict::accepted);
    if (loop) {
      CHECK_EQ(r.eng.discipline().updates(), 0u);
      CHECK(r.eng.verdict_of(r.id) == ntp::candidate::verdict::falseticker);
    } else {
      CHECK(r.eng.discipline().updates() > 0u); // the control
    }
  }
}

// RFC 5905 9.2: an unsynchronized server (leap 3, stratum 16) is not a candidate until it
// is synchronized again, though the other sources' selections still run.
TEST_CASE("ntp engine: an unsynchronized reply makes its source unfit for the others' selection") {
  xleave_rig<false, false> r(true);
  r.scfg.burst = 64;
  const std::size_t other = *r.eng.add();
  double t = 0;
  for (int k = 0; k < 6; ++k, t += 2) {
    CHECK(r.exchange(t, r.id).what == ntp::verdict::accepted);
    CHECK(r.exchange(t + 1, other).what == ntp::verdict::accepted);
  }
  REQUIRE(r.eng.verdict_of(other) != ntp::candidate::verdict::falseticker);
  r.sc.synchronized = false;
  CHECK(r.exchange(t + 1, other).what == ntp::verdict::unsynchronized);
  r.sc.synchronized = true;
  CHECK(r.exchange(t + 2, r.id).what == ntp::verdict::accepted); // a selection runs
  CHECK(r.eng.verdict_of(other) == ntp::candidate::verdict::falseticker);
  CHECK(r.eng.verdict_of(r.id) != ntp::candidate::verdict::falseticker);
}

// RFC 5905 13 (A.5.2): after `unreach_polls` polls with nothing reachable its poll
// lengthens, one step per further unanswered poll, to max_poll.
TEST_CASE("ntp engine: an unreachable server is polled less often") {
  xleave_rig<false, false> r;
  for (int k = 0; k < 4; ++k) // the burst, answered
    CHECK(r.exchange(2.0 * k).what == ntp::verdict::accepted);
  REQUIRE(r.eng.interval(r.id) == 64.0);
  double t = 8;
  for (int k = 0; k < 20; ++k) { // unanswered
    REQUIRE(r.eng.request(r.id, r.local(t), r.leaps).has_value());
    t += r.eng.interval(r.id);
  }
  CHECK(r.eng.interval(r.id) > 64.0);
  CHECK(r.eng.interval(r.id) <= 1024.0);
}

// P13T-4: a sample the clock filter does not take (held as a popcorn spike, or invalid)
// selects but never reaches the discipline.
TEST_CASE("ntp engine: samples the filter held back or ignored do not reach the discipline") {
  xleave_rig<false, false> r(true);
  r.scfg.burst = 64;
  double t = 0;
  for (int k = 0; k < 8; ++k, t += 2) { // +-2 us: some jitter, which arms the suppressor
    r.server_error = k % 2 == 0 ? 2e-6 : -2e-6;
    CHECK(r.exchange(t).what == ntp::verdict::accepted);
  }
  const auto updates = r.eng.discipline().updates(), held = r.eng.discipline().held();
  REQUIRE(updates > 0u);
  // A 5 ms departure within two polls, on the least delay so the filter would choose it:
  // the popcorn suppressor holds it. (A sample that is not the filter's choice reaches
  // the discipline weighted by its excess delay, decision 0056; this one would not be.)
  r.server_error = 0.005;
  r.one_way = 0.0009;
  CHECK(r.exchange(t).what == ntp::verdict::accepted);
  CHECK_EQ(r.eng.filter(r.id).spikes(), 1u);
  CHECK_EQ(r.eng.discipline().updates(), updates);
  CHECK_EQ(r.eng.discipline().held(), held);
  // A reply whose precision is +127: a dispersion the filter does not take.
  r.server_error = 0.0;
  r.one_way = 0.001;
  r.sc.precision = 127;
  CHECK(r.exchange(t + 2).what == ntp::verdict::accepted);
  CHECK_EQ(r.eng.discipline().updates(), updates);
  CHECK_EQ(r.eng.discipline().held(), held);
}

TEST_CASE("ntp discipline: valid refuses each setting the filter or the steering cannot use") {
  using dc = ntp::discipline_config;
  CHECK(dc{}.valid());
  CHECK(dc{.stepout = 0.0}.valid()); // step as soon as the threshold is crossed
  const double nan = std::numeric_limits<double>::quiet_NaN();
  const double inf = std::numeric_limits<double>::infinity();
  CHECK(!dc{.noise = {.r = 0.0, .q1 = -1e-18, .q2 = 1e-17, .q3 = 0.0}}.valid());
  CHECK(!dc{.noise = {.r = 0.0, .q1 = 1e-18, .q2 = nan, .q3 = 0.0}}.valid());
  CHECK(!dc{.initial_frequency_sigma = 0.0}.valid());
  CHECK(!dc{.step_threshold = inf}.valid());
  CHECK(!dc{.stepout = -1.0}.valid());
  CHECK(!dc{.panic_threshold = 0.1}.valid()); // under the step threshold
  CHECK(!dc{.max_frequency = -500e-6}.valid());
  CHECK(!dc{.max_frequency = inf}.valid());
  CHECK(!dc{.time_constant_polls = nan}.valid());
  CHECK(!dc{.min_time_constant = 0.0}.valid());
  CHECK(!dc{.min_time_constant = 100.0, .max_time_constant = 10.0}.valid());
  CHECK(!dc{.gate = 0.0}.valid());
  CHECK(!dc{.max_holds = 0}.valid());
  CHECK(!dc{.min_variance = 0.0}.valid());
}

TEST_CASE("ntp discipline: one built with an invalid config refuses every update") {
  ntp::clock_discipline d(ntp::discipline_config{.gate = 0.0});
  const auto a = d.update(day(), 0.001, 1e-8, 64);
  CHECK(a.what == kind::refused);
  CHECK_EQ(a.frequency, 0.0);
  CHECK(!d.started());
  CHECK_EQ(d.refusals(), 1u);
  CHECK(d.update(after(64), 0.2, 1e-8, 64).what == kind::refused);
  CHECK_EQ(d.steps(), 0u);
  CHECK_EQ(d.updates(), 0u);
}

TEST_CASE("ntp engine: valid refuses polls out of order or past MAXPOLL and empty settings") {
  using ec = ntp::engine_config;
  const random::key k{1, 2};
  CHECK(ec{.seed = k}.valid());
  CHECK(ec{.seed = k, .min_poll = 1, .max_poll = 1}.valid());
  CHECK(!ec{.seed = k, .discipline = {.max_holds = 0}}.valid());
  CHECK(!ec{.seed = k, .min_poll = -1}.valid());
  CHECK(!ec{.seed = k, .min_poll = 8, .max_poll = 7}.valid());
  CHECK(!ec{.seed = k, .max_poll = ec::max_poll_limit + 1}.valid());
  CHECK(!ec{.seed = k, .burst_interval = 0.0}.valid());
  CHECK(!ec{.seed = k, .unreach_polls = 0}.valid());
  CHECK(!ec{.seed = k, .min_sources = 0}.valid());
  CHECK(!ec{.seed = k, .bias_frequency_sigma = -1.0}.valid());
  CHECK(!ec{.seed = k, .poll_frequency_sigma = std::numeric_limits<double>::infinity()}.valid());
}

TEST_CASE("ntp engine: one built with an invalid config adds no association") {
  ntp::engine<4> bad(ntp::engine_config{.seed = random::key{1, 2}, .min_poll = 8, .max_poll = 7});
  CHECK(!bad.add().has_value());
  ntp::engine<4> good(ntp::engine_config{.seed = random::key{1, 2}});
  CHECK(good.add().has_value());
}
