// The network driver's own keepalives ([MS-RNDIS] 3.1.2): one is sent when the host has said
// nothing for a while, and a host that does not answer it, or answers with a failure, ends the
// device. The default time is 5 s, at most a quarter more.
#include "netvsc_fixture.hpp"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using hyperv::error;
using model::frame_bytes;
using model::netvsc_fixture;
using model::said;
using model::words;

namespace {

const std::string ok = "ok", sent = "sent";
constexpr std::uint32_t keepalive = 8, keepalive_reply = 0x80000008;
constexpr time::duration idle = time::milliseconds(6300); // one is sent within it

// A device that has started, with nothing said since.
struct running : netvsc_fixture<> {
  running() {
    CHECK_EQ(start(), ok);
    pass(time::microseconds(1));
  }
  std::size_t asked() const { return port.keepalives_heard.size(); }
  std::size_t heard(std::uint32_t rndis_type) const {
    return static_cast<std::size_t>(std::ranges::count(port.heard, 1000 + rndis_type));
  }
  bool alive() { return send(60) == sent; }
  // Takes the frame that arrived.
  void take() {
    frame_bytes got;
    CHECK_EQ(receive(got), ok);
  }
  // Ends as the host was not heard, and can be started again. RNDIS's RESET (6) is never sent.
  void check_ended(const std::string& why) {
    frame_bytes got;
    CHECK_EQ(send(60), why); // first, as a receive gives the device more time to end
    CHECK_EQ(receive(got), why);
    CHECK(!nic->link_up());
    CHECK_EQ(heard(3), std::size_t{0});
    CHECK_EQ(stop(), ok);
    CHECK_EQ(heard(3), std::size_t{1}); // HALT, on the channel that still works
    CHECK_EQ(heard(6), std::size_t{0});
    port.mute_rndis.clear();
    port.rndis_status.clear();
    CHECK_EQ(start(), ok);
  }
};

task<void> stop_after(netvsc_fixture<>& f, time::duration span) {
  (void)co_await f.ex.sleep_for(span);
  f.back = co_await f.nic->stop();
}

} // namespace

TEST_CASE("a keepalive is sent after each idle time, and not before") {
  running f;
  f.pass(time::milliseconds(4900));
  CHECK_EQ(f.asked(), std::size_t{0});
  f.pass(time::milliseconds(200)); // the start itself is over, and puts nothing off
  CHECK_EQ(f.asked(), std::size_t{1});
  f.pass(time::seconds(60));
  CHECK(f.asked() >= 10 && f.asked() <= 13);
  CHECK_EQ(f.nic->stats().keepalives, std::uint64_t{f.asked()});
  CHECK_EQ(f.nic->stats().unexpected, std::uint64_t{0});
  CHECK(f.alive());
  // Each is a request of its own.
  words ids = f.port.keepalives_heard;
  std::ranges::sort(ids);
  CHECK(std::ranges::adjacent_find(ids) == ids.end());
}
TEST_CASE("the idle time is the caller's to choose, and not none") {
  netvsc_fixture<> f;
  CHECK_EQ(f.start({.keepalive_idle = time::milliseconds(100)}), ok);
  f.pass(time::seconds(1));
  CHECK(f.port.keepalives_heard.size() >= 7 && f.port.keepalives_heard.size() <= 10);
  hyperv::netvsc_config config{.vp = 0, .out_ring_bytes = 8192, .slots = f.slots};
  CHECK(config.valid());
  config.keepalive_idle = time::microseconds(999);
  CHECK(!config.valid());
}
TEST_CASE("whatever the host sends puts the keepalive off, taken by anybody or not") {
  running frames, news, untaken;
  for (int i = 0; i < 10; ++i) {
    frames.port.arrive(frames.frame(80));
    frames.take();
    frames.pass(time::seconds(4));
    news.port.say_link(true);
    news.pass(time::seconds(4));
  }
  CHECK_EQ(frames.asked(), std::size_t{0});
  CHECK_EQ(news.asked(), std::size_t{0});
  for (int i = 0; i < 40; ++i) { // more than the host has room for
    untaken.port.arrive(untaken.frame(80));
    untaken.pass(time::milliseconds(100));
  }
  untaken.pass(time::seconds(4));
  CHECK_EQ(untaken.asked(), std::size_t{0});
}
TEST_CASE("what the device sends, and the host only completes, does not put it off") {
  running f;
  for (int i = 0; i < 10; ++i) {
    CHECK_EQ(f.send(60), sent);
    f.pass(time::seconds(1));
  }
  CHECK_EQ(f.asked(), std::size_t{1});
}
TEST_CASE("a message that makes no sense does not put it off") {
  running f;
  for (int i = 0; i < 6; ++i) {
    f.port.say_rndis({keepalive_reply, 12, 0}); // too short
    f.pass(time::seconds(1));
  }
  f.pass(time::milliseconds(300));
  CHECK_EQ(f.asked(), std::size_t{1});
  CHECK_EQ(f.nic->stats().receive_malformed, std::uint64_t{6});
}

TEST_CASE("a keepalive that is not answered ends the device, after another idle time") {
  running f;
  f.port.mute_rndis = {keepalive};
  f.pass(time::milliseconds(9900));
  CHECK_EQ(f.asked(), std::size_t{1});
  CHECK(f.alive());
  f.pass(time::milliseconds(2800));
  CHECK_EQ(f.asked(), std::size_t{1});
  f.check_ended(said(error::host_timeout));
}
TEST_CASE("a waiting receive hears that a keepalive was not answered") {
  running f;
  f.port.mute_rndis = {keepalive};
  frame_bytes got;
  CHECK_EQ(f.receive(got), said(error::host_timeout));
  CHECK((f.loop.now().ns) < time::seconds(14).ns);
}
TEST_CASE("a keepalive answered with a failure ends the device") {
  running f;
  f.port.rndis_status[keepalive] = 0xc0000001;
  f.pass(idle);
  CHECK_EQ(f.asked(), std::size_t{1});
  f.check_ended(said(hyperv::netvsc_error::refused));
}
TEST_CASE("an answer that comes late, but within the time, is as good") {
  running f;
  f.port.mute_rndis = {keepalive};
  f.pass(idle);
  CHECK_EQ(f.asked(), std::size_t{1});
  f.pass(time::seconds(3));
  f.port.say_rndis({keepalive_reply, 16, f.port.keepalives_heard[0], 0});
  f.port.mute_rndis.clear();
  f.pass(time::seconds(60));
  CHECK(f.asked() > 9);
  CHECK(f.alive());
  CHECK_EQ(f.nic->stats().unexpected, std::uint64_t{0});
}
TEST_CASE("an answer that is there when the time is up counts, whatever it lies behind") {
  for (const int before_it : {0, 64, 200}) {
    netvsc_fixture<> f;
    CHECK_EQ(f.start({.receive_pages = 64}), ok);
    f.port.mute_rndis = {keepalive};
    f.loop.after(time::seconds(10), [&] { // to the nanosecond when the device is given up
      for (int i = 0; i < before_it; ++i)
        f.port.say(6, 0, 0, {}, {134, 0});
      f.port.say_rndis({keepalive_reply, 16, f.port.keepalives_heard.at(0), 0});
    });
    f.pass(time::milliseconds(9999));
    CHECK_EQ(f.port.keepalives_heard.size(), std::size_t{1});
    CHECK_EQ(f.send(60), sent);
    f.pass(time::milliseconds(2));
    CHECK_EQ(f.send(60), sent);
    f.port.mute_rndis.clear();
    f.pass(time::seconds(30));
    CHECK_EQ(f.send(60), sent);
  }
}
TEST_CASE("a wrong answer is counted, and the right one is still waited for") {
  for (const bool right_follows : {false, true}) {
    running f;
    f.port.mute_rndis = {keepalive};
    f.pass(idle);
    const std::uint32_t id = f.port.keepalives_heard[0];
    const std::uint64_t before = f.nic->stats().unexpected;
    f.port.say_rndis({keepalive_reply, 16, id + 1, 0});          // to another
    f.port.say_rndis({keepalive_reply, 16, id - 1, 0xc0000001}); // a failure of another
    f.port.say_rndis({0x80000005, 16, id, 0});                   // of another kind
    f.pass(time::microseconds(1));
    CHECK_EQ(f.nic->stats().unexpected, before + 3);
    CHECK(f.alive());
    if (right_follows)
      f.port.say_rndis({keepalive_reply, 16, id, 0});
    f.port.mute_rndis.clear();
    f.pass(idle);
    CHECK_EQ(f.asked(), std::size_t{right_follows ? 2u : 1u});
    if (right_follows)
      CHECK(f.alive());
    else
      f.check_ended(said(error::host_timeout));
  }
}
TEST_CASE("an answer to no keepalive is counted and changes nothing") {
  running f;
  f.port.say_rndis({keepalive_reply, 16, 1, 0xc0000001});
  f.pass(idle);
  CHECK_EQ(f.nic->stats().unexpected, std::uint64_t{1});
  const std::uint32_t id = f.port.keepalives_heard[0];
  f.port.say_rndis({keepalive_reply, 16, id, 0xc0000001}); // the same again
  f.pass(time::microseconds(1));
  CHECK_EQ(f.nic->stats().unexpected, std::uint64_t{2});
  CHECK(f.alive());
}
TEST_CASE(
    "other traffic keeps the device alive while an answer is missing, and no second is sent") {
  // [MS-RNDIS] 3.1.4: only one request may be outstanding.
  running f;
  f.port.mute_rndis = {keepalive};
  f.pass(idle);
  for (int i = 0; i < 10; ++i) {
    f.port.arrive(f.frame(80));
    f.take();
    f.pass(time::seconds(4));
  }
  CHECK(f.alive());
  CHECK_EQ(f.asked(), std::size_t{1});
  f.pass(time::milliseconds(2300)); // with the 4 s above, one idle time and not two
  CHECK_EQ(f.asked(), std::size_t{1});
  f.check_ended(said(error::host_timeout));
}

TEST_CASE("a keepalive the host's side refuses to carry is sent again once the host is heard") {
  running f;
  f.port.send_status = 2;
  f.pass(idle);
  CHECK_EQ(f.nic->stats().keepalives, std::uint64_t{1});
  f.port.send_status = 1;
  f.port.arrive(f.frame(80));
  f.take();
  f.pass(idle);
  CHECK_EQ(f.nic->stats().keepalives, std::uint64_t{2});
  f.pass(time::seconds(30));
  CHECK(f.alive());

  running silent; // and if it is not heard, that is the end
  silent.port.send_status = 2;
  silent.pass(time::seconds(13));
  silent.port.send_status = 1;
  CHECK_EQ(silent.nic->stats().keepalives, std::uint64_t{1});
  silent.check_ended(said(error::host_timeout));
}
TEST_CASE("a keepalive that finds no room in the ring is sent when there is some") {
  for (const bool resumes : {true, false}) {
    netvsc_fixture<> f;
    CHECK_EQ(f.start({.ring_pages = 6, .out_pages = 2}), ok);
    f.port.channel()->paused = true;
    std::size_t frames = 0;
    while (f.send(60) == sent)
      ++frames;
    CHECK(frames < f.slots.sends); // it is the ring that is full
    f.pass(idle);
    CHECK(f.port.keepalives_heard.empty());
    CHECK_EQ(f.nic->stats().keepalives, std::uint64_t{0});
    if (resumes) {
      f.host.resume(*f.port.channel());
      f.pass(time::milliseconds(1));
      CHECK_EQ(f.port.keepalives_heard.size(), std::size_t{1});
      f.pass(time::seconds(30));
      CHECK_EQ(f.send(60), sent);
    } else {
      f.pass(idle);
      CHECK_EQ(f.send(60), said(error::host_timeout));
      f.host.resume(*f.port.channel());
    }
  }
}
TEST_CASE("no second keepalive is written over one the host may still read") {
  running f;
  f.port.keep_control = true; // the first is answered, and its packet never completed
  f.pass(time::milliseconds(9900));
  CHECK_EQ(f.asked(), std::size_t{1});
  CHECK(f.alive());
  f.pass(time::seconds(10));
  CHECK_EQ(f.asked(), std::size_t{1});
  CHECK_EQ(f.send(60), said(error::host_timeout));
}
TEST_CASE("no keepalive is sent while the device starts") {
  netvsc_fixture<> f;
  f.port.mute_rndis = {4}; // the first question after INITIALIZE
  CHECK_EQ(f.start({}, {}, time::seconds(30)), said(error::host_timeout));
  CHECK(f.port.keepalives_heard.empty());
}

TEST_CASE("a stop ends the keepalives, and the next start begins them again") {
  running f;
  f.pass(time::seconds(4));
  CHECK_EQ(f.ex.armed_timers(), std::size_t{1});
  CHECK_EQ(f.stop(), ok);
  CHECK_EQ(f.ex.armed_timers(), std::size_t{0});
  f.pass(time::seconds(60));
  CHECK_EQ(f.asked(), std::size_t{0});
  CHECK_EQ(f.start(), ok);
  f.pass(time::milliseconds(4900)); // what was left of the first life does not count
  CHECK_EQ(f.asked(), std::size_t{0});
  f.pass(time::milliseconds(1400));
  CHECK_EQ(f.asked(), std::size_t{1});
}
TEST_CASE("a stop with a keepalive unanswered takes its leave in the time allowed") {
  running f;
  f.port.mute_rndis = {keepalive};
  f.pass(idle);
  CHECK_EQ(f.asked(), std::size_t{1});
  const auto before = f.loop.now();
  CHECK_EQ(f.stop(), ok);
  CHECK((f.loop.now() - before).ns < time::seconds(4).ns);
  CHECK_EQ(f.heard(3), std::size_t{1}); // HALT
}
TEST_CASE("no keepalive is sent while the device stops") {
  running f;
  f.port.hold_sends = true; // so that the stop waits for 1 s before it goes on
  CHECK_EQ(f.send(60), sent);
  f.pass(time::milliseconds(4900));
  CHECK_EQ(f.stop(), ok);
  CHECK_EQ(f.asked(), std::size_t{0});
}
TEST_CASE("a stop at the moment when the host is given up still says HALT") {
  netvsc_fixture<> f;
  CHECK_EQ(f.start(), ok);
  f.port.mute_rndis = {keepalive};
  f.run_all(stop_after(f, time::seconds(10)));
  CHECK_EQ(f.port.keepalives_heard.size(), std::size_t{1});
  CHECK_EQ(std::ranges::count(f.port.heard, 1003u), std::ptrdiff_t{1});
}
TEST_CASE("a keepalive refused while the device stops does not cut the leave-taking short") {
  running f;
  f.port.mute_rndis = {keepalive};
  f.pass(idle);
  f.loop.after(time::milliseconds(100), [&] {
    f.port.say_rndis({keepalive_reply, 16, f.port.keepalives_heard.at(0), 0xc0000001});
  });
  CHECK_EQ(f.stop(), ok);
  CHECK_EQ(f.heard(3), std::size_t{1});
}
TEST_CASE("a device that ended, or is destroyed, has no timer left") {
  running halted;
  halted.port.say_rndis({3, 12, 0});
  halted.pass(time::microseconds(1));
  CHECK_EQ(halted.ex.armed_timers(), std::size_t{0});
  CHECK_EQ(halted.stop(), ok);
  CHECK_EQ(halted.heard(3), std::size_t{0}); // it said HALT first

  running destroyed;
  destroyed.nic.reset();
  CHECK_EQ(destroyed.ex.armed_timers(), std::size_t{0});
}
