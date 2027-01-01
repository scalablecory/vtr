// connection::share_packets: what io::more holds back on several streams goes together, in the
// packets that it fills, in any other that goes, and when the caller says so. Without it io::more
// is a promise of each stream's writer alone (quic_connection_test, "write modes"). And with and
// without it: the tail of a full send buffer, which stays while its writer has more.
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <numeric>
#include <utility>
#include <vector>
#include <vtr/quic/testing/harness.hpp>
#include <vtr/testing/testing.hpp>

#include "decode.hpp"
#include "util.hpp"

using namespace vtr;
using namespace vtr::quic;
using namespace vtr::quic::testing;
using namespace quic_test;

namespace {

// Send rings of `Ring` octets, and larger receive rings, which are the peer's windows.
template <std::uint32_t Ring, std::size_t Window>
struct uneven : connection_storage<16, Window, 4096, 128> {
  static_assert(Ring < Window);
  connection_memory memory() noexcept {
    const connection_memory laid_out = connection_storage<16, Window, 4096, 128>::memory();
    for (auto& s : laid_out.streams)
      s.tx.reset(s.tx.mem, Ring);
    return laid_out;
  }
};

// A client, which shares packets or not, and the STREAM octets of each packet that it sends.
template <class Storage = storage, bool Shares = true>
struct basic_sharer {
  explicit basic_sharer(std::uint64_t max_data = 0, duration latency = time::milliseconds(10))
      : net({.link = {.latency = latency}}) {
    net.scfg->max_streams_uni = 12;
    net.scfg->max_streams_bidi = 1;
    net.ccfg->max_streams_uni = net.ccfg->max_streams_bidi = 1; // the others are for its own
    if (max_data != 0)
      net.scfg->max_data = max_data;
    net.reconfigure_server();
    REQUIRE(net.handshake());
    if (Shares)
      net.client.share_packets();
    REQUIRE(eaves.keys[2].install(cipher_suite::aes128_gcm_sha256,
                                  net.ctls.secret(level::application, true)));
    net.tap = [this](dir d, std::vector<std::byte>& b) {
      if (d != dir::to_server)
        return true;
      for (const auto& p : eaves.open(b)) {
        packet seen;
        for (const auto& f : p.frames())
          if (f.type == frame_type::stream) {
            ++seen.streams;
            seen.octets += f.data.size();
          }
        if (seen.streams != 0)
          sent.push_back(seen);
      }
      return true;
    };
  }
  stream_id open() {
    const auto id = net.client.open_stream(stream_kind::uni);
    REQUIRE(id.has_value());
    return *id;
  }
  // `size` octets with io::more; how many the stream took.
  std::size_t more(stream_id id, std::size_t size) {
    return net.client.write(id, pattern(size, 3), io::more).value_or(0);
  }
  // What the client sends now, before anything comes back.
  std::vector<std::size_t> turn() {
    sent.clear();
    net.flush();
    std::vector<std::size_t> octets;
    for (const packet& p : sent)
      octets.push_back(p.octets);
    return octets;
  }
  struct packet {
    std::size_t streams = 0, octets = 0;
  };
  basic_harness<Storage> net;
  eavesdropper eaves;
  std::vector<packet> sent;
};

using octets = std::vector<std::size_t>;
// A stream's, of the harness: seven full packets and a tail. The peer's window is as large.
constexpr std::size_t buffer = 8192;
bool is_full(std::size_t stream_octets) { return stream_octets > 1100; }
std::size_t sum(const octets& sizes) { return std::accumulate(sizes.begin(), sizes.end(), 0uz); }
std::size_t part_filled(const octets& sizes) {
  return sizes.size() - static_cast<std::size_t>(std::ranges::count_if(sizes, is_full));
}

using sharer = basic_sharer<>;
using roomy_sharer = basic_sharer<uneven<buffer, 65536>>; // the ring ends first, not the window

// A client that does not share packets, whose streams send from `Ring` octets, more than 16
// packets. A first stream has opened the congestion window, so that a full ring goes at once.
constexpr std::uint32_t long_ring = 32768;
template <std::uint32_t Ring = long_ring, std::size_t Window = 131072>
struct plain_sender : basic_sharer<uneven<Ring, Window>, false> {
  explicit plain_sender(duration latency = time::milliseconds(10))
      : basic_sharer<uneven<Ring, Window>, false>(1u << 30, latency) {
    transfer warm{this->net.client, this->net.server, this->open(), pattern(200'000, 5)};
    REQUIRE(this->net.run_until([&] { return warm.pump(); }));
    REQUIRE(this->net.settle(time::seconds(1)));
  }
  // Writes more than the ring takes, and sends what goes at once.
  octets fill(stream_id id) {
    REQUIRE(this->net.client.write(id, pattern(Ring + 10'000, 1), io::flush).value_or(0) == Ring);
    return this->turn();
  }
};

} // namespace

TEST_CASE("quic shared packets: small writes of several streams wait until they fill a packet "
          "together") {
  sharer s;
  const stream_id a = s.open(), b = s.open(), c = s.open();
  CHECK(!s.net.client.holds());
  CHECK_EQ(s.more(a, 500), 500u);
  CHECK_EQ(s.more(b, 500), 500u);
  CHECK(s.turn().empty());
  CHECK(s.net.client.holds());
  CHECK_EQ(s.more(c, 300), 300u);
  const octets sizes = s.turn();
  REQUIRE(sizes.size() == 1u);
  CHECK(sizes[0] > 1100u);
  CHECK_EQ(s.sent[0].streams, 3u);
  CHECK(s.net.client.holds()); // the rest
}

TEST_CASE("quic shared packets: what waits goes with another stream's flush") {
  sharer s;
  const stream_id a = s.open(), b = s.open();
  CHECK_EQ(s.more(a, 100), 100u);
  REQUIRE(s.net.client.write(b, pattern(10, 6), io::flush).has_value());
  CHECK(s.turn() == octets{110});
  CHECK(!s.net.client.holds());
}

TEST_CASE("quic shared packets: release_held sends what waits, and what comes later waits again") {
  sharer s;
  const stream_id a = s.open(), b = s.open();
  CHECK_EQ(s.more(a, 100), 100u);
  CHECK_EQ(s.more(b, 50), 50u);
  CHECK(!s.net.client.release_held());
  CHECK(!s.net.client.holds());
  CHECK(s.turn() == octets{150});
  CHECK_EQ(s.more(a, 70), 70u);
  CHECK(s.turn().empty());
  CHECK(s.net.client.holds());
}

TEST_CASE(
    "quic shared packets: streams that do not fit into one packet do not count as filling it") {
  sharer s;
  // A packet has at most 10 STREAM frames: 1,050 octets of these, though 1,155 wait.
  for (int i = 0; i < 11; ++i)
    CHECK_EQ(s.more(s.open(), 105), 105u);
  CHECK(s.turn().empty());
  CHECK(s.net.client.holds());
  CHECK(!s.net.client.release_held());
  CHECK(s.turn() == octets({1050, 105}));
}

TEST_CASE("quic shared packets: what the peer's window holds back does not wait for more, and goes "
          "when it opens") {
  sharer s(2000);
  const stream_id a = s.open(), b = s.open();
  REQUIRE(s.net.client.write(a, pattern(2000, 1), io::flush).has_value());
  (void)s.turn();
  CHECK_EQ(s.more(b, 300), 300u);
  CHECK(!s.net.client.holds());
  CHECK(!s.net.client.release_held());
  CHECK(s.turn().empty());
  std::size_t came = 0;
  CHECK(s.net.run_until(
      [&] {
        std::array<std::byte, 4096> out{};
        bool fin = false;
        (void)s.net.server.read(a, out, fin);
        return (came += s.net.server.read(b, out, fin).value_or(0)) == 300;
      },
      time::seconds(2)));
}

TEST_CASE("quic shared packets: behind a stream's shut window, or the congestion window, nothing "
          "waits for more") {
  sharer s;
  const stream_id a = s.open();
  REQUIRE(s.net.client.write(a, pattern(buffer, 1), io::flush).value_or(0) == buffer);
  (void)s.net.run_until([] { return false; }, time::seconds(1)); // acknowledged, and nobody read it
  CHECK_EQ(s.more(a, 300), 300u);
  CHECK(!s.net.client.holds());

  sharer t;
  for (int i = 0; i < 2; ++i)
    REQUIRE(t.net.client.write(t.open(), pattern(buffer, 1), io::flush).value_or(0) == buffer);
  const octets sizes = t.turn();
  CHECK(std::accumulate(sizes.begin(), sizes.end(), 0uz) < 2 * buffer); // the window is shut
  CHECK_EQ(t.more(t.open(), 100), 100u);
  CHECK(!t.net.client.holds());
}

TEST_CASE("quic shared packets: a full buffer's tail stays for what its writer has more, while "
          "acknowledgments are due") {
  roomy_sharer s;
  const stream_id a = s.open();
  REQUIRE(s.more(a, 10'000) == buffer);
  CHECK(s.net.client.release_held(false)); // nothing is on its way, but these seven will be
  const octets first = s.turn();
  REQUIRE(first.size() == 7u);
  CHECK(std::ranges::all_of(first, is_full));
  CHECK(s.net.client.holds());
  CHECK(s.net.client.release_held(false));
  CHECK(s.turn().empty());
  // Another stream's, whose writer has no more, does not stay, and takes the tail along.
  const stream_id b = s.open();
  CHECK_EQ(s.more(b, 20), 20u);
  CHECK(s.net.client.release_held(false));
  CHECK(s.turn() == octets{buffer - sum(first) + 20});
}

TEST_CASE("quic shared packets: where the peer's window ends, a tail does not stay for more") {
  // Within the buffer's tail, or behind it with less than a packet's room.
  for (const std::uint64_t window : {buffer - 5, buffer + 1100}) {
    roomy_sharer s(window); // the connection's
    const stream_id a = s.open();
    REQUIRE(s.more(a, 10'000) == buffer);
    const octets first = s.turn();
    CHECK_EQ(first.size(), 7u);
    CHECK(std::ranges::all_of(first, is_full));
    CHECK(s.net.client.holds());
    CHECK(!s.net.client.release_held(false));
    CHECK_EQ(s.turn().size(), 1u);
  }
  sharer t; // the stream's, which ends with the buffer
  const stream_id b = t.open();
  REQUIRE(t.more(b, 10'000) == buffer);
  CHECK_EQ(t.turn().size(), 7u);
  CHECK(!t.net.client.release_held(false));
  CHECK_EQ(t.turn().size(), 1u);
}

TEST_CASE("quic shared packets: a full buffer's tail goes when nothing is on its way") {
  roomy_sharer s;
  const stream_id a = s.open();
  REQUIRE(s.more(a, 10'000) == buffer);
  CHECK(s.turn().size() == 7u);
  CHECK(!s.net.client.release_held()); // and with the caller's word at once
  CHECK_EQ(s.turn().size(), 1u);

  roomy_sharer t;
  const stream_id c = t.open();
  REQUIRE(t.more(c, 10'000) == buffer);
  CHECK(t.turn().size() == 7u);
  (void)t.net.run_until([] { return false; }, time::seconds(1)); // all seven are acknowledged
  CHECK(t.net.client.holds());
  CHECK(!t.net.client.release_held(false));
  CHECK_EQ(t.turn().size(), 1u);
}

// The rest: each writer for itself, with io::flush, from a buffer of more than 16 packets.

TEST_CASE("quic shared packets: a long write that fills the buffer again and again goes in full "
          "packets, whatever the path's delay") {
  for (const int delay_us : {100, 5'000, 50'000}) {
    plain_sender<> s(time::microseconds(delay_us));
    transfer up{s.net.client, s.net.server, s.open(), pattern(300'000, 9)};
    up.chunk = up.data.size(); // one piece, and its rest again when there is room
    s.sent.clear();
    REQUIRE(s.net.run_until([&] { return up.pump(); }));
    CHECK(up.got == up.data);
    octets sizes;
    for (const auto& p : s.sent)
      sizes.push_back(p.octets);
    CHECK_EQ(sum(sizes), up.data.size()); // nothing was sent twice
    CHECK(part_filled(sizes) <= 2u);
  }
}

TEST_CASE("quic shared packets: a flushed tail of a full buffer stays until its writer adds to it "
          "or says that it has no more") {
  const auto tail_of = [](auto& s, stream_id id) {
    const octets first = s.fill(id);
    CHECK_EQ(part_filled(first), 0u);
    CHECK(sum(first) < long_ring);
    CHECK(s.turn().empty());
    return long_ring - sum(first);
  };
  plain_sender<> flushed;
  const stream_id a = flushed.open();
  const std::size_t tail = tail_of(flushed, a);
  CHECK(flushed.net.client.write(a, {}, io::flush).has_value()); // a flush behind it
  CHECK(flushed.turn() == octets{tail});

  plain_sender<> ended;
  const stream_id b = ended.open();
  CHECK(tail_of(ended, b) == tail);
  CHECK(ended.net.client.write(b, {}, io::write | io::end).has_value());
  CHECK(ended.turn() == octets{tail});

  plain_sender<> stopped;
  (void)tail_of(stopped, stopped.open());
  CHECK(!stopped.net.client.release_held()); // the connection's driver says so
  CHECK(stopped.turn() == octets{tail});

  // Another stream's packet does not wait for it.
  plain_sender<> other;
  (void)tail_of(other, other.open());
  CHECK(other.net.client.write(other.open(), pattern(20, 2), io::flush).has_value());
  const octets with = other.turn();
  CHECK_EQ(with.size(), 1u);
  CHECK(sum(with) >= 20u);
}

TEST_CASE("quic shared packets: bytes whose flush was taken whole go at once, whatever is written "
          "behind them") {
  for (const std::size_t taken : {0u, 1u, 100u, 2'000u}) { // of the write behind them
    plain_sender<> s;
    const stream_id id = s.open();
    const std::size_t before = long_ring - taken - 200;
    REQUIRE(s.net.client.write(id, pattern(before), io::more).value_or(0) == before);
    REQUIRE(s.net.client.write(id, pattern(200), io::flush).value_or(0) == 200u);
    REQUIRE(s.net.client.write(id, pattern(10'000), io::flush).value_or(9) == taken);
    CHECK(sum(s.turn()) >= long_ring - taken);
  }
}

TEST_CASE("quic shared packets: once a flush's bytes are sent, the tail of what fills the buffer "
          "later stays") {
  plain_sender<> s;
  const stream_id id = s.open();
  REQUIRE(s.net.client.write(id, pattern(200), io::flush).value_or(0) == 200u);
  CHECK(sum(s.turn()) >= 200u);
  REQUIRE(s.net.client.write(id, pattern(100'000), io::flush).value_or(0) == long_ring - 200);
  const octets sizes = s.turn();
  CHECK(sizes.size() >= 20u);
  CHECK_EQ(part_filled(sizes), 0u);
  CHECK(s.net.client.unsent(id) > 0u);
}

TEST_CASE("quic shared packets: a flush taken whole goes as soon as the congestion window lets it, "
          "whatever is written behind it") {
  // How long the peer waits for the flushed bytes, which the first window does not take.
  const auto wait_of = [](bool more_behind) {
    constexpr std::uint32_t ring = 65536;
    basic_sharer<uneven<ring, 1u << 20>, false> s(1u << 30);
    const stream_id id = s.open();
    REQUIRE(s.net.client.write(id, pattern(ring - 100), io::flush).has_value());
    CHECK(sum(s.turn()) < ring / 2); // the window is shut
    if (more_behind)
      REQUIRE(s.net.client.write(id, pattern(10'000), io::flush).value_or(0) == 100u);
    std::size_t came = 0;
    const instant begin = s.net.now;
    REQUIRE(s.net.run_until(
        [&] {
          std::array<std::byte, 4096> b{};
          bool fin = false;
          while (const auto n = s.net.server.read(id, b, fin).value_or(0))
            came += n;
          return came >= ring - 100;
        },
        time::seconds(3)));
    return s.net.now - begin;
  };
  CHECK_EQ(wait_of(true).ns, wait_of(false).ns);
}

TEST_CASE("quic shared packets: a reset stream has no tail that stays") {
  plain_sender<> s;
  const stream_id id = s.open();
  REQUIRE(s.net.client.write(id, pattern(long_ring + 100), io::more).value_or(0) == long_ring);
  (void)s.turn();
  CHECK(s.net.client.release_held(false));
  REQUIRE(s.net.client.reset_stream(id, 7).has_value());
  CHECK(!s.net.client.release_held(false));
}

TEST_CASE("quic shared packets: a flushed tail goes without its writer once the room that it "
          "waited for is there") {
  for (const bool listens : {false, true}) {
    plain_sender<> s;
    const stream_id id = s.open();
    std::size_t went = sum(s.fill(id));
    CHECK(went < long_ring);
    s.sent.clear();
    // The writer hears of room, or does not ask; it writes nothing either way.
    const instant began = s.net.now;
    REQUIRE(s.net.run_until([&] {
      event e;
      while (listens && s.net.client.poll_event(e)) {
      }
      went += std::exchange(s.sent, {}).size() != 0 ? long_ring - went : 0;
      return went == long_ring;
    }));
    CHECK(s.net.now - began <= time::milliseconds(25)); // a round trip of 20 ms, and no timeout
  }
}

TEST_CASE("quic shared packets: a flushed tail goes when its writer has heard of room and adds "
          "nothing, though most before it is still on its way") {
  plain_sender<> s;
  const stream_id id = s.open();
  auto count = s.net.tap;
  std::size_t packets = 0;
  s.net.tap = [&](dir d, std::vector<std::byte>& b) { // two come, and bring one ACK
    (void)count(d, b);
    return d != dir::to_server || ++packets <= 2;
  };
  const std::size_t tail = long_ring - sum(s.fill(id));
  CHECK(tail != 0u);
  s.sent.clear();
  const instant began = s.net.now;
  bool heard = false;
  REQUIRE(s.net.run_until([&] {
    event e;
    while (s.net.client.poll_event(e))
      heard |= e.kind == event_kind::writable;
    return !s.sent.empty();
  }));
  CHECK(heard);
  CHECK_EQ(s.sent[0].octets, tail); // and no probe of what came before it
  CHECK(s.net.now - began <= time::milliseconds(25));
}

TEST_CASE("quic shared packets: a flushed tail comes though all before it is lost") {
  plain_sender<> s;
  const stream_id id = s.open();
  auto count = s.net.tap;
  bool lost = true;
  s.net.tap = [&](dir d, std::vector<std::byte>& b) {
    (void)count(d, b);
    return d != dir::to_server || !lost;
  };
  const octets first = s.fill(id);
  CHECK(sum(first) < long_ring);
  lost = false;
  std::size_t came = 0;
  CHECK(s.net.run_until(
      [&] {
        std::array<std::byte, 4096> out{};
        bool fin = false;
        while (const std::size_t n = s.net.server.read(id, out, fin).value_or(0))
          came += n;
        return came == long_ring;
      },
      time::seconds(3)));
}

TEST_CASE("quic shared packets: a flushed tail does not stay in a short buffer, nor where the "
          "peer's window ends") {
  // Seven packets: over a path whose round trip empties them, the tail's part would be missed.
  plain_sender<buffer, 65536> brief;
  CHECK_EQ(sum(brief.fill(brief.open())), buffer);

  plain_sender<long_ring, long_ring + 1100> narrow; // the stream's window
  CHECK_EQ(sum(narrow.fill(narrow.open())), long_ring);
}
