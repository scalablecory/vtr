// Sweeps over the moments of a scenario on a simulated network (sim_network.hpp): what a
// protocol's `run` does when it is stopped, or when something happens to it, at every moment
// and not at one that a test picked.
//
//   sweep_stops(make, plan):  at each moment stop the run, wait until it has ended, look at
//                             what it left behind, then run the same object again and look
//                             whether it does its work.
//   sweep_events(make, plan, event):  at each moment let `event(world)` happen, then look
//                             whether the run does its work, stop it and look at what it left.
//
// `make()` gives an owning pointer (std::unique_ptr) to a new world for each moment. A world has
//
//   auto& network();                      // a basic_sim_network
//   task<void> run(io::cancel_token);     // the run under test, the same object each time
//   std::string left();                   // what is left after a run, at the host and at the
//                                         // peer, or "": look at both
//   std::string works();                  // why the run does not do its work, or ""
//   std::size_t peer_timers();            // optional: how many timers its peers may have armed
//                                         // since the run began (0 without it)
//
// The step should be shorter than the shortest wait of the protocol, and the length should reach
// past the state it settles in. Give the link a latency longer than the step: then each message
// is on its way at some of the moments. A run that has not ended is never run again: a stop may
// take as long as `bound` allows. A timer that a stopped run leaves armed is a failure. After a
// failure a run gets another hour of the network's time to end; if it has not, its world is not
// destroyed.
#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <utility>
#include <vtr/coro/task.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/time/time.hpp>

namespace vtr::net::testing {

// Which moments a sweep takes, and what it allows a run.
struct sweep_plan {
  time::duration length;                           // the moments go from 0 to here
  time::duration step;                             // this far apart
  time::duration bound = time::milliseconds(100);  // the longest a stopped run may take to end
  time::duration settle = time::seconds(30);       // what the run gets before works() is asked
  time::duration arrival = time::milliseconds(10); // what it sent last gets, before left()
};

// What a sweep found.
struct sweep_result {
  std::size_t moments = 0;     // those swept without a failure
  time::duration slowest = {}; // the longest that a stopped run took to end
  std::string failure;         // the first failure and its moment, or "": the sweep ends there
};

namespace detail {

// A run of a world, with what it needs to outlive a run that hangs.
struct swept_run {
  io::cancel_source stop;
  bool ended = false, threw = false;
  std::size_t timers = 0; // those of the network's executor before the run
};

template <class World>
task<void> watch_run(World& world, swept_run& state) {
  try {
    co_await world.run(state.stop.token());
  } catch (...) {
    state.threw = true;
  }
  state.ended = true;
}

template <class Network>
void run_for(Network& network, time::duration span) {
  const time::instant until = network.w.now() + span;
  network.w.at(until, [] {}); // or the clock would jump past it to the next event
  (void)network.run_until([&] { return network.w.now() >= until; }, span + time::seconds(1));
}

// The world of one moment and its latest run, on the heap for the run that hangs.
template <class Owner>
struct swept_moment {
  Owner world;
  std::optional<swept_run> run = {}; // replaced only after it has ended
  void start() {
    run.emplace().timers = world->network().ex.armed_timers();
    world->network().ex.spawn(watch_run(*world, *run));
  }
};

// Why a run that was not stopped is over, or "".
inline std::string over(const swept_run& state) {
  if (state.threw)
    return "the run ended with an exception";
  return state.ended ? "the run ended before its stop" : "";
}

// Gives the run its time and asks for its work; what was wrong, or "".
template <class World>
std::string settled(World& world, const swept_run& state, const sweep_plan& plan) {
  run_for(world.network(), plan.settle);
  std::string wrong = over(state);
  return wrong.empty() ? world.works() : wrong;
}

// Stops the run and waits for its end; what was wrong, or "".
template <class World>
std::string end_run(World& world, swept_run& state, const sweep_plan& plan,
                    time::duration& slowest) {
  auto& network = world.network();
  if (std::string wrong = over(state); !wrong.empty())
    return wrong;
  const time::instant stopped = network.w.now();
  state.stop.request_cancel();
  // Past the bound no more than a second, so that a run a little late is told from a hang.
  if (!network.run_until([&] { return state.ended; }, plan.bound + time::seconds(1)))
    return "a stopped run has not ended";
  const time::duration took = network.w.now() - stopped;
  slowest = took > slowest ? took : slowest;
  if (took > plan.bound)
    return "a stopped run ended later than its bound";
  if (state.threw)
    return "a stopped run ended with an exception";
  run_for(network, plan.arrival);
  std::size_t allowed = state.timers;
  if constexpr (requires { world.peer_timers(); })
    allowed += world.peer_timers();
  if (network.ex.armed_timers() > allowed)
    return "a timer is still armed";
  return world.left();
}

inline std::string at_moment(time::duration moment, const char* when, const std::string& what) {
  return "at " + std::to_string(moment.ns / 1'000'000) + " ms, " + when + ": " + what;
}

// The sweep over `at(swept, moment, slowest)`, which gives what was wrong.
template <class Make, class At>
sweep_result sweep(Make& make, const sweep_plan& plan, At&& at) {
  sweep_result result;
  for (time::duration moment{}; moment <= plan.length; moment = moment + plan.step) {
    auto* swept = new swept_moment<decltype(make())>{make()};
    swept->start();
    run_for(swept->world->network(), moment);
    result.failure = at(*swept, moment, result.slowest);
    if (result.failure.empty()) {
      ++result.moments;
      delete swept;
      continue;
    }
    swept->run->stop.request_cancel();
    if (swept->world->network().run_until([&] { return swept->run->ended; }, time::seconds(3600)))
      delete swept; // or its coroutine is alive (this header's comment)
    break;
  }
  return result;
}

} // namespace detail

// Stops the run at each moment, then runs the same object again (this header's comment).
template <class Make>
sweep_result sweep_stops(Make&& make, const sweep_plan& plan) {
  return detail::sweep(make, plan, [&](auto& swept, auto moment, auto& slowest) {
    std::string wrong = detail::end_run(*swept.world, *swept.run, plan, slowest);
    if (!wrong.empty())
      return detail::at_moment(moment, "the first run", wrong);
    swept.start();
    wrong = detail::settled(*swept.world, *swept.run, plan);
    if (wrong.empty())
      wrong = detail::end_run(*swept.world, *swept.run, plan, slowest);
    return wrong.empty() ? wrong : detail::at_moment(moment, "the second run", wrong);
  });
}

// Lets `event(world)` happen at each moment of the run (this header's comment).
template <class Make, class Event>
sweep_result sweep_events(Make&& make, const sweep_plan& plan, Event&& event) {
  return detail::sweep(make, plan, [&](auto& swept, auto moment, auto& slowest) {
    event(*swept.world);
    std::string wrong = detail::settled(*swept.world, *swept.run, plan);
    if (wrong.empty())
      wrong = detail::end_run(*swept.world, *swept.run, plan, slowest);
    return wrong.empty() ? wrong : detail::at_moment(moment, "after the event", wrong);
  });
}

} // namespace vtr::net::testing
