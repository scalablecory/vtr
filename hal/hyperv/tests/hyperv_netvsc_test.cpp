// The network driver's life on the simulated switch port: the shared packet contract on every
// kind of host, what is said when starting and stopping, hosts that refuse, are silent or talk
// nonsense, and whose memory is whose when the channel ends under it.
#include "netvsc_fixture.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>
#include <vtr/coro/detached.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using hyperv::error;
using hyperv::netvsc_error;
using hyperv::nvsp_version;
using model::netvsc_fixture;
using model::netvsc_options;
using model::said;
using model::words;

namespace {

const std::string ok = "ok";
using heard = std::vector<std::uint32_t>;

// The ways the known hosts differ.
struct host_kind {
  const char* name;
  std::function<void(model::netvsp&)> make;
};
const std::array host_kinds = {
    host_kind{"whole sections, 6.1", [](model::netvsp&) {}},
    host_kind{"exact lengths, version 5",
              [](model::netvsp& port) {
                port.whole_sections = false;
                port.data_at = 60;
                port.versions = {0x2, 0x30002, 0x40000, 0x50000};
                port.refused_status = 2;
              }},
    host_kind{"frames at odd offsets, version 1",
              [](model::netvsp& port) {
                port.whole_sections = false;
                port.data_at = 63;
                port.versions = {0x2};
              }},
};

io::testing::report contract(const host_kind& kind, const char* name) {
  netvsc_fixture<> f;
  kind.make(f.port);
  CHECK_EQ(f.start(), ok);
  return io::testing::run_packet_case(f, name);
}

} // namespace

TEST_CASE("the packet contract holds on every kind of host") {
  for (const host_kind& kind : host_kinds)
    for (const char* const name : io::testing::packet_case_names) {
      const io::testing::report r = contract(kind, name);
      CHECK_EQ(std::string(kind.name) + ", " + name + ": " + (r.ok() ? "ok" : r.expr),
               std::string(kind.name) + ", " + name + ": ok");
    }
}

TEST_CASE("starting asks for each thing once, in the order hosts insist on") {
  netvsc_fixture<> f;
  REQUIRE(f.start() == ok);
  CHECK(f.port.heard == heard({1, 125, 100, 101, 1002, 1004, 1004, 1004, 1005, 1005}));
  CHECK(f.nic->version() == nvsp_version::v6_1);
  CHECK_EQ(f.port.mtu, 1514u);
  CHECK_EQ(f.port.capabilities, 8u);
  CHECK(f.port.ndis == (std::array<std::uint32_t, 2>{6, 30}));
  CHECK_EQ(f.port.filter, 13u);
  CHECK_EQ(f.port.offloads.size(), 28u);
  CHECK(f.nic->mac() == (io::mac_address{{0x00, 0x15, 0x5d, 1, 2, 3}}));
  CHECK_EQ(f.nic->capabilities().mtu, 1500);
  CHECK(f.nic->link_up());
  CHECK_EQ(f.nic->stats().unexpected, 0u);
}

TEST_CASE("versions are proposed newest first until the host takes one") {
  for (const std::uint32_t refusal : {0u, 2u}) {
    netvsc_fixture<> f;
    f.port.versions = {0x2};
    f.port.refused_status = refusal;
    REQUIRE(f.start() == ok);
    CHECK(f.port.proposed == heard({0x60001, 0x60000, 0x50000, 0x40000, 0x30002, 0x2}));
    CHECK(f.nic->version() == nvsp_version::v1);
    // Version 1 knows no configuration, and an older NDIS.
    CHECK_EQ(std::ranges::count(f.port.heard, 125u), 0);
    CHECK(f.port.ndis == (std::array<std::uint32_t, 2>{6, 1}));
    CHECK_EQ(f.port.offloads.size(), 22u);
  }
  netvsc_fixture<> none;
  none.port.versions = {};
  CHECK_EQ(none.start(), said(netvsc_error::no_version));
  CHECK_EQ(none.stop(), ok);
}

TEST_CASE("the MTU is the smallest of what is asked for and what the host carries") {
  netvsc_fixture<> jumbo;
  jumbo.port.max_frame = 9000;
  REQUIRE(jumbo.start({.receive_pages = 64, .mtu = 9000}) == ok);
  CHECK_EQ(jumbo.port.mtu, 9014u);
  CHECK_EQ(jumbo.nic->capabilities().mtu, 9000);

  netvsc_fixture<> lowered;
  lowered.port.max_frame = 4000;
  REQUIRE(lowered.start({.receive_pages = 64, .mtu = 9000}) == ok);
  CHECK_EQ(lowered.nic->capabilities().mtu, 4000);

  // INITIALIZE bounds a whole transfer: the header, a tag's 16 bytes and Ethernet's 14 too.
  netvsc_fixture<> transfer;
  transfer.port.max_frame = 9000;
  transfer.port.edit = [](words& answer) {
    if (answer[0] == 0x80000002)
      answer[9] = 3074;
  };
  REQUIRE(transfer.start({.receive_pages = 64, .mtu = 9000}) == ok);
  CHECK_EQ(transfer.nic->capabilities().mtu, 3000);
}

TEST_CASE("a refusal or an impossible answer ends the start, and stop returns the memory") {
  struct refusal {
    const char* what;
    std::function<void(model::netvsp&)> make;
    netvsc_error expected;
  };
  const auto edited = [](std::uint32_t type, std::size_t word, std::uint32_t value) {
    return [=](model::netvsp& port) {
      port.edit = [=](words& answer) {
        if (answer[0] == type && word < answer.size())
          answer[word] = value;
      };
    };
  };
  const auto status = [](std::uint32_t object) {
    return [=](model::netvsp& port) { port.rndis_status[object] = 0xc0000001; };
  };
  const std::vector<refusal> refusals = {
      {"a version answered with another message", edited(2, 0, 102), netvsc_error::bad_reply},
      {"the receive buffer refused", edited(102, 1, 2), netvsc_error::refused},
      {"the receive buffer answered with another message", edited(102, 0, 2),
       netvsc_error::bad_reply},
      {"no section", edited(102, 2, 0), netvsc_error::bad_reply},
      {"two sections", edited(102, 2, 2), netvsc_error::bad_reply},
      {"a section not at the start", edited(102, 3, 8), netvsc_error::bad_reply},
      {"parts too small for a frame", edited(102, 4, 1557), netvsc_error::bad_reply},
      {"no parts", edited(102, 5, 0), netvsc_error::bad_reply},
      {"more parts than fit", edited(102, 5, 37), netvsc_error::bad_reply},
      {"parts whose size overflows", edited(102, 5, 0x80000000), netvsc_error::bad_reply},
      {"INITIALIZE refused", status(2), netvsc_error::refused},
      {"not Ethernet", edited(0x80000002, 7, 1), netvsc_error::bad_reply},
      {"another RNDIS", edited(0x80000002, 4, 2), netvsc_error::bad_reply},
      {"transfers too short", edited(0x80000002, 9, 1573), netvsc_error::bad_reply},
      {"a reserved word not 0", edited(0x80000002, 12, 1), netvsc_error::bad_reply},
      {"the address refused", status(0x01010101), netvsc_error::refused},
      {"a multicast address", [](model::netvsp& port) { port.mac[0] = 1; },
       netvsc_error::bad_reply},
      {"no address", [](model::netvsp& port) { port.mac = {}; }, netvsc_error::bad_reply},
      {"an MTU under Ethernet's", [](model::netvsp& port) { port.max_frame = 1499; },
       netvsc_error::bad_reply},
      {"a value of the wrong size",
       [](model::netvsp& port) {
         port.edit = [](words& answer) {
           if (answer[0] == 0x80000004)
             answer[4] = 5;
         };
       },
       netvsc_error::bad_reply},
      {"the filter refused", status(0x0001010e), netvsc_error::refused},
      {"what the guest sends dropped", [](model::netvsp& port) { port.send_status = 2; },
       netvsc_error::refused},
  };
  for (const refusal& each : refusals) {
    netvsc_fixture<> f;
    each.make(f.port);
    CHECK_EQ(each.what + (": " + f.start()), each.what + (": " + said(each.expected)));
    CHECK_EQ(f.send(100), std::string("closed"));
    CHECK_EQ(f.stop(), ok);
    CHECK(!f.back.rings.empty() && !f.back.receive_buffer.empty() && !f.back.work.empty());
  }
}

TEST_CASE("a host that cannot turn offloads off is used all the same") {
  netvsc_fixture<> f;
  f.port.rndis_status[0xfc01020c] = 0xc00000bb;
  CHECK_EQ(f.start(), ok);
}

TEST_CASE("each unanswered question ends the start in time, and stop returns the memory") {
  struct silence {
    bool rndis;
    std::uint32_t type;
  };
  for (const silence each : {silence{false, 1}, silence{false, 101}, silence{true, 2},
                             silence{true, 4}, silence{true, 5}}) {
    netvsc_fixture<> f;
    (each.rndis ? f.port.mute_rndis : f.port.mute_nvsp).insert(each.type);
    REQUIRE(f.host.version == 0);
    CHECK_EQ(f.start({}, {}, time::seconds(2)), said(error::host_timeout));
    CHECK(f.loop.now().ns >= time::seconds(3).ns && f.loop.now().ns < time::seconds(4).ns);
    CHECK_EQ(f.stop(), ok);
    CHECK_EQ(f.memory.out, 4);
  }
}

TEST_CASE("answers to other questions do not stand for the answer to this one") {
  for (const std::uint32_t type : {0x80000002u, 0x80000004u, 0x80000005u}) {
    netvsc_fixture<> f;
    f.port.edit = [&](words& answer) {
      if (answer[0] == type)
        answer[2] += 100;
    };
    CHECK_EQ(f.start({}, {}, time::seconds(2)), said(error::host_timeout));
    CHECK_EQ(f.nic->stats().unexpected, 1u);
  }
}

TEST_CASE("a second receive at the same time is a panic") {
  CHECK(testing::panics([] {
    netvsc_fixture<> f;
    (void)f.start();
    vtr::start_detached([](hyperv::netvsc& nic, lease into) -> task<void> {
      (void)co_await nic.receive(std::move(into));
    }(*f.nic, f.buffer()));
    f.loop.after(time::milliseconds(1), [&] { f.port.arrive(f.frame(60)); });
    f.loop.after(time::milliseconds(2), [] { testing::exit_child(0); });
    f.run_all([](hyperv::netvsc& nic, lease into) -> task<void> {
      (void)co_await nic.receive(std::move(into));
    }(*f.nic, f.buffer()));
    testing::exit_child(0);
  }));
}

TEST_CASE("a start canceled at any moment leaves a device that stops and starts again") {
  for (int after = 0; after < 80; after += 5) {
    netvsc_fixture<> f;
    (void)f.offered(hyperv::network_class);
    f.port.mute_rndis = {5}; // so that the last moments wait too
    io::cancel_source source;
    f.loop.after(time::microseconds(after), [&] { source.request_cancel(); });
    CHECK_EQ(f.start({}, source.token()), std::string("canceled"));
    CHECK_EQ(f.stop(), ok);
    f.back = {};
    f.pass(time::milliseconds(1));
    CHECK_EQ(f.memory.out, 0);
    f.port.mute_rndis = {};
    CHECK_EQ(f.start(), ok);
  }
}

TEST_CASE("memory whose sharing is refused or canceled is the bus's to release, not returned") {
  // The rings are shared first, then the channel opened, then the receive buffer shared.
  struct moment {
    bool cancel;
    int after_us; // from the start; the host takes 10 for each answer
    std::size_t shares;
    const char* outcome;
  };
  const std::string refused = said(error::share_refused);
  for (const moment& each :
       {moment{true, 5, 1, "canceled"}, moment{true, 25, 2, "canceled"},
        moment{false, 0, 1, refused.c_str()}, moment{false, 15, 2, refused.c_str()}}) {
    netvsc_fixture<> f;
    (void)f.offered(hyperv::network_class);
    io::cancel_source source;
    const auto act = [&] {
      if (each.cancel)
        source.request_cancel();
      else
        f.host.refuse_gpadls = 1;
    };
    if (each.after_us == 0)
      act();
    else
      f.loop.after(time::microseconds(each.after_us), act);
    CHECK_EQ(f.start({}, source.token()), std::string(each.outcome));
    CHECK_EQ(f.host.count(hyperv::channel_message_type::gpadl_header), each.shares);
    CHECK_EQ(f.stop(), ok);
    const bool opened = each.shares == 2;
    CHECK_EQ(!f.back.rings.empty(), opened);
    CHECK_EQ(!f.back.work.empty(), opened);
    CHECK(f.back.receive_buffer.empty());
    f.pass(time::milliseconds(1));
    CHECK_EQ(f.memory.out, opened ? 3 : 0);
    f.host.refuse_gpadls = 0;
    CHECK_EQ(f.start(), ok);
  }
}

TEST_CASE("memory that cannot be used is refused before the host hears of it") {
  netvsc_fixture<> guest;
  static constexpr hyperv::netvsc_slots slots = netvsc_fixture<>::slots;
  const hyperv::channel_offer offer = guest.offered(hyperv::network_class);
  const auto attempt = [&](hyperv::netvsc_memory given) {
    std::string out;
    guest.run_all([](hyperv::netvsc& nic, hyperv::channel_offer from, hyperv::netvsc_memory with,
                     std::string& how) -> task<void> {
      try {
        (void)co_await nic.start(from, std::move(with),
                                 {.vp = 3, .out_ring_bytes = 16384, .slots = slots});
      } catch (const vtr::failure& failure) {
        how = failure.what();
      }
    }(*guest.nic, offer, std::move(given), out));
    return out;
  };
  const auto take = [&](std::size_t pages) { return guest.memory.take(pages); };
  const std::size_t records = model::pages_for(slots.record_bytes());
  const std::string refused = said(error::bad_shared_memory);
  lease odd = take(4);
  const auto shifted = [&] { return lease::borrow({odd.storage() + 8, std::size_t{3} * 4096}); };
  const auto first = [&](std::size_t bytes) { return lease::borrow({odd.storage(), bytes}); };
  CHECK_EQ(attempt({take(8), take(16), shifted(), take(records)}), refused);
  CHECK_EQ(attempt({take(8), take(16), first(slots.work_bytes() - 1), take(records)}), refused);
  CHECK_EQ(attempt({take(8), take(16), take(1), shifted()}), refused);
  CHECK_EQ(attempt({take(8), take(16), take(1), first(slots.record_bytes() - 1)}), refused);
  CHECK_EQ(attempt({take(8), take((15 << 8) + 1), take(1), take(records)}), refused);
  CHECK_EQ(guest.host.count(hyperv::channel_message_type::gpadl_header), 0u);
  CHECK_EQ(guest.memory.out, 1);
  // The channel refuses these; the device is new still.
  CHECK_EQ(attempt({take(3), take(16), take(1), take(records)}), refused);
  CHECK_EQ(guest.memory.out, 1);
  CHECK_EQ(guest.start(), ok);
  CHECK_EQ(guest.start(), said(error::channel_in_use));
}

TEST_CASE("a device with no slot of some kind is refused") {
  const auto valid = [](hyperv::netvsc_slots slots) {
    return hyperv::netvsc_config{.vp = 0, .out_ring_bytes = 8192, .slots = slots}.valid();
  };
  CHECK(valid({.sends = 1, .received = 1, .transfers = 2}));
  CHECK(!valid({.sends = 0, .received = 1, .transfers = 2}));
  CHECK(!valid({.sends = 1, .received = 0, .transfers = 2}));
  CHECK(!valid({.sends = 1, .received = 1, .transfers = 1}));
}

TEST_CASE("with the most slots there are it is the ring that fills, and the buffer that is lent") {
  netvsc_fixture<> f;
  const netvsc_options sizes{.ring_pages = 6, .out_pages = 2};
  const auto most = hyperv::netvsc_slots::most(sizes.out_pages * 4096, sizes.receive_pages * 4096);
  // The smallest packet: 16 bytes of header, 8 and 2 x 16 of ranges, 40 of message, 8 at the
  // end. The least part of the buffer: a frame, its header of 44 bytes and Ethernet's 14.
  CHECK_EQ(most.sends, 4096u / 104);
  CHECK_EQ(most.received, 16u * 4096 / (1500 + 44 + 14));
  CHECK_EQ(most.transfers, most.received + 1);
  netvsc_options how = sizes;
  how.slots = most;
  how.slots->sends += 8; // more than can be of use
  REQUIRE(f.start(how) == ok);
  f.port.ranges_per_packet = 1;
  for (std::size_t i = 0; i < most.received; ++i)
    f.port.arrive(f.frame(60, static_cast<std::uint8_t>(i)));
  f.pass(time::milliseconds(1));
  CHECK(f.port.sections() <= most.received);
  CHECK_EQ(f.port.sections_lent(), f.port.sections());
  CHECK_EQ(f.nic->stats().receive_dropped, 0u);
  f.port.channel()->paused = true;
  std::size_t frames = 0;
  while (f.send(60) == "sent")
    ++frames;
  CHECK_EQ(frames, most.sends);
  f.host.resume(*f.port.channel());
}

TEST_CASE("stopping takes leave in order, returns everything, and the device starts again") {
  netvsc_fixture<> f;
  for (int round = 0; round < 3; ++round) {
    REQUIRE(f.start() == ok);
    CHECK_EQ(f.send(60), std::string("sent"));
    f.port.arrive(f.frame(60));
    model::frame_bytes got;
    CHECK_EQ(f.receive(got), ok);
    f.port.heard.clear();
    CHECK_EQ(f.stop(), ok);
    CHECK(f.port.heard == heard({1005, 1003, 103}));
    CHECK_EQ(f.memory.out, 4);
    CHECK(f.back.records.capacity() >= f.slots.record_bytes());
    CHECK_EQ(f.back.rings.capacity(), 8u * 4096);
    CHECK_EQ(f.back.receive_buffer.capacity(), 16u * 4096);
    CHECK_EQ(f.back.work.capacity(), 4096u);
    CHECK_EQ(f.buffers_free(), f.buffers);
    CHECK_EQ(f.send(60), std::string("closed"));
    CHECK_EQ(f.receive(got), std::string("closed"));
    CHECK_EQ(f.stop(), ok); // nothing to do
    CHECK(f.back.rings.empty());
  }
}

TEST_CASE("stopping waits for frames on their way out, for as long as allowed") {
  netvsc_fixture<> f;
  REQUIRE(f.start() == ok);
  f.port.hold_sends = true;
  for (int i = 0; i < 3; ++i)
    CHECK_EQ(f.send(200), std::string("sent"));
  f.loop.after(time::milliseconds(300), [&] {
    CHECK_EQ(f.buffers_free(), f.buffers - 3);
    f.port.release_sends();
  });
  const time::instant before = f.loop.now();
  CHECK_EQ(f.stop(), ok);
  CHECK((f.loop.now() - before).ns < time::milliseconds(400).ns);
  CHECK_EQ(f.nic->stats().sent, 3u);

  // A host that never completes them: they come back once it has closed the channel.
  REQUIRE(f.start() == ok);
  CHECK_EQ(f.send(200), std::string("sent"));
  const time::instant again = f.loop.now();
  CHECK_EQ(f.stop(), ok);
  CHECK((f.loop.now() - again).ns >= time::seconds(3).ns);
  CHECK((f.loop.now() - again).ns < time::seconds(4).ns);
  CHECK_EQ(f.nic->stats().send_failed, 1u);
  CHECK_EQ(f.buffers_free(), f.buffers);
}

TEST_CASE("frames received and not taken are dropped by a stop, and their packets completed") {
  netvsc_fixture<> f;
  REQUIRE(f.start() == ok);
  for (int i = 0; i < 5; ++i)
    f.port.arrive(f.frame(100));
  f.pass(time::microseconds(1));
  CHECK_EQ(f.port.sections_lent(), 5u);
  f.port.completions.clear();
  CHECK_EQ(f.stop(), ok);
  CHECK_EQ(f.nic->stats().receive_dropped, 5u);
  CHECK(std::ranges::count(f.port.completions, 1u) >= 5);
}

TEST_CASE("a receive pending when the device stops ends as closed") {
  netvsc_fixture<> f;
  REQUIRE(f.start() == ok);
  std::string received, stopped;
  f.run_all([](netvsc_fixture<>& self, std::string& out_received,
               std::string& out_stopped) -> task<void> {
    const auto receiving = [](netvsc_fixture<>& fixture, std::string& out) -> task<void> {
      try {
        (void)co_await fixture.nic->receive(fixture.buffer());
      } catch (const vtr::failure& failure) {
        out = failure.what();
      }
    };
    const auto stopping = [](netvsc_fixture<>& fixture, std::string& out) -> task<void> {
      fixture.back = co_await fixture.nic->stop();
      out = "ok";
    };
    co_await when_all(receiving(self, out_received), stopping(self, out_stopped));
  }(f, received, stopped));
  CHECK_EQ(received, std::string("closed"));
  CHECK_EQ(stopped, ok);
  CHECK_EQ(f.buffers_free(), f.buffers);
}

TEST_CASE("a rescind fails the device; frames being sent come back only after the margin") {
  for (const bool late : {false, true}) {
    netvsc_fixture<> f;
    if (late)
      f.host.closes_after = time::milliseconds(500);
    REQUIRE(f.start() == ok);
    f.port.hold_sends = true;
    CHECK_EQ(f.send(300), std::string("sent"));
    f.port.arrive(f.frame(100));
    f.host.rescind(f.port.device);
    model::frame_bytes got;
    f.pass(time::microseconds(100));
    CHECK_EQ(f.send(60), said(error::channel_ended));
    CHECK_EQ(f.buffers_free(), f.buffers - 1); // the host may still read it
    CHECK(!f.nic->link_up());
    const time::instant before = f.loop.now();
    CHECK_EQ(f.stop(), ok);
    CHECK((f.loop.now() - before).ns >= time::milliseconds(999).ns);
    CHECK((f.loop.now() - before).ns < time::milliseconds(1100).ns);
    CHECK_EQ(f.buffers_free(), f.buffers);
    CHECK_EQ(f.memory.out, 4);
  }
}

TEST_CASE("a rescind by a host that then says nothing costs the memory, not the device") {
  netvsc_fixture<> f;
  REQUIRE(f.start() == ok);
  f.port.hold_sends = true;
  CHECK_EQ(f.send(300), std::string("sent"));
  f.host.answers_rescinded = false;
  f.host.rescind(f.port.device);
  f.host.add(f.port.device);
  CHECK_EQ(f.stop(), ok);
  CHECK(!f.back.rings && !f.back.receive_buffer && !f.back.work && !f.back.records);
  CHECK_EQ(f.buffers_free(), f.buffers - 1); // the host may still read it
  CHECK_EQ(f.memory.out, 4);
  CHECK_EQ(f.nic->sending(), 0u);
  CHECK_EQ(f.nic->stats().send_failed, 1u);
  f.pass(time::milliseconds(1)); // the last channel's id is released, so the device comes back
  f.port.hold_sends = false;
  CHECK_EQ(f.start(), ok);
  CHECK_EQ(f.send(300), std::string("sent"));
  CHECK_EQ(f.stop(), ok);
  CHECK(f.back.rings && f.back.receive_buffer && f.back.work && f.back.records);
  CHECK_EQ(f.buffers_free(), f.buffers - 1);
  CHECK_EQ(f.memory.out, 8);
  // It forgets the guest, and the frame and the memory come back.
  CHECK_EQ(f.disconnect(), ok);
  CHECK_EQ(f.buffers_free(), f.buffers);
  CHECK_EQ(f.memory.out, 4);
}

TEST_CASE("the device says whether it runs, and what ended it until it is stopped") {
  netvsc_fixture<> f;
  const auto why = [&]() -> std::string {
    try {
      f.nic->check();
    } catch (const vtr::io_failure& failure) {
      return failure.what();
    }
    return "nothing";
  };
  CHECK(!f.nic->running());
  CHECK_EQ(why(), std::string("nothing"));
  REQUIRE(f.start() == ok);
  CHECK(f.nic->running());
  CHECK_EQ(why(), std::string("nothing"));
  f.port.say_rndis({3, 12, 0}); // the host's HALT
  f.pass(time::milliseconds(1));
  CHECK(!f.nic->running());
  CHECK_EQ(why(), said(netvsc_error::halted));
  CHECK_EQ(f.stop(), ok);
  CHECK(!f.nic->running());
  CHECK_EQ(why(), std::string("nothing"));
  REQUIRE(f.start() == ok);
  CHECK(f.nic->running());
  f.host.rescind(f.port.device);
  f.pass(time::milliseconds(1));
  CHECK(!f.nic->running());
  CHECK_EQ(why(), said(error::channel_ended));
}

TEST_CASE("a rescind while the device starts ends the start") {
  netvsc_fixture<> f;
  f.port.mute_nvsp = {101};
  (void)f.offered(hyperv::network_class);
  f.loop.after(time::milliseconds(5), [&] { f.host.rescind(f.port.device); });
  CHECK_EQ(f.start(), said(error::channel_ended));
  CHECK_EQ(f.stop(), ok);
  CHECK_EQ(f.memory.out, 4);
}

TEST_CASE("a start refused while another opens the channel leaves that one its configuration") {
  netvsc_fixture<> f;
  f.port.mute_nvsp = {1}; // no version is answered, so the start ends at its own bound
  std::string first, second;
  f.begin_start(first, time::seconds(3));
  f.begin_start(second, time::seconds(1));
  CHECK_EQ(second, said(error::channel_in_use));
  f.pass(time::milliseconds(2'900));
  CHECK_EQ(first, std::string());
  f.pass(time::milliseconds(200));
  CHECK_EQ(first, said(error::host_timeout));
}

TEST_CASE("a host that does not let go keeps the frames, and the device is lost") {
  netvsc_fixture<> f;
  REQUIRE(f.start() == ok);
  f.port.hold_sends = true;
  CHECK_EQ(f.send(300), std::string("sent"));
  f.host.mute.insert(hyperv::channel_message_type::gpadl_teardown);
  const auto before = f.ex.now();
  CHECK_EQ(f.stop(), said(error::host_timeout));
  CHECK((f.ex.now() - before).ns < time::seconds(15).ns); // it is waited for once, for ten
  CHECK_EQ(f.buffers_free(), f.buffers - 1);
  CHECK_EQ(f.start(), said(error::channel_in_use));
  CHECK_EQ(f.stop(), ok); // nothing to do
  f.lost = 1;
  f.nic.reset();
  CHECK_EQ(f.buffers_free(), f.buffers - 1); // dropped, not released
}

TEST_CASE("a device whose host lets go too late stops with everything, on the same bus") {
  netvsc_fixture<> f;
  REQUIRE(f.start() == ok);
  f.port.hold_sends = true;
  CHECK_EQ(f.send(300), std::string("sent"));
  f.host.late[hyperv::channel_message_type::gpadl_teardown] = time::seconds(30);
  CHECK_EQ(f.stop(), said(error::host_timeout));
  CHECK_EQ(f.buffers_free(), f.buffers - 1);
  f.host.late.clear();
  f.pass(time::seconds(60));
  CHECK_EQ(f.stop(), ok);
  CHECK(!f.back.work.empty() && !f.back.records.empty());
  CHECK_EQ(f.buffers_free(), f.buffers);
  f.port.hold_sends = false;
  CHECK_EQ(f.start(), ok);
}

TEST_CASE("a stop that is canceled does not wait for the frames on their way out") {
  netvsc_fixture<> f;
  REQUIRE(f.start() == ok);
  f.port.hold_sends = true;
  CHECK_EQ(f.send(300), std::string("sent"));
  io::cancel_source source;
  f.loop.after(time::milliseconds(100), [&] { source.request_cancel(); });
  const auto stopping = [](hyperv::netvsc& nic, io::cancel_token token) -> task<void> {
    (void)co_await nic.stop(token);
  };
  const auto before = f.ex.now();
  f.run_all(stopping(*f.nic, source.token()));
  CHECK((f.ex.now() - before).ns < time::milliseconds(200).ns);
  f.pass(time::seconds(1));
}

TEST_CASE("a device destroyed while it runs closes behind itself and releases nothing early") {
  netvsc_fixture<> f;
  REQUIRE(f.start() == ok);
  f.port.hold_sends = true;
  CHECK_EQ(f.send(300), std::string("sent"));
  f.lost = 1;
  f.nic.reset();
  CHECK_EQ(f.buffers_free(), f.buffers - 1);
  CHECK_EQ(f.memory.out, 3);
  f.bus_fixture<>::pass(time::seconds(1));
  CHECK_EQ(f.memory.out, 0);
  CHECK_EQ(f.host.gpadls(), 0u);
}

TEST_CASE("a stop that is cut short says no last word while the host waits for a frame's buffer") {
  netvsc_fixture<> f;
  REQUIRE(f.start() == ok);
  f.port.arrive(f.frame(60)); // nobody takes it
  f.pass(time::milliseconds(1));
  REQUIRE(f.port.sections_lent() == 1);
  io::cancel_source source;
  source.request_cancel();
  const auto stopping = [](hyperv::netvsc& nic, io::cancel_token token) -> task<void> {
    (void)co_await nic.stop(token);
  };
  f.run_all(stopping(*f.nic, source.token()));
  const auto revoke = static_cast<std::uint32_t>(hyperv::nvsp_type::revoke_receive_buffer);
  CHECK(std::ranges::count(f.port.heard, revoke) == 0);
  f.pass(time::milliseconds(1)); // the bus closes the channel all the same
  CHECK_EQ(f.host.count(hyperv::channel_message_type::close), std::size_t{1});
}
