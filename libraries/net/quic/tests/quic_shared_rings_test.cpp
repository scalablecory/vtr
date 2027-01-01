// Servers' connections that share one connection_pools (connection_memory.hpp): when there is no
// ring, the one whose ring has gone longest without progress gives way to one that needs it;
// and a crowd of clients is done over a few rings, also beside one that holds all it can get.
#include <algorithm>
#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <utility>
#include <vector>
#include <vtr/quic/testing/harness.hpp>
#include <vtr/testing/testing.hpp>

#include "lean.hpp"
#include "peer.hpp"

using namespace vtr;
using namespace vtr::quic;
using namespace vtr::quic::testing;
using namespace quic_test;

namespace {

// The rings of all servers' connections: `count` of them at most.
struct few_rings {
  explicit few_rings(std::size_t count) {
    REQUIRE(others.size() > count);
    others.resize(others.size() - count);
    shared = &pools;
  }
  ~few_rings() { shared = nullptr; }
  few_rings(const few_rings&) = delete;
  few_rings& operator=(const few_rings&) = delete;

  [[nodiscard]] std::size_t in_use() const {
    return rings.stats().live_bytes / ring - others.size();
  }

  static inline connection_pools* shared = nullptr;
  lean::limit left{64 * ring}, plenty{std::size_t{1} << 24};
  lean::pool rings{ring, left};
  lean::pool handshakes{static_cast<std::uint32_t>(handshake_memory(4096)), plenty};
  connection_pools pools{rings, handshakes};
  std::vector<lease> others = lean::take_all(rings); // those that nobody can have
};

// A server's connection works from the shared pools, a client's from its own. A harness makes
// the client's storage first.
struct sharing : lean {
  connection_memory memory() noexcept {
    return is_client ? lean::memory() : records.memory(*few_rings::shared);
  }
  static inline bool next_is_client = true;
  bool is_client = std::exchange(next_is_client, !next_is_client);
};

// A client and the server's connection, driven by forged packets, with a clock of its own.
struct pair : established<sharing> {
  explicit pair(harness_options o = {}, std::optional<duration> ring_timeout = {},
                buffer_pool* large = nullptr)
      : established<sharing>(o, [&](basic_harness<sharing>& made) {
          if (ring_timeout)
            made.scfg->ring_timeout = *ring_timeout;
          made.scfg->send_rings = large;
          made.reconfigure_server();
        }) {
    REQUIRE(h.settle(time::milliseconds(300)));
    h.tap = [](dir d, std::vector<std::byte>&) { return d == dir::to_server; };
  }
  void at(instant when) { h.now = when; }
  // Bytes from the client; what the server then lacked, it says.
  bool gets(stream_id id, std::uint64_t offset, std::size_t size) {
    const auto before = h.server.statistics().no_memory;
    to_server(stream_frame(id, offset, size, false));
    return h.server.statistics().no_memory == before;
  }
  [[nodiscard]] bool open() const { return h.server.state() == conn_state::established; }
};

constexpr instant start{2'000'000'000}; // soon after the pairs were made: they do not go idle
constexpr instant after(double seconds) {
  return start + time::microseconds(static_cast<std::int64_t>(seconds * 1e6));
}

} // namespace

TEST_CASE("quic shared rings: one whose ring waited for ring_timeout gives way when asked") {
  few_rings few(1);
  pair holder, asks;
  holder.at(start);
  REQUIRE(holder.gets(4, 0, 100)); // nobody reads it
  asks.at(after(9.999));
  CHECK(!asks.gets(4, 0, 50));
  CHECK(holder.open());
  CHECK_EQ(few.pools.gave_way(), 0u);
  while (holder.h.ep->next_turn(after(9.999)) != nullptr) {
  }
  asks.at(after(10));
  CHECK(asks.gets(4, 0, 50)); // in the same packet
  CHECK_EQ(read_all(asks.h.server, 4), 50u);
  CHECK(holder.server_failed(transport_error::internal_error));
  CHECK_EQ(few.pools.gave_way(), 1u);
  CHECK_EQ(few.in_use(), 0u);
  CHECK_EQ(read_all(holder.h.server, 4), 0u); // its bytes are gone
  // Its endpoint gives it a turn, so its peer hears of it now.
  CHECK(holder.h.ep->next_turn(after(10)) == &holder.h.server);
  holder.h.tap = nullptr;
  holder.at(after(10));
  CHECK(holder.client_told(transport_error::internal_error));
}

TEST_CASE("quic shared rings: while there is one for each nobody gives way") {
  few_rings few(2);
  pair holder, asks;
  holder.at(start);
  REQUIRE(holder.gets(4, 0, 100));
  asks.at(after(25));
  CHECK(asks.gets(4, 0, 50));
  CHECK(holder.open());
  CHECK_EQ(few.pools.gave_way(), 0u);
}

TEST_CASE("quic shared rings: a ring that makes progress is waited for anew") {
  // Each at 9 s, then asked for at 18.9 s and at 19 s.
  enum class progress : std::uint8_t { received, read, repeated, behind_a_gap, other_stream };
  for (const progress what : {progress::received, progress::read, progress::repeated,
                              progress::behind_a_gap, progress::other_stream}) {
    few_rings few(what == progress::other_stream ? 2 : 1);
    pair holder, asks;
    holder.at(start);
    REQUIRE(holder.gets(4, 0, 100));
    holder.at(after(9));
    std::array<std::byte, 10> some{};
    bool fin = false;
    switch (what) {
    case progress::received:
      REQUIRE(holder.gets(4, 100, 1));
      break;
    case progress::read:
      REQUIRE(holder.h.server.read(4, some, fin).has_value());
      (void)holder.h.flush(); // its turn
      break;
    case progress::repeated:
      REQUIRE(holder.gets(4, 0, 100));
      break;
    case progress::behind_a_gap:
      REQUIRE(holder.gets(4, 200, 1));
      break;
    case progress::other_stream:
      REQUIRE(holder.gets(8, 0, 1));
      break;
    }
    const bool counts = what == progress::received || what == progress::read;
    asks.at(after(18.9));
    CHECK_EQ(asks.gets(4, 0, 50), !counts);
    CHECK_EQ(holder.open(), counts);
    (void)read_all(asks.h.server, 4);
    asks.at(after(19));
    CHECK(asks.gets(8, 0, 50));
    CHECK(!holder.open());
    CHECK_EQ(few.pools.gave_way(), 1u);
  }
}

TEST_CASE("quic shared rings: bytes sent wait for the peer from the write on, and from each ACK") {
  for (const bool acked : {false, true}) {
    few_rings few(1);
    pair holder, asks;
    holder.at(start);
    REQUIRE(holder.h.server.write(0, pattern(3000, 1), io::flush).has_value());
    (void)holder.h.flush();
    if (acked) { // the peer gets one packet of them, after 5 s, and says so
      bool first = true;
      holder.h.tap = [&](dir d, std::vector<std::byte>&) {
        return d == dir::to_server || std::exchange(first, false);
      };
      holder.at(after(5));
      REQUIRE(holder.h.settle(time::milliseconds(500)));
      REQUIRE(!first);
    }
    asks.at(after(acked ? 14.9 : 9.9));
    CHECK(!asks.gets(4, 0, 50));
    CHECK(holder.open());
    asks.at(after(acked ? 15.5 : 10));
    CHECK(asks.gets(4, 0, 50));
    CHECK(!holder.open());
  }
}

TEST_CASE("quic shared rings: bytes in a connection's own small ring do not make it give way") {
  few_rings few(1);
  pair holder, asks;
  holder.at(start);
  const auto one_way = holder.h.server.open_stream(stream_kind::uni);
  REQUIRE(one_way.has_value());
  REQUIRE(holder.h.server.write(*one_way, pattern(10, 1), io::flush) == 10u);
  (void)holder.h.flush(); // its turn; no acknowledgement ever comes
  REQUIRE(holder.gets(4, 0, 100));
  holder.at(after(9));
  REQUIRE(holder.gets(4, 100, 1));
  asks.at(after(18.9));
  CHECK(!asks.gets(4, 0, 50));
  CHECK(holder.open());
  asks.at(after(19));
  CHECK(asks.gets(4, 0, 50));
  CHECK(!holder.open());

  // The same stream, with a ring of the pool after its small one: that one counts.
  (void)read_all(asks.h.server, 4);
  pair other;
  other.at(after(20));
  const auto again = other.h.server.open_stream(stream_kind::uni);
  REQUIRE(again.has_value());
  other.h.tap = nullptr;
  REQUIRE(other.h.server.write(*again, pattern(10, 1), io::flush) == 10u);
  REQUIRE(other.h.settle(time::milliseconds(300)));
  REQUIRE(few.in_use() == 0);
  other.h.tap = [](dir d, std::vector<std::byte>&) { return d == dir::to_server; };
  other.at(after(21));
  REQUIRE(other.h.server.write(*again, pattern(1000, 1), io::flush) == 1000u);
  (void)other.h.flush();
  REQUIRE(few.in_use() == 1);
  asks.at(after(31));
  CHECK(asks.gets(4, 50, 50));
  CHECK(!other.open());
}

TEST_CASE("quic shared rings: what a program writes long after the last packet is not old") {
  few_rings few(1);
  pair holder, asks;
  REQUIRE(asks.gets(4, 0, 50)); // before the write, so that the pools know an old time only
  CHECK_EQ(read_all(asks.h.server, 4), 50u);
  REQUIRE(holder.h.server.write(0, pattern(10, 1), io::flush).has_value());
  asks.at(after(20)); // before the connection's turn, which would bring the time
  CHECK(!asks.gets(4, 50, 50));
  CHECK(holder.open());
  asks.at(after(25));
  CHECK(!asks.gets(4, 50, 50));
  CHECK(holder.open());
}

TEST_CASE("quic shared rings: a writer finds one too, and an empty ring kept for one begins anew") {
  few_rings few(1);
  pair holder, asks;
  holder.at(start);
  // Blocked: it keeps its ring until it was told that there is room, though all is acknowledged.
  REQUIRE(holder.h.server.write(0, pattern(ring + 1, 1), io::flush) == ring);
  holder.h.tap = nullptr;
  REQUIRE(holder.h.settle(time::seconds(1), [&] { (void)read_all(holder.h.client, 0); }));
  REQUIRE(few.in_use() == 1);
  holder.h.tap = [](dir d, std::vector<std::byte>&) { return d == dir::to_server; };
  holder.at(after(9));
  asks.at(after(9));
  REQUIRE(!asks.gets(4, 0, 50)); // tells the pools the time
  REQUIRE(holder.h.server.write(0, pattern(10, 1), io::flush) == 10u);
  (void)holder.h.flush(); // its turn
  asks.at(after(18.9));
  CHECK(!asks.gets(4, 0, 50));
  CHECK(holder.open());
  asks.at(after(19));
  asks.h.server.on_timeout(after(19));
  CHECK(asks.h.server.write(0, pattern(10, 2), io::flush).has_value());
  CHECK(!holder.open());
}

TEST_CASE("quic shared rings: the one that waited longest goes, and only one for each ring") {
  few_rings few(3);
  std::array<pair, 3> holders;
  pair asks;
  for (const std::size_t i : {std::size_t{1}, std::size_t{0}, std::size_t{2}}) {
    holders[i].at(after(i == 1 ? 0 : 1.0 + static_cast<double>(i)));
    REQUIRE(holders[i].gets(4, 0, 100));
  }
  asks.at(after(20)); // all of them are over their time
  CHECK(asks.gets(4, 0, 50));
  CHECK(holders[0].open());
  CHECK(!holders[1].open());
  CHECK(holders[2].open());
  CHECK(asks.gets(8, 0, 50));
  CHECK(!holders[0].open());
  CHECK(holders[2].open());
  CHECK(asks.gets(12, 0, 50));
  CHECK(!holders[2].open());
  CHECK_EQ(few.pools.gave_way(), 3u);
}

TEST_CASE("quic shared rings: one that asks does not give way itself, but does to the next") {
  few_rings few(1);
  pair holder, asks;
  holder.at(start);
  REQUIRE(holder.gets(4, 0, 100));
  holder.at(after(15));
  CHECK(!holder.gets(8, 0, 100));
  CHECK(holder.open());
  asks.at(after(15));
  CHECK(asks.gets(4, 0, 50));
  CHECK(!holder.open());
}

TEST_CASE("quic shared rings: without a ring_timeout a connection never gives way") {
  few_rings few(1);
  pair holder({}, duration::zero()), asks;
  holder.at(start);
  REQUIRE(holder.gets(4, 0, 100));
  asks.at(after(25));
  CHECK(!asks.gets(4, 0, 50));
  CHECK(holder.open());
}

TEST_CASE("quic shared rings: many that make progress hide one that does not for a few asks") {
  constexpr std::size_t count = 20;
  few_rings few(count + 1);
  std::vector<std::unique_ptr<pair>> busy;
  for (std::size_t i = 0; i < count; ++i) {
    busy.push_back(std::make_unique<pair>());
    busy.back()->at(start);
    REQUIRE(busy.back()->gets(4, 0, 100));
  }
  pair idle, asks;
  idle.at(after(1)); // so each of the others is looked at before it
  REQUIRE(idle.gets(4, 0, 100));
  for (auto& one : busy) {
    one->at(after(9));
    REQUIRE(one->gets(4, 100, 100));
  }
  asks.at(after(12));
  int tries = 1;
  for (; tries < 10 && !asks.gets(4, 0, 50); ++tries) {
  }
  CHECK_EQ(tries, 3); // eight of them at a time
  CHECK(!idle.open());
  for (auto& one : busy)
    CHECK(one->open());
}

namespace {
// One takes the last ring and lets it lie: who asks next gets it at the first try. With
// connections before it that are thought to have rings and have none, it takes several.
void check_idle_one_is_found() {
  pair idle, asks;
  idle.at(after(1));
  REQUIRE(idle.gets(4, 0, 100));
  asks.at(after(12));
  CHECK(asks.gets(4, 0, 50));
  CHECK(!idle.open());
}
} // namespace

TEST_CASE("quic shared rings: any number that hold nothing hide nobody") {
  // Each of them had a ring, before the one that waits took its own.
  few_rings few(1);
  std::vector<std::unique_ptr<pair>> empty;
  for (std::size_t i = 0; i < 100; ++i) {
    empty.push_back(std::make_unique<pair>());
    empty.back()->at(start);
    REQUIRE(empty.back()->gets(4, 0, 100));
    REQUIRE(read_all(empty.back()->h.server, 4) == 100u);
  }
  check_idle_one_is_found();
}

TEST_CASE("quic shared rings: a stream that ends before its writer was told of room is forgotten") {
  few_rings few(1);
  std::vector<std::unique_ptr<pair>> done;
  for (std::size_t i = 0; i < 20; ++i) {
    done.push_back(std::make_unique<pair>());
    auto& h = done.back()->h;
    h.tap = nullptr;
    const stream_id id = *h.server.open_stream(stream_kind::uni);
    REQUIRE(h.server.write(id, pattern(ring + 10, 1), io::flush) ==
            std::size_t{ring}); // the writer is blocked, and asks for no event
    REQUIRE(h.run_until(
        [&] {
          (void)read_all(h.client, id);
          return h.server.writable(id) == ring;
        },
        time::seconds(5)));
    REQUIRE(few.in_use() == 1);
    REQUIRE(h.server.write(id, pattern(10, 1), io::flush | io::end) == std::size_t{10});
    REQUIRE(h.run_until([&] { return few.in_use() == 0; }, time::seconds(5)));
  }
  check_idle_one_is_found();
}

TEST_CASE("quic shared rings: a session ticket that nobody acknowledged is forgotten with its "
          "connection's close") {
  few_rings few(1);
  std::vector<std::unique_ptr<basic_harness<sharing>>> closed;
  for (std::size_t i = 0; i < 20; ++i) {
    closed.push_back(std::make_unique<basic_harness<sharing>>(
        harness_options{.server_tls = {.side = role::server, .seed = 2, .ticket = 300}}));
    auto& h = *closed.back();
    h.tap = [](dir d, std::vector<std::byte>& b) {
      return d == dir::to_server || is_long_header(b[0]);
    };
    REQUIRE(h.start());
    REQUIRE(h.run_until([&] { return h.server.handshake_confirmed(); }));
    REQUIRE(few.in_use() == 1);
    h.server.close(0, {});
    REQUIRE(h.run_until([&] { return few.in_use() == 0; }, time::seconds(5)));
  }
  check_idle_one_is_found();
}

TEST_CASE("quic shared rings: the larger rings of one that went deaf count too") {
  few_rings few(1);
  few.others.clear();
  lean::pool large{4 * ring, few.left}; // from the same memory; it keeps two when all come back
  pair holder({}, {}, &large), asks;
  holder.h.tap = nullptr;
  std::array<stream_id, 4> ids{};
  for (stream_id& id : ids)
    id = *holder.h.server.open_stream(stream_kind::uni);
  const auto some = pattern(ring + 1000, 1);
  // A ring's worth is acknowledged on each, so none has a ring when its larger one comes.
  const std::size_t rings_at_first = few.rings.stats().live_bytes;
  for (const stream_id id : ids) {
    REQUIRE(holder.h.server.write(id, pattern(ring, 2), io::flush) == std::size_t{ring});
    const auto all_back = [&] {
      (void)read_all(holder.h.client, id);
      return few.rings.stats().live_bytes == rings_at_first;
    };
    REQUIRE(holder.h.run_until(all_back, time::seconds(5)));
  }
  REQUIRE(large.stats().live_bytes == 0);
  const auto all_large = [&] {
    for (const stream_id id : ids) {
      (void)holder.h.server.write(id, some, io::flush);
      (void)read_all(holder.h.client, id);
    }
    (void)holder.h.events(holder.h.server);
    return large.stats().live_bytes == ids.size() * 4 * ring;
  };
  REQUIRE(holder.h.run_until(all_large, time::seconds(5)));
  holder.h.tap = [](dir d, std::vector<std::byte>&) { return d == dir::to_server; };
  (void)holder.h.flush();
  const auto rest = lean::take_all(few.rings);
  const instant deaf = holder.h.now;
  asks.at(deaf);
  CHECK(!asks.gets(4, 0, 50));
  CHECK(holder.open());
  asks.at(deaf + time::seconds(10));
  CHECK(asks.gets(4, 0, 50));
  CHECK(!holder.open());
  CHECK_EQ(large.stats().live_bytes, 0u);
}

TEST_CASE("quic shared rings: a CRYPTO ring is waited for too, and empty frames renew none") {
  // An endpoint whose sessions stay, so that TLS bytes can still come after the handshake.
  for (const bool of_crypto : {true, false}) {
    few_rings few(2); // bytes behind a gap leave the last one
    pair asks;
    basic_harness<sharing>* its = nullptr;
    established<sharing> holder({}, [&](basic_harness<sharing>& made) {
      its = &made;
      endpoint_config ec{.connection = *made.scfg,
                         .tls = {its, [](void* of, std::size_t) noexcept -> tls_session* {
                                   return &static_cast<basic_harness<sharing>*>(of)->stls;
                                 }}};
      made.ep.reset();
      made.ep.emplace(ec, std::span<connection* const>(made.slots));
    });
    REQUIRE(holder.h.settle(time::milliseconds(300)));
    holder.h.tap = [](dir d, std::vector<std::byte>&) { return d == dir::to_server; };
    holder.h.now = start;
    const auto crypto = [](std::uint64_t offset, std::size_t size) {
      return frames([&](writer& w) { write_crypto(w, offset, pattern(size)); });
    };
    if (of_crypto) { // behind a gap, so TLS does not see them
      holder.to_server(crypto(1, 10));
    } else {
      REQUIRE(holder.h.server.write(0, pattern(10, 1), io::flush) == 10u);
      (void)holder.h.flush();
    }
    REQUIRE(few.in_use() == 1);
    const auto rest = lean::take_all(few.rings);
    holder.h.now = after(9);
    holder.to_server(of_crypto ? crypto(0, 0) : stream_frame(0, 1, 0, false));
    asks.at(after(9.9));
    CHECK(!asks.gets(4, 0, 50));
    CHECK(holder.h.server.state() == conn_state::established);
    asks.at(after(10));
    CHECK(asks.gets(4, 0, 50));
    CHECK(holder.h.server.state() != conn_state::established);
  }
}

TEST_CASE("quic shared rings: a connection that ended or is made anew is no longer asked") {
  few_rings few(2);
  auto gone = std::make_unique<pair>();
  pair anew, asks;
  gone->at(start);
  REQUIRE(gone->gets(4, 0, 100));
  anew.at(start);
  REQUIRE(anew.gets(4, 0, 100));
  gone.reset();
  anew.h.server.reset();
  CHECK_EQ(few.in_use(), 0u);
  const auto all = lean::take_all(few.rings);
  asks.at(after(20));
  CHECK(!asks.gets(4, 0, 50));
  CHECK(anew.h.server.state() == conn_state::idle);
  CHECK_EQ(few.pools.gave_way(), 0u);
}

TEST_CASE("quic shared rings: one that is closing gives the bytes back that nobody read") {
  few_rings few(1);
  pair holder, asks;
  holder.at(start);
  REQUIRE(holder.gets(4, 0, 100));
  holder.h.server.close(7, {});
  REQUIRE(holder.h.server.state() == conn_state::closing);
  CHECK_EQ(few.in_use(), 1u); // they can still be read
  asks.at(after(10));
  CHECK(asks.gets(4, 0, 50));
  CHECK_EQ(holder.h.server.close_reason().code, 7u);
}

// ---------------------------------------------------------------------------------------
// A crowd: each client sends three streams of up to 11,000 bytes and gets them back.

namespace {

struct guest {
  struct one {
    stream_id id = 0;
    std::vector<std::byte> up, got_up, got_down;
    std::size_t sent = 0, echoed = 0;
    bool up_fin = false, down_fin = false;
  };
  explicit guest(std::uint64_t seed, double loss)
      : link(harness_options{.seed = seed, .link = {.loss = loss}}) {
    REQUIRE(link.handshake());
    for (std::size_t k = 0; k < streams.size(); ++k) {
      streams[k].id = *link.client.open_stream(stream_kind::bidi);
      streams[k].up = pattern(1000 + 5000 * k, static_cast<std::uint8_t>(seed * 7 + k));
    }
  }
  static void take(connection& from, one& s, std::vector<std::byte>& into, bool& ended) {
    std::array<std::byte, 3000> part{};
    std::size_t n = 0;
    for (bool fin = false; !ended && ((n = from.read(s.id, part, fin).value_or(0)) != 0 || fin);
         ended = fin)
      into.insert(into.end(), part.begin(), part.begin() + static_cast<std::ptrdiff_t>(n));
  }
  static std::size_t put(connection& to, const one& s, std::span<const std::byte> rest) {
    return to.write(s.id, rest, io::flush | io::end).value_or(0);
  }
  void turn() {
    for (one& s : streams) {
      if (s.sent < s.up.size())
        s.sent += put(link.client, s, std::span(s.up).subspan(s.sent));
      take(link.server, s, s.got_up, s.up_fin);
      if (s.up_fin && s.echoed < s.got_up.size())
        s.echoed += put(link.server, s, std::span(s.got_up).subspan(s.echoed));
      take(link.client, s, s.got_down, s.down_fin);
    }
    (void)link.events(link.server);
    (void)link.events(link.client);
  }
  [[nodiscard]] bool done() const {
    return std::ranges::all_of(streams, [](const one& s) { return s.down_fin; });
  }
  [[nodiscard]] bool right() const {
    return std::ranges::all_of(streams, [](const one& s) { return s.got_down == s.up; });
  }
  basic_harness<sharing> link;
  std::array<one, 3> streams;
};

struct outcome {
  std::size_t done = 0, right = 0, gave_way = 0, held = 0; // held: rings, when all was over
  duration took{};                                         // until the last was done
  bool holder_open = false;
};

// 20 clients at `rings` rings, all by one clock, for at most a minute. With `holder`, one
// more has a byte behind a gap on each of 12 streams before they come, and takes every ring that
// it is given again; its connection has this ring_timeout.
outcome crowd(std::size_t rings, double loss, std::optional<duration> holder = {}) {
  few_rings few(rings);
  std::vector<std::unique_ptr<guest>> guests;
  for (std::uint64_t i = 0; i < 20; ++i)
    guests.push_back(std::make_unique<guest>(i + 1, loss));
  std::optional<pair> holds;
  if (holder)
    holds.emplace(harness_options{.seed = 99}, *holder);
  instant now{};
  for (const auto& g : guests)
    now = std::max(now, g->link.now);
  if (holds)
    now = std::max(now, holds->h.now);
  const instant began = now;
  const auto grab = [&] {
    holds->at(now);
    for (stream_id id = 4; id < 52; id += 4)
      (void)holds->gets(id, 5, 1);
  };
  if (holds) {
    grab();
    CHECK(few.in_use() + 1 >= rings); // all but the last
  }
  outcome out;
  constexpr duration tick = time::milliseconds(5);
  for (int i = 0; i < 12'000 && out.done < guests.size(); ++i, now = now + tick) {
    if (holds && i % 200 == 0 && holds->open())
      grab();
    out.done = 0;
    for (const auto& g : guests) { // also those that are done: ACKs are on their way
      REQUIRE(g->link.settle(now - g->link.now, [&] { g->turn(); }));
      g->link.now = now;
      out.done += g->done();
    }
    out.took = now - began;
  }
  for (const auto& g : guests) {
    out.right += g->right();
    (void)g->link.settle(time::seconds(1));
  }
  out.gave_way = few.pools.gave_way();
  out.held = few.in_use();
  out.holder_open = holds && holds->open();
  return out;
}

} // namespace

TEST_CASE("quic shared rings: twenty clients are done over four rings, with loss and without") {
  for (const double loss : {0.0, 0.05}) {
    const outcome out = crowd(4, loss);
    CHECK_EQ(out.done, 20u);
    CHECK_EQ(out.right, 20u);
    CHECK_EQ(out.gave_way, 0u);
    CHECK_EQ(out.held, 0u);
  }
}

TEST_CASE("quic shared rings: twenty clients are done beside one that holds all rings it can") {
  for (const double loss : {0.0, 0.02}) {
    const outcome out = crowd(8, loss, time::seconds(10));
    CHECK_EQ(out.done, 20u);
    CHECK_EQ(out.right, 20u);
    CHECK_EQ(out.gave_way, 1u); // that one, and none of the twenty
    CHECK(!out.holder_open);
    CHECK_EQ(out.held, 0u);
    CHECK(out.took >= time::seconds(10)); // some did wait for it
  }
  // With more loss all are done at the one ring that is left: bytes that come in order need it
  // only for a moment, and a second probe timeout sends the first that are missing.
  const outcome alone = crowd(8, 0.05, time::seconds(10));
  CHECK_EQ(alone.done, 20u);
  CHECK_EQ(alone.right, 20u);
  CHECK(alone.took < time::seconds(10));
  // Without the bound it holds them for good, and that is what the others lacked.
  const outcome out = crowd(8, 0, duration::zero());
  CHECK(out.done < 20u);
  CHECK_EQ(out.held, 7u);
}
