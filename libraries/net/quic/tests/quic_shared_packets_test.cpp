// connection::share_packets: what io::more holds back on several streams goes together, in the
// packets that it fills, in any other that goes, and when the caller says so. Without it io::more
// is a promise of each stream's writer alone (quic_connection_test, "write modes").
#include <algorithm>
#include <array>
#include <cstddef>
#include <numeric>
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

// A client that shares packets, and the STREAM octets of each packet that it sends.
struct sharer {
  explicit sharer(std::uint64_t max_data = 0) {
    net.scfg->max_streams_uni = 12;
    net.scfg->max_streams_bidi = 1;
    net.ccfg->max_streams_uni = net.ccfg->max_streams_bidi = 1; // the others are for its own
    if (max_data != 0)
      net.scfg->max_data = max_data;
    net.reconfigure_server();
    REQUIRE(net.handshake());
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
  harness net;
  eavesdropper eaves;
  std::vector<packet> sent;
};

using octets = std::vector<std::size_t>;
// A stream's, of the harness: seven full packets and a tail. The peer's window is as large.
constexpr std::size_t buffer = 8192;
bool is_full(std::size_t stream_octets) { return stream_octets > 1100; }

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
  sharer s;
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
  CHECK(s.turn() == octets{buffer - std::accumulate(first.begin(), first.end(), 0uz) + 20});
}

TEST_CASE("quic shared packets: where the peer's window ends, a tail does not stay for more") {
  sharer s(buffer - 5); // the connection's: it ends within the buffer's tail
  const stream_id a = s.open();
  REQUIRE(s.more(a, 10'000) == buffer);
  const octets first = s.turn();
  CHECK_EQ(first.size(), 7u);
  CHECK(std::ranges::all_of(first, is_full));
  CHECK(s.net.client.holds());
  CHECK(!s.net.client.release_held(false));
  CHECK_EQ(s.turn().size(), 1u);
}

TEST_CASE("quic shared packets: a full buffer's tail goes when nothing is on its way") {
  sharer s;
  const stream_id a = s.open();
  REQUIRE(s.more(a, 10'000) == buffer);
  CHECK(s.turn().size() == 7u);
  CHECK(!s.net.client.release_held()); // and with the caller's word at once
  CHECK_EQ(s.turn().size(), 1u);

  sharer t;
  const stream_id c = t.open();
  REQUIRE(t.more(c, 10'000) == buffer);
  CHECK(t.turn().size() == 7u);
  (void)t.net.run_until([] { return false; }, time::seconds(1)); // all seven are acknowledged
  CHECK(t.net.client.holds());
  CHECK(!t.net.client.release_held(false));
  CHECK_EQ(t.turn().size(), 1u);
}
