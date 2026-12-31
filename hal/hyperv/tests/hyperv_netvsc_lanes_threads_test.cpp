// The driver with a channel for each core, with a real thread for each core: what two cores do at
// the same moment. Each case is about two of them that touch one thing, and moves the one past
// the other over many rounds; its twin in a fixed order is in hyperv_netvsc_lanes_test.cpp or
// hyperv_netvsc_lanes_end_test.cpp. On linux-tsan a race is a failure, and on every preset a ring
// that is missing.
#include "threads_fixture.hpp"

#include <algorithm>
#include <cstdint>
#include <string>
#include <vtr/testing/testing.hpp>

namespace {
using model::threads_fixture;
using vtr::task;
using vtr::hyperv::error;
using vtr::hyperv::lane_state;

const std::string ok = "ok";
// The rounds of a case, and as many as it may take until it met both orders.
constexpr std::uint32_t rounds = 24, rounds_max = 400;

task<void> starts_and_stops(threads_fixture& world, int times) {
  for (int life = 0; life < times; ++life) {
    const std::string started = co_await world.start();
    CHECK_EQ(started, ok);
    CHECK_EQ(world.nic->further_channels(), threads_fixture::further_cores);
    co_await world.echoes(6);
    const std::string stopped = co_await world.stop();
    CHECK_EQ(stopped, ok);
    world.back = {};
  }
}

} // namespace

TEST_CASE("threads: frames go both ways on every core's channel, over several lives") {
  for (int round = 0; round < 6; ++round) {
    threads_fixture world;
    world.begin_cores();
    world.play(starts_and_stops(world, 4));
    CHECK_EQ(world.app.unsent.load(), 0u);
    for (const auto& core : world.cores) {
      CHECK_EQ(core.app.unsent.load(), 0u);
      CHECK_EQ(core.taken.load(), 4u);
    }
  }
}

namespace {
task<void> starts(threads_fixture& world) {
  const std::string started = co_await world.start();
  CHECK_EQ(started, ok);
  co_await world.echoes(1);
}
task<void> stops(threads_fixture& world) {
  co_await world.echoes(1);
  const std::string stopped = co_await world.stop();
  CHECK_EQ(stopped, ok);
  world.back = {};
}
} // namespace

TEST_CASE("threads: the host sends a frame as the first core falls asleep") {
  constexpr std::uint32_t frames = 4000;
  threads_fixture world;
  world.begin_cores();
  world.play(starts(world));
  const threads_fixture::crossings met = world.against_host(frames);
  world.play(stops(world));
  CHECK_EQ(world.app.unsent.load(), 0u);
  // Both orders were met often.
  CHECK(met.asleep > frames / 50);
  CHECK(met.turned_back > frames / 50);
}

TEST_CASE("threads: cores join while the first one starts") {
  for (std::uint32_t round = 0; round < rounds; ++round) {
    threads_fixture world;
    for (auto& core : world.cores)
      core.joins_after = round * 20 * core.number;
    world.begin_cores();
    world.play(starts_and_stops(world, 1));
  }
}

namespace {
task<void> stop_at_once(threads_fixture& world) {
  const std::string started = co_await world.start();
  CHECK_EQ(started, ok);
  const std::string stopped = co_await world.stop();
  CHECK_EQ(stopped, ok);
  world.back = {};
  co_await starts_and_stops(world, 1);
}
} // namespace

TEST_CASE("threads: a stop meets the cores as they take their lanes") {
  std::uint32_t taken = 0, too_late = 0;
  std::uint32_t round = 0;
  for (; round < rounds_max && (round < rounds || taken == 0 || too_late == 0); ++round) {
    threads_fixture world;
    for (auto& core : world.cores)
      core.takes_after = round % rounds * 25 * core.number;
    world.begin_cores();
    world.play(stop_at_once(world));
    for (const auto& core : world.cores) // the second life takes each lane
      (core.taken == 2 ? taken : too_late) += 1;
  }
  CHECK(taken != 0);
  CHECK(too_late != 0);
}

namespace {
// A lane's ring breaks. The adapter is stopped when it has said so, or at that moment.
task<void> breaks(threads_fixture& world, std::uint32_t round, bool& out_beside) {
  const std::string started = co_await world.start();
  CHECK_EQ(started, ok);
  co_await world.echoes(1);
  std::string stopped;
  const bool first_said = round % 2 == 0;
  if (!first_said) {
    world.begin_stop(stopped);
    co_await world.pause(round * 10);
  }
  // Closed and gone, perhaps.
  model::host_channel* const broken = world.port.channel(1 + round % 3);
  if (broken != nullptr && broken->open) {
    world.host.set_index(*broken, true, 0, 0xffff'fff1);
    world.host.interrupt(*broken);
    out_beside = !first_said;
  }
  if (first_said) {
    co_await world.until([&] { return !world.nic->running(); });
    std::string why;
    try {
      world.nic->check();
    } catch (const vtr::failure& failure) {
      why = failure.what();
    }
    CHECK_EQ(why, model::said(error::ring_corrupt));
    world.begin_stop(stopped);
  }
  co_await world.until([&] { return !stopped.empty(); });
  CHECK_EQ(stopped, ok);
  world.back = {};
  co_await starts_and_stops(world, 1);
}
} // namespace

TEST_CASE("threads: a lane breaks on its core while the first core looks, or stops") {
  std::uint32_t beside = 0;
  for (std::uint32_t round = 0; round < 2 * rounds; ++round) {
    threads_fixture world;
    world.begin_cores();
    bool at_that_moment = false;
    world.play(breaks(world, round, at_that_moment));
    beside += at_that_moment ? 1 : 0;
  }
  CHECK(beside != 0);
}

namespace {
struct met {
  std::uint32_t attached = 0, ending = 0, after = 0;
};
task<void> withdrawn(threads_fixture& world, std::uint32_t round, met& out) {
  const std::string started = co_await world.start();
  CHECK_EQ(started, ok);
  co_await world.until([&] {
    return std::ranges::all_of(
        world.further, [](const auto& lane) { return lane.state() == lane_state::attached; });
  });
  std::string stopped;
  world.begin_stop(stopped);
  if (round % 4 != 0) // else before a core is asked for its lane
    co_await world.pause(round * 15);
  const std::uint32_t number = 1 + round % 3;
  if (world.port.channel(number) != nullptr) {
    const lane_state seen = world.further[number - 1].state();
    ++(seen == lane_state::attached ? out.attached
       : seen == lane_state::ending ? out.ending
                                    : out.after);
    world.port.take_away(number);
  }
  world.first.skips = true; // the second for which the driver waits after that
  co_await world.until([&] { return !stopped.empty(); });
  CHECK_EQ(stopped, ok);
}
} // namespace

TEST_CASE("threads: a channel is withdrawn while its core lets go of it") {
  met seen;
  for (std::uint32_t round = 0; round < rounds_max && (round < 2 * rounds || seen.attached == 0 ||
                                                       seen.ending == 0 || seen.after == 0);
       ++round) {
    threads_fixture world;
    for (auto& core : world.cores)
      core.leaves_after = round % 5 * 20;
    world.begin_cores();
    world.play(withdrawn(world, round % rounds, seen));
  }
  CHECK(seen.attached != 0);
  CHECK(seen.ending != 0);
  CHECK(seen.after != 0);
}

namespace {
// Two lives that leave frames with the host, and the next start on the heels of each.
task<void> frames_left(threads_fixture& world, bool another_adapter) {
  for (int life = 0; life < 2; ++life) {
    const std::string started = co_await world.start();
    CHECK_EQ(started, ok);
    CHECK_EQ(world.nic->further_channels(), threads_fixture::further_cores);
    world.port.hold_sends = true;
    for (auto& core : world.cores) {
      core.app.sends.store(3, std::memory_order_relaxed);
      core.sleep.ring();
    }
    co_await world.until([&] { return world.port.sends_held() == 9; });
    const std::string stopped = co_await world.stop();
    CHECK_EQ(stopped, ok);
    world.port.hold_sends = false;
    world.back = {};
    if (another_adapter) {
      world.nic.reset();
      world.nic.emplace(world.ex, *world.bus, world.interrupts, world.further);
    }
  }
  co_await starts_and_stops(world, 1);
}
} // namespace

TEST_CASE("threads: cores release the frames of one life while the next one starts") {
  for (std::uint32_t round = 0; round < rounds; ++round) {
    threads_fixture world;
    world.drain_timeout = vtr::time::milliseconds(1);
    for (auto& core : world.cores)
      core.releases_after = round * 25;
    world.begin_cores();
    world.play(frames_left(world, round % 2 != 0));
  }
}
