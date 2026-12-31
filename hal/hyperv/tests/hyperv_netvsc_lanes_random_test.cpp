// Random machines with an adapter that has one to eight channels: a host with up to three faults
// at once, cores that stand still for 1, 5 or 50 s, and an end at any moment, several lives long.
// What is asked of each: no byte went back while the host could write to it, while a core still
// had the lane, or on another core than its pool's (the fixture's violations); all of it came
// back in the end; every wait had its bound, but for one on a core; and it runs again once the
// host is well.
// Not drawn: a device that uses withdrawn memory for longer than rescind_linger, which no guest
// can see; and two cores at the same moment, as one thread plays them all.
#include "hand_guest.hpp"
#include "lanes_fixture.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>
#include <vtr/testing/testing.hpp>

namespace {
using model::lanes_fixture;
using model::numbered;
using vtr::hyperv::channel_message_type;
using vtr::hyperv::lane_state;
namespace io = vtr::io;
namespace time = vtr::time;

const std::string ok = "ok";
constexpr std::uint32_t further = 7;
constexpr std::uint32_t asks_capabilities = 0x0001'0203, sets_parameters = 0x0001'0204;

struct dice {
  std::uint64_t state;
  std::uint64_t next() {
    std::uint64_t z = (state += 0x9e3779b97f4a7c15);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9;
    z = (z ^ (z >> 27)) * 0x94d049bb133111eb;
    return z ^ (z >> 31);
  }
  std::uint32_t below(std::uint32_t n) { return static_cast<std::uint32_t>(next() % n); }
  bool one_in(std::uint32_t n) { return below(n) == 0; }
};

using guest_type = lanes_fixture<further>;

// Each plants itself in a well host.
struct fault {
  const char* name;
  void (*plant)(guest_type&, dice&);
};
constexpr fault faults[] = {
    {"fewer queues", [](guest_type& g, dice& d) { g.port.spread.queues = 1 + d.below(8); }},
    {"no spreading",
     [](guest_type& g, dice&) { g.port.rndis_status[asks_capabilities] = 0xc00000bb; }},
    {"capabilities unanswered",
     [](guest_type& g, dice&) { g.port.mute_rndis.insert(asks_capabilities); }},
    {"capabilities late",
     [](guest_type& g, dice& d) {
       g.port.late_rndis[asks_capabilities] = time::milliseconds(d.below(12'000));
     }},
    {"channels refused", [](guest_type& g, dice&) { g.port.channels_status = 2; }},
    {"fewer channels", [](guest_type& g, dice& d) { g.port.most_further = d.below(further); }},
    {"channels unanswered", [](guest_type& g, dice&) { g.port.mute_nvsp.insert(133); }},
    {"channels late",
     [](guest_type& g, dice& d) {
       g.port.channels_answered_after = time::milliseconds(d.below(12'000));
     }},
    {"an offer late",
     [](guest_type& g, dice& d) {
       g.port.offered_after[1 + d.below(further)] = time::milliseconds(d.below(2'000));
     }},
    {"an offer never",
     [](guest_type& g, dice& d) { g.port.never_offered.insert(1 + d.below(further)); }},
    {"offers kept", [](guest_type& g, dice&) { g.port.keeps_further = true; }},
    {"no memory", [](guest_type& g, dice& d) { g.grants_left = d.below(3 * further); }},
    {"an OPEN refused",
     [](guest_type& g, dice& d) { g.port.further(1 + d.below(further)).refuse_open = true; }},
    {"an OPEN unanswered",
     [](guest_type& g, dice& d) {
       g.port.further(1 + d.below(further)).mute.insert(channel_message_type::open);
     }},
    {"rings unanswered",
     [](guest_type& g, dice& d) {
       g.port.further(1 + d.below(further)).mute.insert(channel_message_type::gpadl_header);
     }},
    {"a teardown unanswered, with sends held",
     [](guest_type& g, dice& d) {
       g.port.hold_sends = true;
       g.port.further(1 + d.below(further)).mute.insert(channel_message_type::gpadl_teardown);
     }},
    {"the first teardown unanswered",
     [](guest_type& g, dice&) { g.port.device.mute.insert(channel_message_type::gpadl_teardown); }},
    {"table refused",
     [](guest_type& g, dice&) { g.port.rndis_status[sets_parameters] = 0xc0010015; }},
    {"table unanswered", [](guest_type& g, dice&) { g.port.mute_rndis.insert(sets_parameters); }},
    {"table not obeyed",
     [](guest_type& g, dice&) {
       g.port.spread.obeys = model::switch_spread::obedience::first_channel;
     }},
    {"sends held", [](guest_type& g, dice&) { g.port.hold_sends = true; }},
    {"withdrawn late",
     [](guest_type& g, dice& d) { g.host.closes_after = time::milliseconds(d.below(950)); }},
    {"withdrawn unanswered", [](guest_type& g, dice&) { g.host.answers_rescinded = false; }},
    {"busy host",
     [](guest_type& g, dice& d) { g.host.busy_posts = static_cast<int>(d.below(12)); }},
};
constexpr std::size_t fault_count = std::size(faults);

void make_well(guest_type& guest) {
  model::netvsp& port = guest.port;
  port.spread.queues = 64;
  port.spread.obeys = model::switch_spread::obedience::table;
  port.rndis_status.clear();
  port.mute_rndis.clear();
  port.late_rndis.clear();
  port.mute_nvsp.clear();
  port.channels_status = 1;
  port.most_further = further;
  port.channels_answered_after = {};
  port.offered_after.clear();
  port.never_offered.clear();
  port.keeps_further = false;
  port.hold_sends = false;
  port.release_sends();
  port.device.mute.clear();
  for (std::uint32_t number = 1; number <= further; ++number) {
    port.further(number).mute.clear();
    port.further(number).refuse_open = false;
  }
  guest.host.closes_after = {};
  guest.host.answers_rescinded = true;
  guest.host.busy_posts = 0;
  guest.grants_left = ~std::size_t{0};
}

// What the runs came through, so that a cell that no run reached is seen.
struct coverage {
  std::array<std::uint32_t, fault_count> planted{};
  std::array<std::uint32_t, further + 1> served{}; // starts with so many further lanes
  std::uint32_t failed = 0, canceled = 0, withdrawn = 0, lost = 0, waited_for_core = 0,
                stop_canceled = 0, held_frame = 0;
  std::size_t late_closes = 0;
};

// A moment, short or long as the things that happen here are.
time::duration moment(dice& d) {
  constexpr std::int64_t most[] = {20, 200, 2'000, 200'000, 3'000'000}; // microseconds
  return time::microseconds(d.below(static_cast<std::uint32_t>(most[d.below(5)])));
}

class machine {
public:
  machine(std::uint64_t seed, coverage& out_seen) : d_{seed}, seen_(&out_seen) {}

  void run() {
    const std::uint32_t there = d_.below(further + 1);
    for (std::uint32_t core = 1; core <= further; ++core)
      if (core <= there)
        guest_.join(core);
      else
        guest_.lane(core).stay_out();
    for (int life = 0; life < 4; ++life)
      live();
    make_well(guest_);
    wake_all();
    CHECK_EQ(guest_.stop(), ok);
    // Offers that a host kept from an earlier request are never taken for those of a later one:
    // a start would go on with one channel.
    for (std::uint32_t number = 1; number <= further; ++number)
      guest_.port.take_away(number);
    // The host forgets the guest: what it kept comes back, and it offers all anew.
    CHECK_EQ(guest_.disconnect(), ok);
    CHECK_EQ(guest_.stop(), ok); // a lost one has its memory now
    guest_.settle();
    CHECK(guest_.all_idle());
    guest_.back = {};
    CHECK_EQ(guest_.memory.out, 0);
    CHECK_EQ(guest_.start(), ok);
    CHECK_EQ(guest_.nic->further_channels(), there);
  }

private:
  void live() {
    make_well(guest_);
    for (std::uint32_t left = d_.below(4); left != 0; --left) {
      const std::uint32_t which = d_.below(fault_count);
      ++seen_->planted[which];
      faults[which].plant(guest_, d_);
    }
    if (!guest_.bus->connected() || guest_.bus->find_offer(vtr::hyperv::network_class))
      start();
    if (guest_.nic->running())
      ++seen_->served[guest_.nic->further_channels()];
    for (std::uint32_t steps = d_.below(12); steps != 0; --steps)
      do_something();
    const bool busy = d_.one_in(8);
    if (busy)
      guest_.host.busy_posts = static_cast<int>(d_.below(40));
    stop();
    // A host without room for a message gets the CLOSEs when it has some, in the bus's order.
    if (busy)
      seen_->late_closes +=
          std::erase(guest_.host.violations, "the first channel closed before the others");
  }

  void start() {
    std::string started;
    io::cancel_source cut;
    if (!guest_.bus->connected())
      guest_.connect();
    guest_.begin_start(started, cut.token());
    if (d_.one_in(3)) {
      guest_.pass(moment(d_));
      if (d_.one_in(2))
        cut.request_cancel();
      else
        disturb();
    }
    // Its questions have 10 s each, and a core may take its time.
    for (int i = 0; i < 300 && started.empty(); ++i)
      guest_.pass(time::seconds(1));
    CHECK(!started.empty());
    seen_->canceled += started == "canceled" ? 1u : 0u;
    seen_->failed += started != "canceled" && started != ok ? 1u : 0u;
  }

  void do_something() {
    switch (d_.below(8)) {
    case 0:
      return keep_still();
    case 1:
      if (d_.one_in(4))
        return disturb();
      [[fallthrough]];
    case 2:
      for (std::uint32_t core = 0; core <= further; ++core)
        (void)guest_.take(core);
      return;
    case 3:
      return guest_.port.release_sends(d_.below(4));
    case 4:
      return guest_.pass(moment(d_));
    case 5:
    case 6:
      for (std::uint32_t frames = d_.below(20); frames != 0; --frames)
        guest_.port.arrive(numbered(d_.below(1000)));
      return guest_.pass(time::microseconds(d_.below(50)));
    default:
      for (std::uint32_t frames = d_.below(20); frames != 0; --frames)
        (void)guest_.send(d_.below(further + 1), 60 + d_.below(1000));
      return guest_.pass(time::microseconds(d_.below(50)));
    }
  }

  // Something is withdrawn, or the bus is left.
  void disturb() {
    ++seen_->withdrawn;
    const std::uint32_t which = d_.below(further + 3);
    if (which == 0 || which > further)
      guest_.port.take_all_away();
    else if (guest_.port.channel(which) != nullptr)
      guest_.port.take_away(which);
    gone_ = gone_ || which == 0 || which > further;
  }

  void keep_still() {
    constexpr std::int64_t seconds[] = {1, 5, 50};
    auto& core = guest_.cores[d_.below(further)];
    core.still = true;
    guest_.loop.after(time::seconds(seconds[d_.below(3)]), [&core] { core.still = false; });
  }
  void wake_all() {
    for (auto& core : guest_.cores)
      core.still = false;
  }

  void stop() {
    std::string stopped;
    if (d_.one_in(4)) {
      io::cancel_source cut;
      guest_.begin_stop(stopped, cut.token());
      guest_.pass(moment(d_));
      ++seen_->stop_canceled;
      cut.request_cancel();
      guest_.pass(time::milliseconds(1));
      CHECK(!stopped.empty());
      stopped.clear();
    }
    guest_.begin_stop(stopped);
    time::duration waited{};
    for (int i = 0; i < 1000 && stopped.empty(); ++i) {
      const bool for_core = guest_.nic->waits_for().has_value();
      seen_->waited_for_core += for_core ? 1u : 0u;
      guest_.pass(time::milliseconds(100));
      if (!for_core)
        waited = waited + time::milliseconds(100);
    }
    // 1 s each for the filter, the drain and HALT, 11 s for the lanes' memory, 11 s each for the
    // first channel's.
    CHECK(waited < time::seconds(37));
    CHECK(!stopped.empty());
    for (const auto& lane : guest_.further)
      seen_->held_frame += lane.state() == lane_state::detached ? 1u : 0u;
    if (guest_.nic->lost()) {
      ++seen_->lost;
      make_well(guest_);
      CHECK_EQ(guest_.disconnect(), ok);
      CHECK_EQ(guest_.stop(), ok);
    } else {
      CHECK_EQ(stopped, ok);
    }
    CHECK(guest_.nic->idle());
    if (gone_) { // the host offers it again
      gone_ = false;
      guest_.pass(time::seconds(2));
      guest_.host.add(guest_.port.device);
      guest_.pass(time::milliseconds(1));
    }
  }

  guest_type guest_;
  dice d_;
  coverage* seen_;
  bool gone_ = false;
};

} // namespace

TEST_CASE("random machines: all memory comes back, and never too early") {
  coverage seen;
  for (std::uint64_t seed = 1; seed <= 300; ++seed) {
    const std::size_t before = vtr::testing::failures();
    machine(seed, seen).run();
    if (vtr::testing::failures() != before) {
      CHECK_EQ("seed " + std::to_string(seed), std::string("no failure"));
      break;
    }
  }
  for (std::size_t i = 0; i < fault_count; ++i)
    CHECK_EQ(std::string(faults[i].name) + (seen.planted[i] >= 10 ? "" : " was not planted"),
             std::string(faults[i].name));
  for (const std::uint32_t each : seen.served)
    CHECK(each >= 5);
  CHECK(seen.failed >= 20);
  CHECK(seen.canceled >= 10);
  CHECK(seen.withdrawn >= 50);
  CHECK(seen.lost >= 5);
  CHECK(seen.waited_for_core >= 20);
  CHECK(seen.stop_canceled >= 100);
  CHECK(seen.held_frame >= 5);
}
