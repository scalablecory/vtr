// The end of an adapter with a channel for each core, step by step, with each thing that the host
// or another core may do. The fixture finds every byte that goes back too early: while the host
// or a core still has it, or on another core than its pool's.
#include "hand_guest.hpp"
#include "lanes_fixture.hpp"

#include <algorithm>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

namespace {
using model::lanes_fixture;
using model::numbered;
using model::said;
using vtr::hyperv::channel_message_type;
using vtr::hyperv::error;
using vtr::hyperv::lane_state;
namespace io = vtr::io;
namespace time = vtr::time;

const std::string ok = "ok";
// As the port notes them: RNDIS messages are 1000 more.
constexpr std::uint32_t revokes = 103, halts = 1003, sets = 1005;
constexpr std::uint32_t sets_filter = 0x0001'010e; // the object

template <class Guest>
std::size_t heard(const Guest& guest, std::uint32_t type) {
  return static_cast<std::size_t>(std::ranges::count(guest.port.heard, type));
}
template <class Guest>
void run_it(Guest& guest) {
  REQUIRE(guest.start_all() == ok);
  guest.pass(time::milliseconds(1));
  guest.port.heard.clear();
}
// All is back, and it can start again with that many further lanes.
template <class Guest>
void starts_again(Guest& guest, std::size_t further) {
  guest.settle();
  CHECK(guest.all_idle());
  guest.back = {};
  CHECK_EQ(guest.start(), ok);
  CHECK_EQ(guest.nic->further_channels(), further);
  CHECK(guest.nic->running());
}
template <class Guest>
time::duration stop_takes(Guest& guest, const std::string& how = ok) {
  const time::instant before = guest.ex.now();
  CHECK_EQ(guest.stop(), how);
  return guest.ex.now() - before;
}

} // namespace

TEST_CASE("end: the host is told goodbye once, and the lanes leave before it") {
  lanes_fixture<3> guest;
  run_it(guest);
  CHECK(stop_takes(guest) < time::milliseconds(10));
  CHECK_EQ(heard(guest, sets), 1u); // the filter
  CHECK_EQ(heard(guest, halts), 1u);
  CHECK_EQ(heard(guest, revokes), 1u);
  starts_again(guest, 3);
}

// --- a core -----------------------------------------------------------------------------

TEST_CASE("end: a core that computes is waited for, and has its memory meanwhile") {
  for (const std::int64_t seconds : {1, 5, 50}) {
    lanes_fixture<3> guest;
    run_it(guest);
    CHECK_EQ(guest.send(2), std::string("sent"));
    guest.cores[1].still = true;
    std::string stopped;
    guest.begin_stop(stopped);
    guest.pass(time::seconds(seconds));
    CHECK_EQ(stopped, std::string());
    CHECK(guest.lane(2).state() == lane_state::ending);
    CHECK(guest.lane(1).state() == lane_state::detached);
    CHECK(guest.nic->waits_for() == std::uint16_t{2});
    CHECK_EQ(heard(guest, halts), 0u);
    CHECK(guest.port.channel(1)->open && guest.port.channel(2)->open);
    guest.cores[1].still = false;
    guest.pass(time::milliseconds(20));
    CHECK_EQ(stopped, ok);
    CHECK_EQ(heard(guest, halts), 1u);
    CHECK_EQ(guest.lane(2).stats().sent, 1u);
    starts_again(guest, 3);
  }
}

TEST_CASE("end: a core that never looked at its lane isn't waited for") {
  for (const bool frame : {false, true}) {
    lanes_fixture<2> guest;
    guest.join_all();
    guest.cores[0].still = true;
    REQUIRE(guest.start() == ok);
    guest.port.heard.clear();
    if (frame)
      guest.arrive_on(1, numbered(1));
    CHECK(stop_takes(guest) < time::milliseconds(10));
    CHECK(guest.lane(1).idle());
    // With a frame unread, the host still waits for a part of the buffer.
    CHECK_EQ(heard(guest, revokes), frame ? 0u : 1u);
    guest.cores[0].still = false;
    starts_again(guest, 2);
  }
}

TEST_CASE("end: a stop that is canceled while a core computes goes on with the next") {
  lanes_fixture<2> guest;
  run_it(guest);
  guest.cores[0].still = true;
  io::cancel_source cut;
  std::string stopped;
  guest.begin_stop(stopped, cut.token());
  guest.pass(time::seconds(3));
  cut.request_cancel();
  guest.pass(time::milliseconds(1));
  CHECK_EQ(stopped, ok); // with nothing
  CHECK(guest.back.rings.empty() && guest.back.work.empty());
  CHECK(!guest.nic->idle());
  CHECK(guest.lane(1).state() == lane_state::ending);
  CHECK(guest.port.channel(1)->open);
  guest.cores[0].still = false;
  CHECK_EQ(guest.stop(), ok);
  CHECK(!guest.back.rings.empty() && !guest.back.receive_buffer.empty());
  starts_again(guest, 2);
}

TEST_CASE("end: who waits for a frame on a lane is told that it is closed") {
  lanes_fixture<2> guest;
  run_it(guest);
  struct waits {
    static vtr::task<void> for_frame(lanes_fixture<2>& guest, std::string& out) {
      try {
        (void)co_await guest.lane(1).receive(guest.memory.take(1));
        out = "a frame";
      } catch (const vtr::state_conflict& failure) {
        out = failure.what();
      }
    }
  };
  std::string told;
  vtr::start_detached(waits::for_frame(guest, told));
  guest.pass(time::seconds(1));
  CHECK_EQ(told, std::string());
  CHECK_EQ(guest.stop(), ok);
  CHECK_EQ(told, guest.send(1)); // which says so too
  CHECK(told.contains("closed"));
}

// --- what is under way on a lane --------------------------------------------------------

TEST_CASE("end: a lane waits for what it sent, and HALT for the lane") {
  lanes_fixture<2> guest;
  run_it(guest);
  guest.port.hold_sends = true;
  CHECK_EQ(guest.send(1), std::string("sent"));
  CHECK_EQ(guest.send(1), std::string("sent"));
  std::string stopped;
  guest.begin_stop(stopped);
  guest.pass(time::milliseconds(600));
  CHECK_EQ(guest.port.sends_held(), 2u);
  CHECK_EQ(heard(guest, halts), 0u);
  CHECK(guest.lane(1).state() == lane_state::ending);
  guest.port.release_sends();
  guest.pass(time::milliseconds(10));
  CHECK_EQ(stopped, ok);
  CHECK_EQ(heard(guest, halts), 1u);
  CHECK_EQ(guest.lane(1).stats().sent, 2u);
  CHECK_EQ(guest.lane(1).stats().send_failed, 0u);
}

TEST_CASE("end: frames that the host never completes go back when it has closed the channel") {
  lanes_fixture<2> guest;
  run_it(guest);
  guest.port.hold_sends = true;
  for (int i = 0; i < 3; ++i)
    CHECK_EQ(guest.send(1), std::string("sent"));
  const time::duration took = stop_takes(guest);
  CHECK(took >= time::seconds(1)); // the lane's drain, once
  CHECK(took < time::milliseconds(1100));
  guest.settle();
  CHECK_EQ(guest.lane(1).stats().send_failed, 3u);
  CHECK_EQ(guest.lane(1).sending(), 0u);
  guest.port.hold_sends = false;
  starts_again(guest, 2);
}

TEST_CASE("end: a host that sends without a pause holds a lane for its time and no longer") {
  lanes_fixture<2> guest;
  run_it(guest);
  guest.port.ignore_filter = true;
  guest.port.hold_sends = true; // so that it is never quiet between two frames
  CHECK_EQ(guest.send(1), std::string("sent"));
  std::uint32_t flow = 0;
  bool on = true;
  std::function<void()> more = [&] {
    if (!on)
      return;
    guest.arrive_on(1, numbered(++flow));
    guest.loop.after(time::microseconds(20), more);
  };
  more();
  const time::duration took = stop_takes(guest);
  CHECK(took >= time::seconds(1));
  CHECK(took < time::milliseconds(1200));
  on = false;
  guest.pass(time::milliseconds(1)); // the last of them, while `more` is there
  CHECK(flow > 10'000);
  CHECK_EQ(guest.lane(1).stats().received, 0u);
  CHECK(guest.lane(1).stats().receive_dropped > 10'000);
}

TEST_CASE("end: frames that nobody took are given back to the host") {
  lanes_fixture<2> guest;
  run_it(guest);
  for (std::uint32_t i = 0; i < 5; ++i)
    guest.arrive_on(2, numbered(i));
  guest.pass(time::milliseconds(1));
  CHECK_EQ(guest.port.sections_lent(), 5u);
  CHECK(stop_takes(guest) < time::milliseconds(10));
  CHECK_EQ(guest.lane(2).stats().receive_dropped, 5u);
  CHECK_EQ(heard(guest, revokes), 1u);
}

// --- what ends one channel ends the adapter ---------------------------------------------

TEST_CASE("end: a further channel that is withdrawn ends the adapter, with a goodbye") {
  for (const bool computes : {false, true}) {
    lanes_fixture<3> guest;
    run_it(guest);
    guest.cores[1].still = computes; // the first core sees it all the same
    CHECK_EQ(guest.send(2), std::string("sent"));
    guest.port.take_away(2);
    guest.pass(time::milliseconds(1));
    CHECK(!guest.nic->running());
    CHECK_EQ(guest.send(0), said(error::channel_ended));
    CHECK(guest.lane(1).state() == lane_state::attached); // until stop()
    guest.cores[1].still = false;
    CHECK(stop_takes(guest) < time::milliseconds(1100)); // rescind_linger
    CHECK_EQ(heard(guest, sets), 1u);
    CHECK_EQ(heard(guest, halts), 1u);
    CHECK_EQ(heard(guest, revokes), 0u); // it could have had a part of the buffer
    starts_again(guest, 3);
  }
}

TEST_CASE("end: a ring that breaks on a lane ends the adapter, and says why") {
  for (const bool mended : {false, true}) {
    lanes_fixture<3> guest;
    run_it(guest);
    model::host_channel* const broken = guest.port.channel(3);
    const std::uint32_t good = guest.host.index(*broken, true, 0);
    guest.host.set_index(*broken, true, 0, 0xffff'fff1);
    guest.host.interrupt(*broken);
    const std::uint64_t rings = guest.first_rings;
    guest.pass(time::milliseconds(1));
    CHECK_EQ(guest.first_rings, rings + 1); // the first core may be asleep
    if (mended)                             // too late: what was lost in between, nobody knows
      guest.host.set_index(*broken, true, 0, good);
    CHECK_EQ(guest.send(3), said(error::ring_corrupt));
    CHECK_EQ(guest.send(0), said(error::ring_corrupt));
    CHECK(stop_takes(guest) < time::milliseconds(20));
    CHECK_EQ(heard(guest, halts), 1u);
    CHECK_EQ(heard(guest, revokes), 0u);
    starts_again(guest, 3);
  }
}

TEST_CASE("end: with a channel withdrawn that no core has looked at, nothing is revoked") {
  lanes_fixture<2> guest;
  guest.join_all();
  guest.cores[0].still = true;
  REQUIRE(guest.start() == ok);
  guest.port.heard.clear();
  guest.port.take_away(1);
  guest.pass(time::milliseconds(1));
  CHECK(!guest.nic->running());
  CHECK(guest.lane(1).state() == lane_state::open);
  CHECK_EQ(guest.stop(), ok);
  CHECK_EQ(heard(guest, halts), 1u);
  CHECK_EQ(heard(guest, revokes), 0u);
  guest.cores[0].still = false;
  starts_again(guest, 2);
}

TEST_CASE("end: a lane that can't give a packet back leaves after its time, and says so") {
  lanes_fixture<2> guest;
  run_it(guest);
  // A host that reads nothing, and whose ring is full.
  model::host_channel* const lane = guest.port.channel(1);
  lane->paused = true;
  const std::uint32_t write = guest.host.index(*lane, false, 0);
  const auto size = static_cast<std::uint32_t>(guest.host.ring_bytes(*lane, false));
  guest.host.set_index(*lane, false, 1, (write + 8) % size);
  guest.arrive_on(1, numbered(1));
  guest.pass(time::milliseconds(1));
  const time::duration took = stop_takes(guest);
  CHECK(took >= time::seconds(1));
  CHECK(took < time::milliseconds(1100));
  CHECK_EQ(heard(guest, halts), 1u);
  CHECK_EQ(heard(guest, revokes), 0u); // the host still waits for that part of the buffer
  starts_again(guest, 2);
}

TEST_CASE("end: the lanes and the first channel wait for their frames at the same time") {
  lanes_fixture<2> guest;
  run_it(guest);
  guest.port.hold_sends = true;
  for (const std::uint32_t core : {0u, 1u})
    CHECK_EQ(guest.send(core), std::string("sent"));
  // A second for the filter, one for the drain, and one for the HALT; none for the lane.
  CHECK(stop_takes(guest) < time::milliseconds(3100));
  guest.port.hold_sends = false;
  starts_again(guest, 2);
}

TEST_CASE("end: the whole adapter withdrawn, with frames under way and a core that computes") {
  for (const bool late : {false, true}) {
    lanes_fixture<3> guest;
    run_it(guest);
    guest.host.closes_after = late ? time::milliseconds(900) : time::duration{0};
    guest.port.hold_sends = true;
    for (const std::uint32_t core : {0u, 1u, 2u})
      CHECK_EQ(guest.send(core), std::string("sent"));
    guest.cores[1].still = true;
    guest.port.take_all_away();
    guest.pass(time::milliseconds(100));
    CHECK(!guest.nic->running());
    std::string stopped;
    guest.begin_stop(stopped);
    guest.pass(time::milliseconds(300));
    CHECK_EQ(stopped, std::string());
    guest.cores[1].still = false;
    guest.pass(time::seconds(15));
    CHECK_EQ(stopped, ok);
    CHECK_EQ(heard(guest, halts), 0u);
    guest.settle();
    CHECK(guest.all_idle());
    CHECK_EQ(guest.lane(1).stats().send_failed, 1u);
    guest.port.hold_sends = false;
    guest.host.closes_after = {};
  }
}

TEST_CASE("end: the bus is left while the lanes run") {
  lanes_fixture<3> guest;
  run_it(guest);
  guest.port.hold_sends = true;
  for (const std::uint32_t core : {0u, 1u, 2u})
    CHECK_EQ(guest.send(core), std::string("sent"));
  CHECK_EQ(guest.disconnect(), ok);
  guest.pass(time::milliseconds(1));
  CHECK(!guest.nic->running());
  CHECK(stop_takes(guest) < time::seconds(12));
  guest.port.hold_sends = false;
  starts_again(guest, 3);
}

TEST_CASE("end: a host that halts the adapter ends all the lanes") {
  lanes_fixture<2> guest;
  run_it(guest);
  guest.port.say_rndis({3, 12, 1});
  guest.pass(time::milliseconds(1));
  CHECK(!guest.nic->running());
  CHECK_EQ(guest.stop(), ok);
  starts_again(guest, 2);
}

TEST_CASE("end: a host silent to a keepalive ends the adapter, and is told goodbye all the same") {
  lanes_fixture<2> guest;
  run_it(guest);
  guest.port.mute_rndis = {8};
  guest.pass(time::seconds(12));
  CHECK(!guest.nic->running());
  CHECK_EQ(guest.send(0), said(error::host_timeout));
  CHECK(guest.lane(1).state() == lane_state::attached); // until stop()
  CHECK(stop_takes(guest) < time::milliseconds(3100));
  CHECK(guest.lane(1).idle() && guest.lane(2).idle());
  CHECK_EQ(heard(guest, halts), 1u);
  guest.port.mute_rndis.clear();
  starts_again(guest, 2);
}

// --- a host that does not answer the goodbye --------------------------------------------

TEST_CASE("end: a filter that is refused, or not answered, holds nothing up but its second") {
  for (const bool answers : {true, false}) {
    lanes_fixture<2> guest;
    run_it(guest);
    if (answers)
      guest.port.rndis_status[sets_filter] = 0xc0000001;
    else
      guest.port.mute_rndis = {sets_filter};
    CHECK_EQ(guest.send(1), std::string("sent"));
    const time::duration took = stop_takes(guest);
    CHECK(answers ? took < time::milliseconds(10) : took >= time::seconds(1));
    CHECK(took < time::milliseconds(3100));
    CHECK_EQ(guest.lane(1).stats().sent, 1u);
    CHECK_EQ(heard(guest, sets), 1u);
    guest.port.rndis_status.clear();
    guest.port.mute_rndis.clear();
    starts_again(guest, 2);
  }
}

TEST_CASE("end: a HALT that is not completed is waited for, for a second") {
  lanes_fixture<2> guest;
  run_it(guest);
  guest.cores[0].still = true;
  std::string stopped;
  guest.begin_stop(stopped);
  guest.pass(time::milliseconds(100)); // the filter is set
  guest.port.keep_control = true;
  guest.cores[0].still = false;
  guest.pass(time::milliseconds(900));
  CHECK_EQ(heard(guest, halts), 1u);
  CHECK(guest.port.channel(1)->open);
  CHECK_EQ(stopped, std::string());
  guest.pass(time::milliseconds(200));
  CHECK_EQ(stopped, ok);
  guest.port.keep_control = false;
  starts_again(guest, 2);
}

// The lane waits for what it sent, when its channel goes or breaks: then it waits for nothing.
TEST_CASE("end: a lane whose channel fails while it is ending leaves at once") {
  for (const bool breaks : {false, true}) {
    lanes_fixture<2> guest;
    run_it(guest);
    guest.port.hold_sends = true;
    CHECK_EQ(guest.send(1), std::string("sent"));
    std::string stopped;
    guest.begin_stop(stopped);
    guest.pass(time::milliseconds(300));
    CHECK(guest.lane(1).state() == lane_state::ending);
    if (breaks) {
      model::host_channel* const broken = guest.port.channel(1);
      guest.host.set_index(*broken, true, 0, 0xffff'fff1);
      guest.host.interrupt(*broken);
    } else {
      guest.port.take_away(1);
    }
    guest.pass(time::milliseconds(1));
    CHECK(guest.lane(1).state() != lane_state::ending);
    CHECK_EQ(heard(guest, halts), 1u);
    CHECK_EQ(heard(guest, revokes), 0u);
    guest.pass(time::milliseconds(1100)); // rescind_linger
    CHECK_EQ(stopped, ok);
    guest.settle();
    CHECK_EQ(guest.lane(1).stats().send_failed, 1u);
    guest.port.hold_sends = false;
    starts_again(guest, 2);
  }
}

// --- a host that keeps memory -----------------------------------------------------------

TEST_CASE("end: a further channel's memory that the host keeps stays with the bus") {
  lanes_fixture<3> guest;
  run_it(guest);
  guest.port.hold_sends = true;
  CHECK_EQ(guest.send(2), std::string("sent"));
  guest.port.further(2).mute = {channel_message_type::gpadl_teardown};
  const time::duration took = stop_takes(guest);
  CHECK(took >= time::seconds(10));
  CHECK(took < time::seconds(13));
  CHECK(!guest.nic->lost());
  CHECK(!guest.back.rings.empty() && !guest.back.receive_buffer.empty());
  guest.port.hold_sends = false;
  guest.settle();
  CHECK(guest.lane(1).idle() && guest.lane(3).idle());
  CHECK(guest.lane(2).state() == lane_state::detached);
  CHECK_EQ(guest.lane(2).sending(), 1u); // the frame, too
  guest.back = {};

  // Until it lets go, there is an adapter with one channel.
  CHECK_EQ(guest.start(), ok);
  CHECK_EQ(guest.nic->further_channels(), 0u);
  CHECK(guest.lane(2).state() == lane_state::detached);
  CHECK(stop_takes(guest) < time::milliseconds(100)); // that memory is not waited for again
  guest.port.further(2).mute.clear();
  guest.back = {};
  CHECK_EQ(guest.disconnect(), ok); // the host forgets the guest, and so all that it had
  guest.settle();
  CHECK(guest.all_idle());
  CHECK_EQ(guest.lane(2).stats().send_failed, 1u);
  starts_again(guest, 3);
}

TEST_CASE("end: with the first channel's memory kept the adapter is lost, and its lanes are not") {
  lanes_fixture<2> guest;
  run_it(guest);
  guest.port.device.mute = {channel_message_type::gpadl_teardown};
  CHECK_EQ(guest.stop(), said(error::host_timeout));
  CHECK(guest.nic->lost());
  guest.settle();
  CHECK(guest.all_idle());
  CHECK_EQ(guest.stop(), ok); // and has nothing yet
  CHECK(guest.nic->lost());
  CHECK(guest.back.rings.empty());
  guest.port.device.mute.clear();
  CHECK_EQ(guest.disconnect(), ok);
  CHECK_EQ(guest.stop(), ok);
  CHECK(guest.nic->idle());
  CHECK(!guest.back.work.empty());
  starts_again(guest, 2);
}

TEST_CASE("end: with the receive buffer alone kept the adapter is lost, and its lanes are not") {
  lanes_fixture<2> guest;
  run_it(guest);
  // The teardowns of both lanes' rings and of the first channel's are answered, and no more.
  const std::size_t before = guest.host.count(channel_message_type::gpadl_teardown);
  bool on = true;
  std::function<void()> look = [&] {
    if (!on)
      return;
    if (guest.host.count(channel_message_type::gpadl_teardown) == before + 3)
      guest.port.device.mute = {channel_message_type::gpadl_teardown};
    guest.loop.after(time::microseconds(1), look);
  };
  look();
  std::string stopped;
  guest.begin_stop(stopped);
  guest.pass(time::milliseconds(20));
  on = false;
  guest.pass(time::seconds(9));
  CHECK_EQ(stopped, std::string());
  CHECK_EQ(guest.host.count(channel_message_type::gpadl_teardown), before + 4);
  guest.pass(time::seconds(2));
  CHECK_EQ(stopped, said(error::host_timeout));
  CHECK(guest.nic->lost());
  CHECK(guest.all_idle());
  guest.port.device.mute.clear();
  CHECK_EQ(guest.disconnect(), ok);
  CHECK_EQ(guest.stop(), ok);
  CHECK(guest.nic->idle());
  starts_again(guest, 2);
}

// --- the adapter destroyed --------------------------------------------------------------

TEST_CASE("end: destroyed right after its stop, it gives a core the frames that it sent") {
  lanes_fixture<2> guest;
  run_it(guest);
  guest.port.hold_sends = true;
  CHECK_EQ(guest.send(1), std::string("sent"));
  // With the bus left, nothing after the lanes' "detached" waits, so the first core has not looked
  // at them again when stop() returns; and the next line of this program is the adapter's end.
  CHECK_EQ(guest.disconnect(), ok);
  struct ends {
    static vtr::task<void> both(lanes_fixture<2>& guest, lane_state& before, lane_state& after) {
      (void)co_await guest.nic->stop();
      before = guest.lane(1).state();
      guest.nic.reset();
      after = guest.lane(1).state();
    }
  };
  lane_state before = lane_state::none, after = lane_state::none;
  vtr::start_detached(ends::both(guest, before, after));
  guest.pass(time::seconds(2));
  REQUIRE(!guest.nic.has_value());
  CHECK(before == lane_state::detached);
  CHECK(after == lane_state::returned);
  CHECK(guest.all_idle());
  CHECK_EQ(guest.lane(1).stats().send_failed, 1u);
  guest.left_out = 1; // the lane's records
  CHECK_EQ(guest.memory.out, 1);
}

TEST_CASE("end: destroyed while the host keeps a lane's memory, it leaves the frames to the host") {
  lanes_fixture<2> guest;
  run_it(guest);
  guest.port.hold_sends = true;
  CHECK_EQ(guest.send(1), std::string("sent"));
  guest.port.further(1).mute = {channel_message_type::gpadl_teardown};
  CHECK_EQ(guest.stop(), ok);
  CHECK(guest.lane(1).state() == lane_state::detached);
  guest.nic.reset();
  CHECK(guest.all_idle());
  guest.settle();
  CHECK_EQ(guest.lane(1).stats().send_failed, 0u);
  guest.back = {};
  guest.port.further(1).mute.clear();
  CHECK_EQ(guest.disconnect(), ok);
  guest.left_out = 1; // the frame, which nobody may touch
  CHECK_EQ(guest.memory.out, 1);
}

TEST_CASE("end: a lane destroyed before its core has given its frames back panics") {
  const auto [panicked, sentence] = vtr::testing::panics_with([] {
    lanes_fixture<2> guest;
    (void)guest.start_all();
    guest.pass(time::milliseconds(1));
    guest.port.hold_sends = true;
    (void)guest.send(1);
    std::string stopped;
    guest.begin_stop(stopped);
    for (int i = 0; i < 2000 && guest.lane(1).state() != lane_state::detached; ++i)
      guest.pass(time::milliseconds(1));
    guest.cores[0].still = true;
    guest.pass(time::seconds(2));
    if (guest.lane(1).state() == lane_state::returned)
      guest.nic.reset();
  });
  CHECK(panicked);
  CHECK(sentence.contains("state() == lane_state::none"));
}

TEST_CASE("end: destroyed while a core has its lane, it panics") {
  for (const bool ending : {false, true}) {
    const auto [panicked, sentence] = vtr::testing::panics_with([ending] {
      lanes_fixture<2> guest;
      (void)guest.start_all();
      guest.pass(time::milliseconds(1));
      guest.cores[0].still = true;
      std::string stopped;
      if (ending) {
        guest.begin_stop(stopped);
        guest.pass(time::milliseconds(10));
      }
      guest.nic.reset();
    });
    CHECK(panicked);
    CHECK(sentence.contains("lane_state::ending"));
  }
}

TEST_CASE("end: destroyed while no core has looked at a lane, it leaves the rest to the bus") {
  lanes_fixture<2> guest;
  guest.join_all();
  guest.cores[0].still = guest.cores[1].still = true;
  REQUIRE(guest.start() == ok);
  guest.nic.reset();
  CHECK(guest.all_idle());
  guest.pass(time::seconds(1)); // the host sees the further channels close first
  CHECK_EQ(guest.memory.out, 0);
  CHECK_EQ(guest.disconnect(), ok);
  CHECK_EQ(guest.memory.out, 0);
}
