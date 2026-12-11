// The full NTP client: the clock filter, selection, clustering and combining, the
// discipline, and the engine against its simulated twin (decision 0046's criteria).
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <vector>

#include <vtr/ntp/engine.hpp>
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

// Decision 0046's bounds on a 12-hour record. The scenarios widen some (B5, B6).
struct limits {
  double step_by = 10;        // B1: the one step within (s)
  double within_1ms_by = 300; // B2: |TE| < 1 ms from (s)
  double after_30 = 400e-6;   // B2: largest |TE| from 30 minutes on (s)
  double rms = 50e-6;         // B4
};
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
  CHECK(f_1 <= 1500);
  CHECK(f_2 <= 3600);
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
  ntp::instant tai_now() const { return now; }
  ntp::server_status status() const { return {.synchronized = true, .stratum = 1}; }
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
  // min_sources above the count: the discipline never runs, so the filter keeps raw offsets.
  ntp::engine_config ecfg{.seed = random::key{5, 6}, .min_sources = 99};
  ntp::engine<4, ClientInterleaved> eng{ecfg};
  std::size_t id = *eng.add();
  io::ipv4_endpoint client{io::ipv4_address::from_octets(10, 0, 0, 2), 40000};
  double late = 100e-6, behind = 0.010, one_way = 0.001;
  bool lose_next_reply = false;

  ntp::instant at(double t) const { return base + ntp::from_seconds(t); }
  // One exchange starting at true time t; returns the outcome (ignore when lost).
  ntp::reply_outcome exchange(double t) {
    auto rq = eng.request(id, at(t - behind), leaps);
    REQUIRE(rq.has_value());
    eng.transmitted(id, at(t - behind));
    std::array<std::byte, ntp::packet_size> wire{}, out{};
    ntp::encode(*rq, wire);
    const double t2 = t + one_way, t3 = t2 + 1e-3; // stamped; leaves at t3 + late
    sc.now = at(t3);
    const std::size_t n = srv.respond(wire, client, at(t2), at(t3), out);
    REQUIRE(n == ntp::packet_size);
    srv.transmitted(client, at(t3 + late));
    if (lose_next_reply) {
      lose_next_reply = false;
      return {};
    }
    const auto reply = ntp::decode(out);
    return eng.reply(id, *reply, at(t3 + late + one_way - behind), leaps);
  }
};
} // namespace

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

TEST_CASE("ntp twin: four servers, a 40 ppm clock 0.5 s off: bounds B1 to B4 (decision 0046)") {
  for (std::uint64_t seed : {1, 2, 3}) {
    twin::config c;
    c.seed = seed;
    twin::world<8> w(c, four_servers());
    w.run(12 * 3600);
    check_bounds("typical", w);
  }
}

TEST_CASE("ntp twin: a server 20 ms off is never a survivor, and the bounds hold (B5)") {
  for (std::uint64_t seed : {4, 5}) {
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
  twin::config c;
  c.seed = 6;
  auto s = four_servers();
  s[1].step_at = 4 * 3600;
  s[1].step_by = 1.0;
  twin::world<8> w(c, s);
  w.count_from(4 * 3600 + 30);
  w.run(12 * 3600);
  check_bounds("stepping server", w);
  CHECK_EQ(w.chosen(1), 0u);
  CHECK(w.engine().verdict_of(w.id(1)) == ntp::candidate::verdict::falseticker);
}

TEST_CASE("ntp twin: with 30% loss each way the bounds hold, widened as B6 says") {
  for (std::uint64_t seed : {7, 8}) {
    twin::config c;
    c.seed = seed;
    auto s = four_servers();
    for (auto& m : s)
      m.p.loss = 0.30;
    twin::world<8> w(c, s);
    w.run(12 * 3600);
    // Half the exchanges fail: the burst may not deliver the four samples the first
    // selection needs, so the step may wait for the first polls.
    check_bounds("30% loss", w, {.step_by = 150, .within_1ms_by = 600, .rms = 100e-6});
  }
}
