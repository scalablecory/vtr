// The adapter that comes back (kept_adapter.hpp), on the simulated host and its switch ports.
#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>
#include <vtr/hyperv/guest.hpp>
#include <vtr/hyperv/kept_adapter.hpp>
#include <vtr/hyperv/testing/machine.hpp>
#include <vtr/hyperv/testing/netvsp_model.hpp>
#include <vtr/io/link_change.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

namespace {

namespace hv = vtr::hyperv;
namespace sim = vtr::hyperv::testing;
using hv::channel_message_type;
using vtr::time::milliseconds;
using vtr::time::seconds;

struct bare_net {
  sim::hypervisor hypervisor;
  sim::virtual_loop clock;
  sim::vmbus_host host{hypervisor, clock};
  sim::netvsp first{host}, second{host};
  sim::machine vm{host};
  vtr::time::instant start = clock.now();

  bare_net() { second.mac[5] = 4; }
  ~bare_net() {
    for (const std::string& each : host.violations)
      CHECK_EQ(each, std::string("no violation"));
  }
  template <class What>
  void at(double when, What what) {
    clock.after(vtr::time::duration{static_cast<std::int64_t>(when * 1e9)}, what);
  }
  [[nodiscard]] double now() const { return static_cast<double>((clock.now() - start).ns) / 1e9; }
};
struct net : bare_net {
  hv::kept_adapter card{vm};
};

// What the cable did: the second, and why it was out or the last byte of the address.
struct change {
  double when;
  std::string what;
};
using history = std::vector<change>;

vtr::task<void> watch(net& on, history& out, vtr::time::duration span) {
  vtr::io::cancel_source stop;
  const vtr::exec::executor::deadline end(on.vm.loop(), stop, on.vm.loop().now() + span);
  while (const auto in = co_await vtr::io::link_change(on.card, on.vm.loop(), stop.token()))
    out.push_back({on.now(), *in ? std::to_string(on.card.mac().bytes[5]) : on.card.why_gone()});
}
vtr::task<void> wait(bare_net& on, vtr::time::duration span) {
  (void)co_await on.vm.loop().sleep_for(span);
}
// The sizes of the first `count` frames, and how the last receive ended.
vtr::task<std::vector<std::size_t>> receive(net& on, std::size_t count, std::size_t room = 2048,
                                            vtr::io::cancel_token stop = {}) {
  std::vector<std::size_t> out;
  std::vector<std::byte> buffer(room);
  while (out.size() < count) {
    const auto got = co_await on.card.receive(vtr::lease::borrow(buffer), stop);
    if (got.status)
      out.push_back(got.buffer.size());
    else if (got.status.error() == vtr::io::error::message_too_long)
      out.push_back(0);
    else
      break;
  }
  co_return out;
}
vtr::task<std::vector<std::size_t>> receive_until(net& on, vtr::time::duration span) {
  vtr::io::cancel_source stop;
  const vtr::exec::executor::deadline end(on.vm.loop(), stop, on.vm.loop().now() + span);
  co_return co_await receive(on, 100, 2048, stop.token());
}
std::string said(hv::guest_error code) { return hv::describe(code); }
// A frame of 60 bytes to send. The bytes stay as they are, so that all may borrow them.
vtr::lease outgoing() {
  static std::vector<std::byte> bytes(60);
  auto frame = vtr::lease::borrow(bytes);
  frame.commit(bytes.size());
  return frame;
}

void check(const history& got, const history& wanted) {
  REQUIRE(got.size() == wanted.size());
  for (std::size_t i = 0; i < got.size(); ++i) {
    CHECK_EQ(got[i].what, wanted[i].what);
    CHECK(got[i].when >= wanted[i].when);
    CHECK(got[i].when <= wanted[i].when + 0.5); // looked at four times a second
  }
}

} // namespace

TEST_CASE("kept_adapter: one that is taken away is a cable that is out, and the next is found") {
  net on;
  on.host.add(on.first.device);
  on.at(5, [&] { on.host.rescind(on.first.device); });
  on.at(20, [&] { on.host.add(on.second.device); });
  history seen;
  on.vm.run(watch(on, seen, seconds(30)));
  check(seen, {{0, "3"}, {5, said(hv::guest_error::adapter_gone)}, {20, "4"}});
  CHECK_EQ(on.card.adapters(), std::uint64_t{2});
  CHECK_EQ(on.vm.pages_out(), 0);
}

TEST_CASE("kept_adapter: a receive waits across the adapters") {
  net on;
  on.host.add(on.first.device);
  on.at(5, [&] { on.host.rescind(on.first.device); });
  on.at(20, [&] { on.host.add(on.second.device); });
  on.at(25, [&] { on.second.arrive(sim::frame_bytes(99)); });
  const auto sizes = on.vm.run(receive(on, 1));
  CHECK(sizes == std::vector<std::size_t>{99});
  CHECK(on.now() >= 25);
}

TEST_CASE("kept_adapter: frames come in their order, and one too long is said") {
  net on;
  on.host.add(on.first.device);
  on.at(1, [&] {
    on.first.arrive({sim::frame_bytes(60), sim::frame_bytes(1514), sim::frame_bytes(61)});
  });
  const auto sizes = on.vm.run(receive(on, 3, 1000));
  CHECK(sizes == std::vector<std::size_t>({60, 0, 61}));
}

TEST_CASE("kept_adapter: a receive ends when it is asked to, with and without an adapter") {
  for (const bool there : {true, false}) {
    net on;
    if (there)
      on.host.add(on.first.device);
    CHECK(on.vm.run(receive_until(on, seconds(3))).empty());
    CHECK(on.now() >= 3);
    CHECK(on.now() < 3.1);
  }
}

TEST_CASE("kept_adapter: frames are sent, and those without an adapter are lost and counted") {
  net on;
  on.host.add(on.first.device);
  on.at(5, [&] { on.host.rescind(on.first.device); });
  const auto send = [](net& at) -> vtr::task<void> {
    (void)co_await at.vm.loop().sleep_for(seconds(1));
    CHECK(at.card.try_transmit(outgoing()).has_value());
    (void)co_await at.vm.loop().sleep_for(seconds(9));
    CHECK(at.card.try_transmit(outgoing()).has_value());
  };
  on.vm.run(send(on));
  CHECK_EQ(on.first.sent.size(), std::size_t{1});
  CHECK_EQ(on.card.frames_lost(), std::uint64_t{1});
}

TEST_CASE("kept_adapter: the switch port's cable, and what is said of it") {
  net on;
  CHECK_EQ(std::string(on.card.why_gone()), said(hv::guest_error::no_adapter));
  on.host.add(on.first.device);
  on.at(3, [&] { on.first.say_link(false); });
  on.at(6, [&] { on.first.say_link(true); });
  history seen;
  on.vm.run(watch(on, seen, seconds(10)));
  check(seen, {{0, "3"}, {3, said(hv::guest_error::adapter_unplugged)}, {6, "3"}});
  CHECK_EQ(on.card.adapters(), std::uint64_t{1});
}

TEST_CASE("kept_adapter: a host that says nothing any more is started anew, by its name") {
  net on;
  on.host.add(on.first.device);
  on.at(4, [&] { on.first.mute_rndis = {8}; }); // the keepalives
  on.at(30, [&] { on.first.mute_rndis.clear(); });
  history seen;
  on.vm.run(watch(on, seen, seconds(60)));
  REQUIRE(seen.size() >= 3);
  CHECK_EQ(seen[1].what, said(hv::guest_error::adapter_silent));
  CHECK_EQ(seen.back().what, std::string("3"));
  CHECK(on.card.adapters() >= 2);
}

TEST_CASE("kept_adapter: a silence that is over, or long ago, does not hurry the leave") {
  for (const bool kept : {true, false}) {
    net on;
    on.host.add(on.first.device);
    on.host.late[channel_message_type::unload] = seconds(3);
    on.at(4, [&] {
      on.first.mute_rndis = {8};
      if (kept) // the card is lost then, else it works again
        on.host.mute = {channel_message_type::gpadl_teardown};
    });
    on.at(30, [&] { on.first.mute_rndis.clear(); });
    on.vm.run(wait(on, seconds(200)));
    CHECK(on.vm.trouble() == nullptr);
    CHECK(on.now() >= 203);
  }
}

TEST_CASE("kept_adapter: a host that is silent about one that it took away is not waited for") {
  for (const bool just_now : {true, false}) {
    net on;
    on.host.answers_rescinded = false;
    on.host.late[channel_message_type::unload] = seconds(3);
    on.host.add(on.first.device);
    double given_up = 0;
    on.at(4, [&] { on.host.rescind(on.first.device); });
    const auto until_given_up = [](net& at, double& out, bool now) -> vtr::task<void> {
      while (at.card.withheld_pages() == 0 || at.now() < 5)
        (void)co_await at.vm.loop().sleep_for(milliseconds(250));
      out = at.now();
      (void)co_await at.vm.loop().sleep_for(seconds(now ? 1 : 100));
    };
    on.vm.run(until_given_up(on, given_up, just_now));
    CHECK(given_up > 5);
    CHECK((on.vm.trouble() != nullptr) == just_now);
  }
}

TEST_CASE("kept_adapter: after an adapter that worked the next is tried soon again") {
  net on;
  const auto usual = std::exchange(on.first.versions, {});
  on.first.refused_status = 2;
  on.host.add(on.first.device);
  on.at(20, [&] {
    on.first.versions = usual;
    on.first.refused_status = {};
  });
  on.at(150, [&] {
    on.host.rescind(on.first.device);
    on.host.add(on.second.device);
  });
  history seen;
  on.vm.run(watch(on, seen, seconds(250)));
  REQUIRE(seen.size() == 3);
  CHECK(seen[0].when >= 31); // the tries were 1, 2, 4, 8 and 16 s apart
  CHECK_EQ(seen[2].what, std::string("4"));
  CHECK(seen[2].when < 153);
}

TEST_CASE("kept_adapter: a receive that was canceled before takes no frame") {
  net on;
  on.host.add(on.first.device);
  on.at(1, [&] { on.first.arrive(sim::frame_bytes(99)); });
  on.at(3, [&] { on.first.arrive(sim::frame_bytes(70)); }); // ends the wait of one who lost that
  const auto twice = [](net& at) -> vtr::task<std::size_t> {
    (void)co_await at.vm.loop().sleep_for(seconds(2));
    vtr::io::cancel_source stop;
    stop.request_cancel();
    CHECK((co_await receive(at, 1, 2048, stop.token())).empty());
    const auto sizes = co_await receive(at, 1);
    co_return sizes.at(0);
  };
  CHECK_EQ(on.vm.run(twice(on)), std::size_t{99});
}

TEST_CASE("kept_adapter: an adapter that does not start is tried after 1, 2, 4 s and so on") {
  net on;
  on.first.versions = {}; // the host speaks no version that we know
  on.first.refused_status = 2;
  on.host.add(on.first.device);
  const auto starts = [](net& at) -> vtr::task<std::vector<double>> {
    std::vector<double> out;
    std::size_t tries = 0;
    for (int i = 0; i < 300 * 4; ++i) {
      (void)co_await at.vm.loop().sleep_for(milliseconds(250));
      const auto now = static_cast<std::size_t>(std::ranges::count(at.first.proposed, 0x60001u));
      if (now != tries)
        out.push_back(at.now());
      tries = now;
    }
    co_return out;
  };
  const auto when = on.vm.run(starts(on));
  // 0, then 1, 2, 4, 8, 16, 32, 60, 60 s later each.
  const std::vector<double> wanted = {0, 1, 3, 7, 15, 31, 63, 123, 183, 243};
  REQUIRE(when.size() == wanted.size());
  for (std::size_t i = 0; i < when.size(); ++i) {
    CHECK(when[i] >= wanted[i]);
    CHECK(when[i] <= wanted[i] + 1);
  }
  CHECK_EQ(std::string(on.card.why_gone()),
           std::string(hv::describe(hv::netvsc_error::no_version)));
  CHECK_EQ(on.vm.pages_out(), 0);
}

TEST_CASE("kept_adapter: a host that keeps the memory of an adapter it offers ends the network") {
  net on;
  on.host.add(on.first.device);
  on.at(4, [&] {
    on.first.mute_rndis = {8};
    on.host.mute = {channel_message_type::gpadl_teardown};
  });
  std::string text;
  const auto listen = [](net& at, std::string& out) -> vtr::task<void> {
    try {
      (void)co_await receive(at, 1);
    } catch (const vtr::io_failure& failed) {
      out = failed.what();
    }
    CHECK(!at.card.ready());
    // Its rings, its receive buffer and its work pages.
    CHECK_EQ(at.card.withheld_pages(), std::size_t{128 + 256 + 39});
    // What ended it stays the reason.
    CHECK_EQ(std::string(at.card.why_gone()), said(hv::guest_error::adapter_silent));
    bool thrown = false;
    try {
      (void)at.card.try_transmit(outgoing());
    } catch (const vtr::io_failure& failed) {
      thrown = failed.is(hv::guest_error::adapter_kept);
    }
    CHECK(thrown);
  };
  on.vm.run(listen(on, text));
  CHECK_EQ(text, said(hv::guest_error::adapter_kept));
  // The leave was answered, so all is back, and the next run has a network.
  CHECK(on.vm.trouble() == nullptr);
  CHECK_EQ(on.vm.pages_out(), 0);
  CHECK_EQ(on.card.withheld_pages(), std::size_t{0});
  on.first.mute_rndis.clear();
  on.host.mute.clear();
  history seen;
  on.vm.run(watch(on, seen, seconds(2)));
  REQUIRE(!seen.empty());
  CHECK_EQ(seen[0].what, std::string("3"));
}

TEST_CASE("kept_adapter: an adapter whose memory the host keeps counts whole, run after run") {
  net on;
  on.host.add(on.first.device);
  // It answers nothing about the adapter's end, and lets the machine go too late for two runs.
  on.at(1, [&] {
    on.host.mute = {channel_message_type::gpadl_teardown};
    on.host.late[channel_message_type::unload] = seconds(30);
  });
  on.vm.run(wait(on, seconds(2)));
  CHECK(on.vm.trouble() != nullptr);
  CHECK_EQ(on.card.withheld_pages(), std::size_t{423});
  std::string text;
  try {
    on.vm.run(wait(on, seconds(2)));
  } catch (const vtr::io_failure& failed) {
    text = failed.what();
  }
  CHECK_EQ(text, said(hv::guest_error::memory_kept));
  CHECK_EQ(on.card.withheld_pages(), std::size_t{423});
  on.host.mute.clear();
  on.host.late.clear();
  on.clock.follow(on.clock.now() + seconds(60));
  on.vm.run(wait(on, seconds(2)));
  CHECK_EQ(on.card.withheld_pages(), std::size_t{0});
  CHECK_EQ(on.vm.pages_out(), 0);
}

TEST_CASE("kept_adapter: a machine that is destroyed before its card says so") {
  const auto destroy = [](bool machine_first) {
    sim::hypervisor hypervisor;
    sim::virtual_loop clock;
    sim::vmbus_host host(hypervisor, clock);
    std::optional<sim::machine> vm(std::in_place, host);
    std::optional<hv::kept_adapter> card(std::in_place, *vm);
    if (!machine_first)
      card.reset();
    vm.reset();
  };
  CHECK(vtr::testing::panics([&] { destroy(true); }));
  destroy(false);
}

TEST_CASE("kept_adapter: each adapter gets memory, also when the host keeps that of all before") {
  net on;
  on.host.answers_rescinded = false; // it says nothing of what it took away
  const auto swap = [&] {
    on.host.rescind(on.first.device);
    on.host.add(on.first.device);
  };
  on.host.add(on.first.device);
  for (int i = 1; i <= 10; ++i)
    on.at(100.0 * i, swap);
  std::size_t withheld = 0, of_card = 0;
  on.at(1190, [&] {
    withheld = on.vm.bus().withheld_pages();
    of_card = on.card.withheld_pages();
    CHECK(on.card.link_up());
  });
  on.vm.run(wait(on, seconds(1200)));
  // Of an adapter's memory what was shared, and the 39 pages with the driver's own messages.
  const std::size_t set = 2 * 64 + 256 + 39;
  CHECK_EQ(withheld, 10 * set);
  CHECK_EQ(of_card, withheld);
  CHECK_EQ(on.card.adapters(), std::uint64_t{11});
  // The leave gave all of it back.
  CHECK_EQ(on.vm.bus().withheld_pages(), std::size_t{0});
  CHECK_EQ(on.vm.pages_out(), 0);
  CHECK_EQ(on.card.withheld_pages(), std::size_t{0});
  // And the next run counts its own, and none of one that came back.
  on.at(5, [&] {
    on.host.answers_rescinded = true;
    swap();
  });
  on.at(50, [&] {
    on.host.answers_rescinded = false;
    swap();
  });
  on.at(100, [&] { of_card = on.card.withheld_pages(); });
  on.vm.run(wait(on, seconds(101)));
  CHECK_EQ(of_card, set);
}

TEST_CASE("kept_adapter: a new card for each try costs no memory, however late the host answers") {
  bare_net on;
  on.host.late[channel_message_type::unload] = seconds(3);
  on.host.add(on.first.device);
  const auto fail = [](bare_net& at) -> vtr::task<void> {
    (void)co_await at.vm.loop().sleep_for(seconds(2));
    throw std::runtime_error("the program's own");
  };
  for (int i = 0; i < 4; ++i) {
    hv::kept_adapter card(on.vm);
    std::string text;
    try {
      on.vm.run(fail(on));
    } catch (const std::exception& failed) {
      text = failed.what();
    }
    CHECK_EQ(text, std::string("the program's own"));
    CHECK_EQ(card.adapters(), std::uint64_t{1});
    CHECK(on.vm.trouble() != nullptr);
  }
  CHECK(on.vm.pages_out() > 0);
  on.vm.run(wait(on, seconds(1)));
  CHECK_EQ(on.vm.pages_out(), 0);
}

TEST_CASE("kept_adapter: a silent adapter that was taken away since does not hurry the leave") {
  for (const bool answers : {true, false}) {
    net on;
    on.host.answers_rescinded = answers;
    on.host.late[channel_message_type::unload] = seconds(3);
    on.host.add(on.first.device);
    on.at(4, [&] { on.first.mute_rndis = {2, 8}; }); // the next one does not start
    on.at(100, [&] { on.host.rescind(on.first.device); });
    on.vm.run(wait(on, seconds(3700)));
    CHECK(on.vm.trouble() == nullptr);
    CHECK_EQ(std::string(on.card.why_gone()), said(hv::guest_error::adapter_silent));
    CHECK(on.now() >= 3703); // the leave had its three seconds
  }
}

TEST_CASE("kept_adapter: the frames under way when an adapter is taken away are counted") {
  for (const bool answers : {true, false}) {
    int back = 0;
    net on;
    on.host.answers_rescinded = answers;
    on.first.hold_sends = true;
    on.host.add(on.first.device);
    on.at(5, [&] { on.host.rescind(on.first.device); });
    const auto send = [](net& at, int& out_back) -> vtr::task<int> {
      static std::array<std::byte, 64> bytes;
      (void)co_await at.vm.loop().sleep_for(seconds(1));
      for (int i = 0; i < 20; ++i) {
        vtr::lease frame(
            bytes.data(), 64, [](void* count, std::byte*) noexcept { ++*static_cast<int*>(count); },
            &out_back);
        frame.commit(60);
        CHECK(at.card.try_transmit(std::move(frame)).has_value());
      }
      (void)co_await at.vm.loop().sleep_for(seconds(60));
      co_return out_back;
    };
    const int before = on.vm.run(send(on, back));
    CHECK_EQ(before, answers ? 20 : 0); // a silent host keeps them
    CHECK_EQ(back, 20);                 // until the machine leaves
    CHECK_EQ(on.card.frames_lost(), std::uint64_t{20});
  }
}

TEST_CASE(
    "kept_adapter: there is a place for as many frames as it says, though the host reads none") {
  net on;
  on.host.add(on.first.device);
  const auto fill = [](net& at) -> vtr::task<std::size_t> {
    // Two pages for a frame, as for a header at the worst.
    alignas(4096) static std::array<std::byte, 8192> pages;
    (void)co_await at.vm.loop().sleep_for(seconds(1));
    at.first.hold_sends = true;
    at.first.channel()->paused = true;
    const std::size_t places = at.card.tx_places();
    CHECK(at.card.has_room(places) && !at.card.has_room(places + 1));
    std::size_t sent = 0;
    const auto send = [&] {
      vtr::lease frame = vtr::lease::borrow(std::span(pages).subspan(4096 - 700, 1400));
      frame.commit(1400);
      return at.card.try_transmit(std::move(frame)).has_value();
    };
    while (sent < places && send())
      ++sent;
    CHECK_EQ(sent, places);
    CHECK_EQ(at.card.tx_in_flight(), places);
    CHECK(!at.card.has_room(1));
    while (send())
      ++sent;
    CHECK(sent < places * 3 / 2); // it says no fewer than it has to
    at.host.resume(*at.first.channel());
    at.first.release_sends(10);
    (void)co_await at.vm.loop().sleep_for(seconds(1));
    CHECK_EQ(at.card.tx_in_flight(), sent - 10);
    at.first.release_sends();
    at.first.hold_sends = false;
    (void)co_await at.vm.loop().sleep_for(seconds(1));
    co_return places;
  };
  CHECK(on.vm.run(fill(on)) > 1'500);
  CHECK_EQ(on.card.tx_in_flight(), 0u);
}

TEST_CASE("kept_adapter: after one that does not start the next is tried at once") {
  net on;
  on.first.versions = {};
  on.first.refused_status = 2;
  on.host.add(on.first.device);
  on.host.add(on.second.device);
  history seen;
  on.vm.run(watch(on, seen, seconds(100)));
  check(seen, {{0, "4"}});
}

TEST_CASE("kept_adapter: a silent host stays the reason while its answer is owed") {
  net on;
  on.host.mute = {channel_message_type::open, channel_message_type::unload};
  on.host.add(on.first.device);
  std::vector<std::string> why;
  std::size_t withheld = 0;
  for (const double when : {10.5, 20.0, 40.0})
    on.at(when, [&] {
      why.emplace_back(on.card.why_gone());
      withheld = on.card.withheld_pages();
    });
  on.vm.run(wait(on, seconds(41)));
  CHECK(why == std::vector<std::string>(3, said(hv::guest_error::adapter_silent)));
  CHECK_EQ(withheld, std::size_t{128}); // the rings, once
  CHECK(on.now() >= 42);                // and so the leave has a second
  CHECK(on.now() < 42.5);
}

TEST_CASE("kept_adapter: a program that ends as its card is lost ends within a second") {
  net on;
  on.host.add(on.first.device);
  on.at(1, [&] {
    on.first.rndis_status[8] = 0xc0000001; // a keepalive that is refused
    on.host.mute = {channel_message_type::gpadl_teardown, channel_message_type::unload};
  });
  double ended = 0;
  const auto until_lost = [](net& at, double& out_ended) -> vtr::task<void> {
    try {
      (void)co_await receive(at, 1);
    } catch (const vtr::io_failure&) {
      out_ended = at.now();
    }
  };
  on.vm.run(until_lost(on, ended));
  CHECK(ended > 1);
  CHECK(on.now() >= ended + 1);
  CHECK(on.now() < ended + 1.5);
}

TEST_CASE("kept_adapter: outside of run() a receive and a look at the cable say so") {
  CHECK(vtr::testing::panics([] {
    net on;
    std::array<std::byte, 64> room;
    (void)on.card.receive(vtr::lease::borrow(room)).await_ready();
  }));
  CHECK(vtr::testing::panics([] {
    net on;
    (void)on.card.link_changed();
  }));
}

TEST_CASE("kept_adapter: one that is made after run() has begun says so") {
  const auto make = [](bare_net& at) -> vtr::task<void> {
    const hv::kept_adapter late(at.vm);
    co_return;
  };
  CHECK(vtr::testing::panics([&] {
    bare_net on;
    on.vm.run(make(on));
  }));
  bare_net on;
  on.vm.run(wait(on, seconds(1)));
  const hv::kept_adapter between(on.vm); // and between two runs it may be made
}

TEST_CASE("kept_adapter: one that is destroyed while run() keeps it says so") {
  const auto [ended, sentence] = vtr::testing::panics_with([] {
    bare_net on;
    on.host.add(on.first.device); // so the card has a driver at work, which also ends here
    std::optional<hv::kept_adapter> card(on.vm);
    on.at(1, [&] { card.reset(); });
    on.vm.run(wait(on, seconds(2)));
  });
  CHECK(ended);
  CHECK(sentence.contains("a device is destroyed while run() works with it"));
  // After a run it may go, also when that failed and the host let nothing go.
  bare_net on;
  const auto fails = [](bare_net& at) -> vtr::task<void> {
    co_await wait(at, seconds(2));
    throw std::runtime_error("the program's own");
  };
  for (const bool well : {true, false}) {
    std::optional<hv::kept_adapter> card(on.vm);
    if (!well)
      on.host.mute.insert(channel_message_type::unload);
    bool returned = false;
    try {
      on.vm.run(well ? wait(on, seconds(2)) : fails(on));
      returned = true;
    } catch (const std::runtime_error&) { // its own
    }
    CHECK_EQ(returned, well);
    card.reset();
    if (well)
      on.vm.run(wait(on, seconds(2))); // the machine has forgotten it
  }
}

namespace {
struct frame_log {
  std::vector<std::size_t> sizes;
  std::vector<int> last; // each frame's last byte
  bool ended = false;
};
// With the card's own page, until `count` frames came or `stop`.
vtr::task<void> look(net& on, std::size_t count, vtr::io::cancel_token stop, frame_log& out) {
  while (out.sizes.size() < count) {
    const auto frame = co_await on.card.receive(stop);
    if (!frame) {
      out.ended = true;
      co_return;
    }
    out.sizes.push_back(frame->size());
    out.last.push_back(std::to_integer<int>(frame->back()));
  }
}
vtr::task<void> look_for(net& on, vtr::time::duration span, frame_log& out) {
  vtr::io::cancel_source stop;
  const vtr::exec::executor::deadline end(on.vm.loop(), stop, on.vm.loop().now() + span);
  co_await look(on, 100, stop.token(), out);
}
} // namespace

TEST_CASE("kept_adapter: a program without buffers sees each frame in the card's one page") {
  net on;
  on.host.add(on.first.device);
  auto one = sim::frame_bytes(60), two = sim::frame_bytes(1514), three = sim::frame_bytes(61);
  one.back() = std::byte{1}, two.back() = std::byte{2}, three.back() = std::byte{3};
  // Nobody asked the host for a frame that is longer than a page: it is dropped.
  on.first.section_bytes = 8192; // or it does not come at all
  on.at(1, [&] { on.first.arrive({one, sim::frame_bytes(4097), two}); });
  on.at(5, [&] { on.host.rescind(on.first.device); });
  on.at(20, [&] { on.host.add(on.second.device); });
  on.at(25, [&] { on.second.arrive(three); }); // it waits across the adapters
  frame_log seen;
  on.vm.run(look_for(on, seconds(30), seen));
  CHECK(seen.sizes == std::vector<std::size_t>({60, 1514, 61}));
  CHECK(seen.last == std::vector<int>({1, 2, 3}));
  CHECK_EQ(on.first.no_section, 0); // the long one did come
  CHECK(seen.ended);                // and it says when it was stopped
  CHECK(on.now() >= 30);
  CHECK(on.now() < 30.1);
  CHECK_EQ(on.vm.pages_out(), 1); // which the card has until it ends
}

TEST_CASE("kept_adapter: without memory for its page a receive throws, and the next one tries "
          "again") {
  net on;
  on.host.add(on.first.device);
  for (const double when : {4, 6})
    on.at(when, [&] { on.first.arrive(sim::frame_bytes(60)); });
  const auto both = [](net& at) -> vtr::task<int> {
    int refused = 0;
    (void)co_await at.vm.loop().sleep_for(seconds(2));
    at.vm.no_memory = true;
    frame_log seen;
    try {
      co_await look(at, 1, {}, seen);
    } catch (const vtr::out_of_space& no) {
      refused = no.is(hv::guest_error::no_memory);
    }
    at.vm.no_memory = false;
    co_await look(at, 1, {}, seen);
    CHECK_EQ(seen.sizes.size(), std::size_t{1});
    at.vm.no_memory = true; // the page that it has is enough for the next
    co_await look(at, 2, {}, seen);
    at.vm.no_memory = false;
    CHECK_EQ(seen.sizes.size(), std::size_t{2});
    co_return refused;
  };
  CHECK_EQ(on.vm.run(both(on)), 1);
}

TEST_CASE("kept_adapter: a page's receive throws when the network is lost, and works again in the "
          "next run") {
  net on;
  on.host.add(on.first.device);
  on.at(1, [&] {
    on.first.rndis_status[8] = 0xc0000001; // a keepalive that is refused
    on.host.mute = {channel_message_type::gpadl_teardown};
  });
  frame_log seen;
  const auto until_lost = [](net& at, frame_log& out) -> vtr::task<bool> {
    bool lost = false;
    try {
      co_await look(at, 1, {}, out);
    } catch (const vtr::io_failure& why) {
      lost = why.is(hv::guest_error::adapter_kept);
    }
    co_return lost;
  };
  CHECK(on.vm.run(until_lost(on, seen)));
  on.host.mute.clear();
  on.first.rndis_status[8] = 0;
  on.at(1000, [&] { on.first.arrive(sim::frame_bytes(77)); });
  on.vm.run(look(on, 1, {}, seen));
  CHECK(seen.sizes == std::vector<std::size_t>{77});
}

TEST_CASE("kept_adapter: no memory is a reason, and is tried again") {
  net on;
  on.host.add(on.first.device);
  on.vm.no_memory = true;
  std::string why;
  on.at(5, [&] {
    why = on.card.why_gone();
    on.vm.no_memory = false;
  });
  history seen;
  on.vm.run(watch(on, seen, seconds(20)));
  CHECK_EQ(why, said(hv::guest_error::no_memory));
  REQUIRE(seen.size() == 1);
  CHECK_EQ(seen[0].what, std::string("3"));
}

TEST_CASE("kept_adapter: a program that ends while the host is silent ends within seconds") {
  net on;
  on.host.add(on.first.device);
  on.at(4, [&] {
    on.first.mute_rndis = {8};
    on.host.mute = {channel_message_type::gpadl_teardown, channel_message_type::unload};
  });
  // The adapter has been given up for some seconds, and is being put back.
  on.vm.run(wait(on, seconds(16)));
  REQUIRE(on.vm.trouble() != nullptr);
  CHECK_EQ(std::string(on.vm.trouble()), said(hv::guest_error::memory_kept));
  CHECK(on.now() >= 17);
  CHECK(on.now() < 17.5);
}

TEST_CASE("kept_adapter: run after run") {
  net on;
  on.host.add(on.first.device);
  for (int i = 0; i < 3; ++i) {
    history seen;
    on.vm.run(watch(on, seen, seconds(2)));
    CHECK(!seen.empty());
    CHECK_EQ(on.vm.pages_out(), 0);
  }
  CHECK_EQ(on.card.adapters(), std::uint64_t{3});
}

TEST_CASE("kept_adapter: which options are refused") {
  CHECK(hv::adapter_options{}.valid());
  CHECK(!hv::adapter_options{.ring_pages = 1}.valid());
  CHECK(!hv::adapter_options{.receive_pages = 0}.valid());
  CHECK(hv::adapter_options{.receive_pages = 3840}.valid());
  CHECK(!hv::adapter_options{.receive_pages = 3841}.valid());
}
