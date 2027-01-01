// RFC 9002's numbers alone: the RTT estimator (5), the PTO and loss delays (6), and
// NewReno (7, Appendix B): slow start, one reduction per recovery period, congestion
// avoidance, app-limited growth, persistent congestion, and saturation.
#include <vtr/quic/recovery.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::quic;

namespace {
constexpr duration ms(std::int64_t v) { return time::milliseconds(v); }
const instant t0{1'000'000'000};
} // namespace

TEST_CASE("quic rtt: the first sample sets smoothed and variance (5.3)") {
  rtt_estimator r;
  CHECK(!r.has_sample());
  CHECK(r.smoothed() == ms(333));
  CHECK(r.pto_base() == ms(333) + ms(333) / 2 * 4); // 333 + 4 * 166.5
  r.update(ms(100), ms(10), ms(25), false, t0);
  CHECK(r.has_sample());
  CHECK(r.first_sample() == t0);
  CHECK(r.min() == ms(100));
  CHECK(r.smoothed() == ms(100)); // the first sample ignores ack_delay
  CHECK(r.variance() == ms(50));
  CHECK(r.pto_base() == ms(100) + ms(200));
  CHECK(r.loss_delay() == ms(100) * 9 / 8);
}

TEST_CASE("quic rtt: ack_delay is subtracted only above min_rtt, limited once confirmed") {
  rtt_estimator r;
  r.update(ms(100), duration::zero(), ms(25), true, t0);
  // 140 ms with 30 ms delay, confirmed: the delay is limited to max_ack_delay (25 ms):
  // adjusted 115; smoothed = 7/8 * 100 + 1/8 * 115.
  r.update(ms(140), ms(30), ms(25), true, t0);
  CHECK(r.latest() == ms(140));
  CHECK(r.min() == ms(100));
  CHECK(r.smoothed() == (ms(100) * 7 + ms(115)) / 8);
  // Not confirmed: the whole delay is used.
  rtt_estimator u;
  u.update(ms(100), duration::zero(), ms(25), false, t0);
  u.update(ms(140), ms(30), ms(25), false, t0);
  CHECK(u.smoothed() == (ms(100) * 7 + ms(110)) / 8);
  // A delay that would take the sample below min_rtt is not subtracted.
  rtt_estimator v;
  v.update(ms(100), duration::zero(), ms(25), true, t0);
  v.update(ms(105), ms(20), ms(25), true, t0);
  CHECK(v.smoothed() == (ms(100) * 7 + ms(105)) / 8);
  // min_rtt takes the raw sample, without the delay.
  v.update(ms(90), ms(20), ms(25), true, t0);
  CHECK(v.min() == ms(90));
}

TEST_CASE("quic rtt: the loss delay is at least the granularity (6.1.2)") {
  rtt_estimator r;
  r.update(time::microseconds(100), duration::zero(), ms(25), true, t0);
  CHECK(r.loss_delay() == granularity);
  CHECK(r.pto_base() >= time::microseconds(100) + granularity);
}

TEST_CASE("quic new_reno: initial window, slow start, one reduction per recovery period") {
  new_reno cc(1200);
  CHECK_EQ(cc.window(), 12000u); // min(10 * 1200, max(14720, 2 * 1200))
  CHECK_EQ(cc.minimum_window(), 2400u);
  new_reno big(1500);
  CHECK_EQ(big.window(), 14720u);
  // Slow start: each acknowledged byte grows the window by one.
  cc.on_sent(1200);
  cc.on_acked(1200, t0, false);
  CHECK_EQ(cc.window(), 13200u);
  CHECK_EQ(cc.in_flight(), 0u);
  // A loss: half the window, ssthresh set, recovery starts now.
  for (int i = 0; i < 4; ++i)
    cc.on_sent(1200);
  cc.on_lost(1200);
  cc.on_congestion_event(t0 + ms(10), t0 + ms(50));
  CHECK_EQ(cc.window(), 6600u);
  CHECK_EQ(cc.ssthresh(), 6600u);
  CHECK(cc.in_recovery(t0 + ms(20)));
  // A second loss of a packet sent before recovery began: no further reduction.
  cc.on_lost(1200);
  cc.on_congestion_event(t0 + ms(30), t0 + ms(60));
  CHECK_EQ(cc.window(), 6600u);
  // ACKs of packets sent before recovery do not grow the window.
  cc.on_acked(1200, t0 + ms(40), false);
  CHECK_EQ(cc.window(), 6600u);
  // A loss of a packet sent after recovery began: a new reduction.
  cc.on_sent(1200);
  cc.on_lost(1200);
  cc.on_congestion_event(t0 + ms(70), t0 + ms(100));
  CHECK_EQ(cc.window(), 3300u);
  // Never below the minimum.
  cc.on_sent(1200);
  cc.on_lost(1200);
  cc.on_congestion_event(t0 + ms(200), t0 + ms(300));
  CHECK_EQ(cc.window(), 2400u);
}

TEST_CASE("quic new_reno: congestion avoidance adds one datagram per window acknowledged") {
  new_reno cc(1200);
  cc.on_sent(1200);
  cc.on_lost(1200);
  cc.on_congestion_event(t0, t0 + ms(10)); // window 6000, ssthresh 6000
  REQUIRE(cc.window() == 6000u);
  const std::uint64_t w = cc.window();
  // A window's worth of ACKs of packets sent after recovery: +1200.
  for (int i = 0; i < 5; ++i) {
    cc.on_sent(1200);
    cc.on_acked(1200, t0 + ms(20), false);
  }
  CHECK_EQ(cc.window(), w + 1200);
}

TEST_CASE("quic new_reno: with datagrams of another size the window stays, and its steps and "
          "minimum follow (RFC 8899 3)") {
  new_reno cc(1200);
  cc.on_sent(1200);
  cc.on_lost(1200);
  cc.on_congestion_event(t0, t0 + ms(10)); // window 6000, ssthresh 6000
  cc.on_sent(1000);
  cc.set_datagram(1444);
  CHECK_EQ(cc.window(), 6000u);
  CHECK_EQ(cc.ssthresh(), 6000u);
  CHECK_EQ(cc.in_flight(), 1000u);
  CHECK_EQ(cc.minimum_window(), 2888u);
  for (int i = 0; i < 6; ++i) {
    cc.on_sent(1000);
    cc.on_acked(1000, t0 + ms(20), false);
  }
  CHECK_EQ(cc.window(), 7444u);
}

TEST_CASE("quic new_reno: app-limited ACKs do not grow the window (7.8)") {
  new_reno cc(1200);
  cc.on_sent(1200);
  cc.on_acked(1200, t0, true);
  CHECK_EQ(cc.window(), 12000u);
}

TEST_CASE("quic new_reno: persistent congestion collapses to the minimum (7.6.2)") {
  new_reno cc(1200);
  cc.on_persistent_congestion();
  CHECK_EQ(cc.window(), cc.minimum_window());
}

TEST_CASE("quic new_reno: discarded bytes leave flight without growth; nothing underflows") {
  new_reno cc(1200);
  cc.on_sent(1000);
  cc.on_discarded(1000);
  CHECK_EQ(cc.in_flight(), 0u);
  CHECK_EQ(cc.window(), 12000u);
  cc.on_discarded(500); // more than in flight
  CHECK_EQ(cc.in_flight(), 0u);
  cc.on_acked(500, t0, false);
  CHECK_EQ(cc.in_flight(), 0u);
  CHECK_EQ(cc.available(), cc.window());
}
