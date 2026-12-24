// The sweeps of vtr/net/testing/stop_sweep.hpp over a toy: a run that takes a lease from a
// peer after a second, holds it, and gives it back at a stop, with a fault in one of its
// states. Each fault is found, at its moment.
#include <memory>
#include <string>
#include <vtr/exec/executor.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/net/testing/sim_network.hpp>
#include <vtr/net/testing/stop_sweep.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::time;
using net::testing::sweep_events;
using net::testing::sweep_plan;
using net::testing::sweep_result;
using net::testing::sweep_stops;

namespace {

enum class fault {
  none,
  leaves_lease,   // a stop in the 300 ms after the lease, half a second before its use, leaves it
  silent_rerun,   // a second run after one that held the lease does nothing
  late_end,       // a stop while it holds the lease takes 300 ms
  hangs,          // a stop while it asks is not heard
  throws,         // it throws once it has the lease
  ends_alone,     // it returns once it has the lease
  deaf_to_events, // an event before the lease is lost
  leaves_timer,   // a stop while it holds the lease leaves a timer armed
};

struct toy_world {
  explicit toy_world(fault f, bool peer_waits = false) : wrong(f), peer_has_timer(peer_waits) {
    if (peer_waits)
      net.w.at(instant{} + milliseconds(50), [this] { net.ex.arm(peer, instant::max()); });
  }
  toy_world(const toy_world&) = delete;
  toy_world& operator=(const toy_world&) = delete;
  ~toy_world() {
    net.ex.disarm(late);
    net.ex.disarm(peer);
  }
  net::testing::sim_network& network() { return net; }
  std::size_t peer_timers() const { return peer_has_timer ? 1 : 0; }
  std::string left() const { return at_peer ? "the peer holds a lease" : ""; }
  std::string works() const { return in_use ? "" : "no lease is in use"; }

  task<void> run(io::cancel_token stop) {
    if (wrong == fault::silent_rerun && had) {
      co_await io::pause_until(net.ex, instant::max(), stop);
      co_return;
    }
    if (wrong == fault::hangs)
      co_await io::pause_until(net.ex, net.ex.now() + seconds(90), {});
    co_await io::pause_until(net.ex, net.ex.now() + seconds(1), stop);
    if (stop.requested())
      co_return;
    at_peer = true;
    if (wrong == fault::throws)
      raise<io_failure>(errc::io_failure);
    if (wrong == fault::ends_alone)
      co_return;
    const instant taken = net.ex.now();
    co_await io::pause_until(net.ex, taken + milliseconds(500), stop); // checks it
    if (stop.requested() && wrong == fault::leaves_lease &&
        net.ex.now() - taken < milliseconds(300))
      co_return;
    if (!stop.requested()) {
      in_use = had = !dropped || wrong != fault::deaf_to_events;
      co_await io::pause_until(net.ex, instant::max(), stop);
    }
    if (wrong == fault::late_end && in_use)
      co_await io::pause_until(net.ex, net.ex.now() + milliseconds(300), {});
    if (wrong == fault::leaves_timer && in_use)
      net.ex.arm(late, instant::max());
    in_use = at_peer = false;
  }

  net::testing::sim_network net{1};
  exec::timer late, peer;
  fault wrong;
  bool peer_has_timer; // from 50 ms on

  bool at_peer = false, in_use = false, had = false, dropped = false;
};

constexpr sweep_plan plan{.length = seconds(3), .step = milliseconds(100), .settle = seconds(5)};

sweep_result stops(fault f) {
  return sweep_stops([f] { return std::make_unique<toy_world>(f); }, plan);
}

} // namespace

TEST_CASE("stop sweep: a run that gives everything back and starts anew passes at each moment") {
  const sweep_result r = stops(fault::none);
  CHECK_EQ(r.failure, std::string());
  CHECK_EQ(r.moments, std::size_t{31}); // 0 to 3 s, both included
  CHECK(r.slowest <= milliseconds(1));
}

TEST_CASE("stop sweep: a lease left at the peer is found at the first moment that leaves it") {
  const sweep_result r = stops(fault::leaves_lease);
  CHECK_EQ(r.failure, std::string("at 1100 ms, the first run: the peer holds a lease"));
  CHECK_EQ(r.moments, std::size_t{11});
}

TEST_CASE("stop sweep: a second run that does nothing is found") {
  CHECK_EQ(stops(fault::silent_rerun).failure,
           std::string("at 1600 ms, the second run: no lease is in use"));
}

TEST_CASE("stop sweep: a run that ends later than its bound is found, and its time given") {
  const sweep_result r = stops(fault::late_end);
  CHECK_EQ(r.failure,
           std::string("at 0 ms, the second run: a stopped run ended later than its bound"));
  CHECK(r.slowest >= milliseconds(300));
  // With a bound that allows it, the second run waits for the first one's end.
  sweep_plan patient = plan;
  patient.bound = milliseconds(300);
  const sweep_result allowed =
      sweep_stops([] { return std::make_unique<toy_world>(fault::late_end); }, patient);
  CHECK_EQ(allowed.failure, std::string());
}

TEST_CASE("stop sweep: a timer that a stopped run leaves armed is found, and a peer's is not taken "
          "for one") {
  CHECK_EQ(stops(fault::leaves_timer).failure,
           std::string("at 0 ms, the second run: a timer is still armed"));
  CHECK_EQ(sweep_stops([] { return std::make_unique<toy_world>(fault::none, true); }, plan).failure,
           std::string());
}

TEST_CASE("stop sweep: a run that does not hear its stop is found") {
  CHECK_EQ(stops(fault::hangs).failure,
           std::string("at 0 ms, the first run: a stopped run has not ended"));
}

TEST_CASE("stop sweep: a run that throws or returns before its stop is found") {
  CHECK_EQ(stops(fault::throws).failure,
           std::string("at 0 ms, the second run: the run ended with an exception"));
  CHECK_EQ(stops(fault::ends_alone).failure,
           std::string("at 0 ms, the second run: the run ended before its stop"));
}

TEST_CASE("stop sweep: an event that the run does not take in is found at its moment") {
  const auto drop = [](toy_world& w) { w.dropped = true; };
  const auto make = [](fault f) { return [f] { return std::make_unique<toy_world>(f); }; };
  CHECK_EQ(sweep_events(make(fault::none), plan, drop).failure, std::string());
  CHECK_EQ(sweep_events(make(fault::deaf_to_events), plan, drop).failure,
           std::string("at 0 ms, after the event: no lease is in use"));
}
