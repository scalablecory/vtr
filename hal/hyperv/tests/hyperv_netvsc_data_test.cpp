// Frames through the network driver on the simulated switch port: how they lie in memory and in
// packets, tags, faults of the link, running out of everything there is, what the host says
// besides, and a host that lies about where things are.
#include "netvsc_fixture.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <memory>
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

const std::string ok = "ok", sent = "sent", full = "full";

// A device that has started.
template <std::size_t Sends = 60, std::size_t Received = 128, std::size_t Transfers = 65>
struct running : netvsc_fixture<Sends, Received, Transfers> {
  explicit running(model::netvsc_options how = {}, void (*make)(model::netvsp&) = nullptr) {
    if (make != nullptr)
      make(this->port);
    CHECK_EQ(this->start(how), ok);
    settle();
    this->port.completions.clear();
  }
  void settle() { this->pass(time::microseconds(1)); }
  // The next frame, which must be there.
  frame_bytes next() {
    frame_bytes got;
    io::cancel_source source; // so that a missing frame fails the test and does not hang it
    this->loop.after(time::milliseconds(1), [&] { source.request_cancel(); });
    CHECK_EQ(this->receive(got, source.token()), ok);
    settle_cancel();
    return got;
  }
  void settle_cancel() { this->pass(time::milliseconds(2)); }
  const hyperv::netvsc_stats& stats() { return this->nic->stats(); }
  // Writes a message at the start of a section of the receive buffer, with zeros for the rest of
  // a PACKET's header: the section may hold what was said while the device started.
  void put(std::size_t section, words message) {
    message.resize(std::max<std::size_t>(message.size(), 11));
    std::memcpy(this->port.receive_byte(section * 1806), message.data(), message.size() * 4);
  }
};

} // namespace

TEST_CASE("a frame is sent whole from wherever it lies in memory") {
  running<> f({.receive_pages = 64, .mtu = 9000},
              [](model::netvsp& port) { port.max_frame = 9000; });
  const auto pages = std::make_unique<hyperv::page[]>(4);
  for (const std::size_t bytes : {1ul, 14ul, 60ul, 1514ul, 4096ul, 9014ul})
    for (const std::size_t at : {0ul, 1ul, 4085ul, 4095ul}) {
      if (at + bytes > 4 * 4096)
        continue;
      const std::span<std::byte> where(pages[0].bytes + at, bytes);
      f.fill(where, static_cast<std::uint8_t>(at + bytes));
      lease frame = lease::borrow(where);
      frame.commit(static_cast<std::uint32_t>(bytes));
      CHECK_EQ(f.send(std::move(frame)), sent);
      REQUIRE(f.port.sent.size() == 1);
      CHECK(f.port.sent.front() == frame_bytes(where.begin(), where.end()));
      f.port.sent.pop_front();
      f.settle();
    }
  CHECK_EQ(f.nic->sending(), 0u);
}

TEST_CASE("an 802.1Q tag travels beside the frame both ways, every bit of it") {
  running<> f;
  const auto pages = std::make_unique<hyperv::page[]>(2);
  for (const unsigned tag : {0x0005u, 0xffffu, 0x2001u, 0x1000u, 0xe800u}) {
    const frame_bytes frame = f.tagged(200, static_cast<std::uint16_t>(tag));
    f.port.arrive(frame);
    CHECK(f.next() == frame);
    // The two addresses may cross a page too.
    const std::span<std::byte> where(pages[0].bytes + 4090, frame.size());
    std::ranges::copy(frame, where.begin());
    lease out = lease::borrow(where);
    out.commit(200);
    CHECK_EQ(f.send(std::move(out)), sent);
    REQUIRE(!f.port.sent.empty());
    CHECK(f.port.sent.back() == frame);
    f.settle();
  }
  // Only 802.1Q has a place there: an outer tag stays in the frame.
  frame_bytes outer = f.tagged(100, 5);
  outer[12] = std::byte{0x88};
  outer[13] = std::byte{0xa8};
  lease buffer = f.buffer();
  std::ranges::copy(outer, buffer.append(100).begin());
  CHECK_EQ(f.send(std::move(buffer)), sent);
  CHECK(f.port.sent.back() == outer);
}

TEST_CASE("frames come in order however the host packs them, and every packet is completed once") {
  for (const std::size_t per_range : {1ul, 3ul})
    for (const std::size_t per_packet : {1ul, 4ul, 64ul}) {
      running<> f({.receive_pages = 64});
      f.port.messages_per_range = per_range;
      f.port.ranges_per_packet = per_packet;
      if (per_range > 1) {
        f.port.whole_sections = false;
        f.port.data_at = 60;
      }
      std::vector<frame_bytes> frames;
      for (std::uint8_t i = 0; i < 40; ++i)
        frames.push_back(f.frame(60 + i * 8u, i));
      f.port.arrive(frames);
      for (const frame_bytes& each : frames)
        CHECK(f.next() == each);
      f.settle();
      CHECK_EQ(f.port.sections_lent(), 0u);
      const std::size_t ranges = (40 + per_range - 1) / per_range;
      CHECK_EQ(f.port.completions.size(), (ranges + per_packet - 1) / per_packet);
      CHECK_EQ(std::ranges::count(f.port.completions, 1u),
               static_cast<std::ptrdiff_t>(f.port.completions.size()));
      CHECK_EQ(f.stats().received, 40u);
      CHECK_EQ(f.stats().receive_malformed, 0u);
    }
}

TEST_CASE("a link that loses, repeats, reorders and damages frames changes nothing else") {
  running<> f;
  f.port.lose_every = 7;
  f.port.repeat_every = 5;
  f.port.swap_every = 3;
  f.port.damage_every = 11;
  int got = 0, damaged = 0;
  std::array<int, 251> seen{};
  for (int round = 0; round < 50; ++round) {
    std::vector<frame_bytes> frames;
    for (int i = 0; i < 5; ++i)
      frames.push_back(f.frame(100, static_cast<std::uint8_t>((round * 5 + i) % 251)));
    f.port.arrive(std::move(frames));
    f.settle();
    const std::uint64_t before = f.stats().received;
    while (f.port.sections_lent() != 0) {
      const frame_bytes each = f.next();
      const auto number = std::to_integer<std::uint8_t>(each[0]);
      damaged += each == f.frame(100, number) ? 0 : 1;
      ++seen[number];
      ++got;
      REQUIRE(f.stats().received - before < 20);
    }
  }
  // Of 250: 35 lost, 43 repeated of the rest, 20 damaged of the rest (each 11th not a 7th).
  CHECK_EQ(std::ranges::count(seen, 0), 35 + 1);
  CHECK_EQ(got, 250 - 35 + 43);
  CHECK(damaged >= 19);
  CHECK_EQ(f.stats().received, static_cast<std::uint64_t>(got));
  CHECK_EQ(f.stats().receive_dropped + f.stats().receive_malformed, 0u);
}

TEST_CASE("the link's state follows what the host says, wherever it puts the buffer") {
  for (const bool outside : {false, true}) {
    running<> f;
    f.port.status_outside_length = outside;
    f.port.say_link(false);
    f.settle();
    CHECK(!f.nic->link_up());
    CHECK_EQ(f.send(60), sent); // the host's to drop
    f.port.say_link(true);
    f.settle();
    CHECK(f.nic->link_up());
    f.port.say_rndis({7, 20, 0x40010013, 0, 0}); // another status
    f.settle();
    CHECK(f.nic->link_up());
    CHECK_EQ(f.stats().unexpected + f.stats().receive_malformed, 0u);
  }
  netvsc_fixture<> down;
  down.port.media = 1;
  CHECK_EQ(down.start(), ok);
  CHECK(!down.nic->link_up());
}

TEST_CASE("the host's keepalives are answered") {
  running<> f;
  f.port.say_keepalive(41);
  f.settle();
  f.port.say_keepalive(42);
  f.settle();
  CHECK(f.port.keepalives_answered == words({41, 42}));
  CHECK_EQ(f.stats().unexpected, 0u);
}

TEST_CASE("a host that halts the device ends it") {
  running<> f;
  f.port.say_rndis({3, 12, 0});
  frame_bytes got;
  CHECK_EQ(f.receive(got), said(hyperv::netvsc_error::halted));
  CHECK_EQ(f.send(60), said(hyperv::netvsc_error::halted));
  CHECK_EQ(f.stop(), ok);
  CHECK_EQ(f.start(), ok);
}

TEST_CASE("sending with every slot in use is refused at once, and counted") {
  running<4> f;
  f.port.hold_sends = true;
  for (int round = 0; round < 3; ++round) {
    for (int i = 0; i < 4; ++i)
      CHECK_EQ(f.send(100), sent);
    CHECK_EQ(f.send(100), full);
    CHECK_EQ(f.nic->sending(), 4u);
    CHECK_EQ(f.buffers_free(), f.buffers - 4);
    f.port.release_sends(1); // in any order: this slot is used again before the others
    f.settle();
    CHECK_EQ(f.send(100), sent);
    f.port.release_sends();
    f.settle();
    CHECK_EQ(f.buffers_free(), f.buffers);
  }
  CHECK_EQ(f.stats().send_full, 3u);
  CHECK_EQ(f.stats().sent, 15u);
}

TEST_CASE("sending into a full ring is refused at once, and works again when the host reads") {
  running<> f({.ring_pages = 6, .out_pages = 2});
  f.port.channel()->paused = true;
  int taken = 0;
  while (f.send(100) == sent)
    ++taken;
  CHECK(taken > 30 && taken < 60);
  CHECK_EQ(f.buffers_free(), f.buffers - static_cast<std::size_t>(taken));
  f.host.resume(*f.port.channel());
  f.settle();
  CHECK_EQ(f.port.sent.size(), static_cast<std::size_t>(taken));
  CHECK_EQ(f.send(100), sent);
  CHECK_EQ(f.buffers_free(), f.buffers - 1);
}

TEST_CASE("a frame the host drops is counted and its lease released") {
  running<> f;
  f.port.send_status = 2;
  CHECK_EQ(f.send(100), sent);
  f.settle();
  CHECK_EQ(f.stats().send_failed, 1u);
  CHECK_EQ(f.stats().sent, 0u);
  CHECK_EQ(f.buffers_free(), f.buffers);
}

TEST_CASE("frames nobody takes wait up to the slots there are; more are dropped and counted") {
  running<4, 8, 4> f({.receive_pages = 64});
  f.port.ranges_per_packet = 1;
  // Three packets are held, and the fourth slot serves those behind them.
  for (std::uint8_t i = 0; i < 10; ++i)
    f.port.arrive(f.frame(100, i));
  f.settle();
  CHECK_EQ(f.stats().receive_dropped, 7u);
  CHECK_EQ(f.port.completions.size(), 7u);
  // Completions and control messages still pass.
  CHECK_EQ(f.send(100), sent);
  f.port.say_keepalive(9);
  f.settle();
  CHECK_EQ(f.nic->sending(), 0u);
  CHECK(f.port.keepalives_answered == words({9}));
  for (std::uint8_t i = 0; i < 3; ++i)
    CHECK(f.next() == f.frame(100, i));
  // Many frames in one packet run out of the other kind of slot.
  f.port.ranges_per_packet = 64;
  std::vector<frame_bytes> frames;
  for (std::uint8_t i = 0; i < 12; ++i)
    frames.push_back(f.frame(100, i));
  f.port.arrive(frames);
  f.settle();
  CHECK_EQ(f.stats().receive_dropped, 11u);
  for (std::uint8_t i = 0; i < 8; ++i)
    CHECK(f.next() == f.frame(100, i));
  f.settle();
  CHECK_EQ(f.port.sections_lent(), 0u);
}

TEST_CASE("completions that find no room in the ring are sent when there is") {
  for (const bool keepalive : {false, true}) {
    running<> f({.ring_pages = 14, .out_pages = 2, .receive_pages = 64});
    f.port.ranges_per_packet = 1;
    f.port.channel()->paused = true;
    while (f.send(60) == sent)
      ;
    for (std::uint8_t i = 0; i < 100; ++i)
      f.port.arrive(f.frame(60, i));
    if (keepalive)
      f.port.say_keepalive(77);
    f.settle();
    for (std::uint8_t i = 0; i < 64; ++i)
      CHECK(f.next() == f.frame(60, i));
    const std::uint64_t sleeps = f.loop.sleeps;
    f.pass(time::seconds(1));
    CHECK(f.loop.sleeps - sleeps < 10); // it waits, and does not spin
    CHECK(f.port.sections_lent() >= 60);
    CHECK(f.host.index(*f.port.channel(), false, 3) != 0); // for the host to say there is room
    f.host.resume(*f.port.channel());
    f.settle();
    while (f.port.sections_lent() != 0)
      (void)f.next();
    CHECK(f.port.keepalives_answered == (keepalive ? words({77}) : words()));
    CHECK_EQ(f.stats().received + f.stats().receive_dropped, 100u);
  }
}

TEST_CASE("a core that asks sleeps with frames in the ring, and room for their answers wakes it") {
  running<> f({.ring_pages = 14, .out_pages = 2, .receive_pages = 64, .asks = true});
  f.port.ranges_per_packet = 1;
  model::host_channel& peer = *f.port.channel();
  peer.paused = true;
  while (f.send(60) == sent)
    ;
  // The first is received, and its completion finds no room, so the driver reads no further.
  f.port.arrive(f.frame(60, 1));
  CHECK(f.next() == f.frame(60, 1));
  const std::uint64_t awake = f.interrupts.kept_awake(), sleeps = f.loop.sleeps;
  for (std::uint8_t i = 2; i < 12; ++i)
    f.port.arrive(f.frame(60, i));
  f.pass(time::seconds(1));
  CHECK_EQ(f.stats().received, 1u); // they are in the ring still
  CHECK(f.loop.sleeps - sleeps < 10);
  CHECK(f.interrupts.kept_awake() - awake <= 1);
  CHECK(f.interrupts.before_sleep());
  const std::uint64_t before = peer.interrupts;
  f.host.resume(peer);
  CHECK_EQ(peer.interrupts - before, 1u); // of the room
  for (std::uint8_t i = 2; i < 12; ++i)
    CHECK(f.next() == f.frame(60, i));
  f.settle();
  CHECK_EQ(f.port.sections_lent(), 0u);
}

TEST_CASE("a frame longer than the lease is dropped, and the next one comes") {
  running<> f;
  f.port.arrive(f.frame(1514, 1));
  f.port.arrive(f.tagged(104, 5));
  f.port.arrive(f.tagged(104, 5));
  const auto received = [&](std::size_t capacity) {
    std::vector<std::byte> storage(capacity);
    std::string how;
    f.run_all([](hyperv::netvsc& nic, lease into, std::string& out) -> task<void> {
      const auto done = co_await nic.receive(std::move(into));
      out = done.status ? "ok" : to_string(done.status.error());
      CHECK(!done.buffer.empty());
    }(*f.nic, lease::borrow(storage), how));
    return how;
  };
  CHECK_EQ(received(1513), std::string(to_string(io::error::message_too_long)));
  CHECK_EQ(received(103), std::string(to_string(io::error::message_too_long)));
  CHECK_EQ(received(104), ok);
  CHECK_EQ(f.stats().receive_too_long, 2u);
}

TEST_CASE("only bytes of its own section are taken for a frame, whatever the host writes") {
  struct lie {
    const char* what;
    std::array<std::uint32_t, 2> range; // length, offset
    words message;                      // at that offset, wrong in this one thing
  };
  // Sections are 1806 bytes, 36 of them. The lies are in the second, as the good frame that
  // follows each takes the first.
  const std::uint32_t end = 36 * 1806, at = 1806;
  const std::vector<lie> lies = {
      {"a range past the buffer", {100, end}, {1, 100, 36, 56}},
      {"a range that ends past the buffer", {100, end - 99}, {1, 100, 36, 56}},
      {"a range that wraps around", {100, 0xffffffd0}, {}},
      {"a range over more than a section", {1807, at}, {1, 1807, 36, 60}},
      {"a range with no room for a message", {7, at}, {1, 60, 36, 10}},
      {"an empty range", {0, at}, {1, 60, 36, 10}},
      {"a message longer than its range", {100, at}, {1, 101, 36, 57}},
      {"a message shorter than its own header", {100, at}, {1, 7, 36, 60}},
      {"a packet shorter than its header", {100, at}, {1, 43, 36, 1}},
      {"data over the header", {100, at}, {1, 100, 35, 56}},
      {"data past the message", {200, at}, {1, 100, 36, 57}},
      {"data that starts past the message", {200, at}, {1, 100, 93, 1}},
      {"data whose end wraps around", {200, at}, {1, 100, 36, 0xfffffff0}},
      {"no data", {100, at}, {1, 100, 36, 0}},
      {"information past the message", {100, at}, {1, 100, 60, 32, 0, 0, 0, 36, 57}},
      {"information over the header", {100, at}, {1, 100, 60, 32, 0, 0, 0, 32, 16}},
      {"information that wraps around", {100, at}, {1, 100, 60, 32, 0, 0, 0, 0xfffffff8, 16}},
      {"a tag in a frame without room for one",
       {100, at},
       {1, 73, 52, 13, 0, 0, 0, 36, 16, 0, 0, 16, 6, 12, 0x50}},
      {"information at an odd place", {100, at}, {1, 100, 60, 32, 0, 0, 0, 38, 16}},
      {"a reply cut short", {12, at}, {0x80000004, 12, 0}},
      {"a value past its message", {28, at}, {0x80000004, 24, 0, 0, 4, 16, 1}},
  };
  for (const lie& each : lies) {
    running<> f;
    if (!each.message.empty())
      std::memcpy(f.port.receive_byte(each.range[1]), each.message.data(), each.message.size() * 4);
    const bool control = !each.message.empty() && each.message[0] != 1;
    f.port.transfer({each.range}, {}, control ? 1 : 0);
    // The device goes on, and nothing of it is a frame.
    f.settle();
    f.port.arrive(f.frame(80, 3));
    CHECK(f.next() == f.frame(80, 3));
    CHECK_EQ(std::string(each.what) + ": " + std::to_string(f.stats().receive_malformed),
             std::string(each.what) + ": 1");
    f.settle();
    CHECK_EQ(f.port.completions.size(), 2u);
  }
}

TEST_CASE("a message on the wrong channel is refused") {
  struct misplaced {
    words message;
    std::uint32_t channel;
  };
  const words frame = {1, 100, 36, 56, 0, 0, 0, 0, 0, 0, 0}, halt = {3, 12, 0};
  for (const misplaced& each : {misplaced{frame, 1}, misplaced{halt, 0}, misplaced{halt, 2}}) {
    running<> f;
    f.put(0, each.message);
    f.port.transfer({{100, 0}}, {}, each.channel);
    f.settle();
    CHECK(f.port.completions == words({2}));
    CHECK_EQ(f.stats().receive_malformed, 1u);
    f.port.arrive(f.frame(80, 3));
    CHECK(f.next() == f.frame(80, 3));
  }
}

TEST_CASE("a frame may come on any channel but the control channel") {
  for (const std::uint32_t channel : {0u, 2u, 0xffffffffu}) {
    running<> f;
    const frame_bytes frame = f.frame(56, 9);
    f.put(0, {1, 100, 36, 56});
    std::memcpy(f.port.receive_byte(44), frame.data(), 56);
    f.port.transfer({{100, 0}}, {}, channel);
    CHECK(f.next() == frame);
    f.settle();
    CHECK(f.port.completions == words({1}));
    CHECK_EQ(f.stats().receive_malformed, 0u);
  }
}

TEST_CASE("a host that calls a message of the device's invalid is heard") {
  running<> f;
  f.port.say_rndis({7, 28, 0xc0010015, 0, 0, 0, 0});
  f.settle();
  CHECK_EQ(f.stats().called_invalid, 1u);
  CHECK(f.nic->link_up());
}

TEST_CASE("a packet whose descriptor lies is completed as failed") {
  struct lie {
    std::uint16_t buffer;
    std::uint32_t count;
  };
  for (const lie each : {lie{0xbabe, 1}, lie{0xcafe, 2}, lie{0xcafe, 0xffffffff}}) {
    running<> f;
    f.put(0, {1, 100, 36, 56}); // a sound frame, but for the packet it comes in
    f.port.transfer({{100, 0}}, {}, 0, each.buffer, each.count);
    f.settle();
    CHECK(f.port.completions == words({2}));
    CHECK_EQ(f.stats().receive_malformed, 1u);
  }
  running<> f;
  f.port.transfer({}, {}, 0); // no ranges, honestly
  f.settle();
  CHECK(f.port.completions == words({1}));
}

TEST_CASE("one bad range fails its packet, and the good frames in it are delivered") {
  running<> f;
  const frame_bytes good = f.frame(56, 9);
  f.put(1, {1, 100, 36, 56});
  std::memcpy(f.port.receive_byte(1806 + 44), good.data(), 56);
  f.port.transfer({{100, 0xffff0000}, {100, 1806}}, {}, 0);
  CHECK(f.next() == good);
  f.settle();
  CHECK(f.port.completions == words({2}));
}

TEST_CASE("a host that changes a message after sending it is not believed twice") {
  running<> f;
  f.port.arrive(f.frame(100, 1));
  f.settle(); // seen, and not taken yet
  // The length was taken when the packet came; the offsets are read once, when it is copied.
  f.put(0, {1, 0xffffffff, 36, 1770});
  frame_bytes got;
  f.port.arrive(f.frame(80, 2));
  CHECK_EQ(f.receive(got), ok);
  CHECK(got == f.frame(80, 2));
  CHECK_EQ(f.stats().receive_malformed, 1u);
  // No longer a packet at all.
  f.port.arrive(f.frame(100, 1));
  f.settle();
  f.put(0, {7, 100, 36, 60});
  f.port.arrive(f.frame(80, 4));
  CHECK(f.next() == f.frame(80, 4));
  CHECK_EQ(f.stats().receive_malformed, 2u);
}

TEST_CASE("what follows the messages of a range is padding, and a range has only so many") {
  running<> f;
  // A frame of one byte, then something that is no packet.
  const words small = {1, 48, 36, 1, 0, 0, 0, 0, 0, 0, 0, 0x33};
  words message = small;
  message.insert(message.end(), {3, 12, 0}); // a HALT would end the device
  f.put(0, message);
  f.port.transfer({{200, 0}}, {}, 0);
  CHECK_EQ(f.next().size(), 1u);
  CHECK_EQ(f.send(60), sent);
  CHECK_EQ(f.stats().receive_malformed, 0u);
  // Nonsense lengths after the first end the range as well.
  message = small;
  message.insert(message.end(), {1, 0});
  f.put(0, message);
  f.port.transfer({{200, 0}}, {}, 0);
  CHECK_EQ(f.next().size(), 1u);
  // 225 messages of 8 bytes, none of which is a frame: 64 are looked at.
  words many;
  for (int i = 0; i < 225; ++i)
    many.insert(many.end(), {1, 8});
  f.put(0, many);
  f.port.transfer({{1800, 0}}, {}, 0);
  f.settle();
  f.port.arrive(f.frame(80, 4));
  CHECK(f.next() == f.frame(80, 4));
  CHECK_EQ(f.stats().receive_malformed, 64u);
}

TEST_CASE("completions and replies that answer nothing are counted and change nothing") {
  // Slot 0's first use is outstanding: no such slot, one not in use, another use of it, and
  // the device's own requests, answered long ago or never made.
  const std::uint64_t own = std::uint64_t{1} << 63, use = std::uint64_t{1} << 32;
  for (const std::uint64_t id : {std::uint64_t{0}, use | 1, use | 4, use | 0xfffffffc,
                                 use | 0xffffffff, 2 * use, own, own | 1, ~std::uint64_t{0}}) {
    running<4> f;
    f.port.hold_sends = true;
    CHECK_EQ(f.send(100), sent);
    f.port.say(11, 0, id, {}, {108, 1});
    f.settle();
    CHECK_EQ(f.stats().unexpected, 1u);
    CHECK_EQ(f.nic->sending(), 1u);
    CHECK_EQ(f.buffers_free(), f.buffers - 1);
  }
  running<> f;
  const std::uint64_t before = f.stats().unexpected;
  f.port.say_rndis({0x80000004, 28, 6, 0, 4, 16, 1}); // the reply to an old query, again
  f.port.say_rndis({0x80000005, 16, 1000, 0});
  f.port.say_rndis({0x80000006, 16, 0, 0}); // to a RESET nobody sent
  f.port.say(6, 0, 0, {}, {128, 1, 5});     // an accelerated device comes
  f.port.say(12, 0, 0, {}, {0});            // no such packet
  f.settle();
  CHECK_EQ(f.stats().unexpected, before + 5);
  f.port.arrive(f.frame(80, 4));
  CHECK(f.next() == f.frame(80, 4));
}

TEST_CASE("a send completed twice releases one lease, and its slot's next user is safe") {
  // Other sends are outstanding, or the channel itself would refuse the second completion.
  running<4> f;
  f.port.hold_sends = true;
  for (std::uint8_t i = 1; i <= 3; ++i)
    CHECK_EQ(f.send(100, i), sent);
  const std::uint64_t first = std::uint64_t{1} << 32; // the first use of slot 0
  f.port.release_sends(1);
  f.settle();
  CHECK_EQ(f.buffers_free(), f.buffers - 2);
  f.port.say(11, 0, first, {}, {108, 1}); // while nothing is in the slot
  f.settle();
  CHECK_EQ(f.nic->sending(), 2u);
  CHECK_EQ(f.stats().unexpected, 1u);
  CHECK_EQ(f.send(100, 4), sent); // in slot 0 again
  f.port.say(11, 0, first, {}, {108, 1});
  f.settle();
  CHECK_EQ(f.buffers_free(), f.buffers - 3);
  CHECK_EQ(f.nic->sending(), 3u);
  CHECK_EQ(f.stats().unexpected, 2u);
}

TEST_CASE("a frame sent after a rescind is refused before the next poll of the device") {
  running<> f;
  f.host.rescind(f.port.device);
  (void)f.bus->poll();
  CHECK_EQ(f.send(60), said(error::channel_ended));
  CHECK_EQ(f.buffers_free(), f.buffers);
}

TEST_CASE("a corrupt ring fails the device") {
  running<> f;
  f.host.set_index(*f.port.channel(), true, 0, 0xffffffff);
  frame_bytes got;
  CHECK_EQ(f.receive(got), said(error::ring_corrupt));
  CHECK_EQ(f.send(60), said(error::ring_corrupt));
  CHECK_EQ(f.buffers_free(), f.buffers);
  f.host.set_index(*f.port.channel(), true, 0, 0);
  CHECK_EQ(f.stop(), ok);
}

TEST_CASE("the guest never waits for a host that floods it") {
  running<> f({.receive_pages = 64});
  // More packets than one poll reads, all there before the first poll.
  for (int i = 0; i < 100; ++i)
    f.port.say(6, 0, 0, {}, {134, 0});
  CHECK(f.nic->poll());
  CHECK_EQ(f.stats().unexpected, 64u);
  f.port.arrive(f.frame(80, 4));
  CHECK(f.next() == f.frame(80, 4));
  CHECK_EQ(f.stats().unexpected, 100u);
}
