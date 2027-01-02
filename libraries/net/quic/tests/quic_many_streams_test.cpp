// Any number of streams on one connection (connection_memory.hpp): what it holds while it is idle,
// while streams are open and while packets are on their way, and a client that never stops opening
// them.
#include <array>
#include <cstdint>
#include <vector>
#include <vtr/allocators/pool.hpp>
#include <vtr/quic/testing/harness.hpp>
#include <vtr/testing/testing.hpp>

#include "lean.hpp"
#include "peer.hpp"

using namespace vtr;
using namespace vtr::quic;
using namespace vtr::quic::testing;
using namespace quic_test;

namespace {

// Blocks of alloc::default_pool in use: the records of both connections' streams and packets, and
// a few that stay: the endpoint's index, and one for each of the pools' slabs of rings.
std::uint64_t records() {
  const alloc::pool_stats s = alloc::default_pool::stats();
  return s.allocations - s.frees;
}

// As many streams of a pair as its client may open now, each with a byte that is not its last.
std::size_t open_all(connection& client, std::size_t most) {
  std::size_t opened_now = 0;
  for (; opened_now < most; ++opened_now) {
    const auto id = client.open_stream(stream_kind::bidi);
    if (!id)
      break;
    REQUIRE(client.write(*id, pattern(1, 1), io::flush).value_or(0) == 1);
  }
  return opened_now;
}

} // namespace

TEST_CASE("quic many streams: a connection whose streams have ended holds no record") {
  lean_pair pair;
  std::array<std::byte, 64> into{};
  bool fin = false;
  pair.quiet();
  // The pair's first stream is open still: one record on each side, and nothing on its way.
  const std::uint64_t before = records() - 2;
  REQUIRE(pair.h.client.write(0, {}, io::flush | io::end).has_value());
  REQUIRE(pair.h.server.write(0, {}, io::flush | io::end).has_value());
  pair.quiet();
  REQUIRE(pair.h.client.read(0, into, fin).has_value());
  REQUIRE(pair.h.server.read(0, into, fin).has_value());
  pair.quiet();
  CHECK_EQ(records() - before, 0u);
  // And so after 300 of them at once.
  std::vector<stream_id> ids;
  while (ids.size() < 300)
    if (const auto id = pair.h.client.open_stream(stream_kind::bidi)) {
      REQUIRE(pair.h.client.write(*id, pattern(5, 1), io::flush | io::end).has_value());
      ids.push_back(*id);
    } else {
      pair.quiet();
    }
  pair.quiet();
  CHECK(records() - before >= 600);
  for (const stream_id id : ids) {
    CHECK_EQ(pair.h.server.read(id, into, fin).value_or(0), 5u);
    REQUIRE(pair.h.server.write(id, pattern(7, 1), io::flush | io::end).has_value());
  }
  pair.quiet();
  for (const stream_id id : ids)
    CHECK_EQ(pair.h.client.read(id, into, fin).value_or(0), 7u);
  pair.quiet();
  CHECK_EQ(records() - before, 0u);
  CHECK_EQ(pair.server_rings(), 0u);
  CHECK_EQ(pair.client_rings(), 0u);
}

TEST_CASE("quic many streams: 10,000 are open at once, and a client that opens more and more waits "
          "for no more than a few round trips") {
  established<pooled_connection_storage<1024, 4096>> pair; // small rings: each stream has one
  constexpr std::size_t many = 10'000;
  pair.h.most_at_once = 4096;         // a packet has ten of these streams
  (void)pair.h.events(pair.h.server); // of the pair's first stream
  std::size_t open = 0, rounds = 0;
  for (; open < many && rounds < 20; ++rounds) {
    open += open_all(pair.h.client, many - open);
    REQUIRE(pair.h.settle(time::milliseconds(300)));
  }
  CHECK_EQ(open, many);
  CHECK(rounds <= 9); // 100 first, and each round trip doubles them
  REQUIRE(pair.h.server.state() == conn_state::established);
  std::size_t readable = 0;
  std::array<std::byte, 8> into{};
  bool fin = false;
  for (const event& one : pair.h.events(pair.h.server))
    if (one.kind == event_kind::readable) {
      readable += pair.h.server.read(one.stream, into, fin).value_or(0);
      REQUIRE(pair.h.server.write(one.stream, pattern(3, 1), io::flush | io::end).has_value());
    }
  CHECK_EQ(readable, many);
  REQUIRE(pair.h.settle(time::milliseconds(900)));
  std::size_t answered = 0;
  for (const event& one : pair.h.events(pair.h.client))
    if (one.kind == event_kind::readable)
      answered += pair.h.client.read(one.stream, into, fin).value_or(0);
  CHECK_EQ(answered, 3 * many);
}

TEST_CASE("quic many streams: with max_streams_bidi a client has that many at once and no more") {
  lean_pair pair({}, [](lean_harness& h) {
    h.scfg->max_streams_bidi = 3;
    h.reconfigure_server();
  });
  pair.quiet(); // stream 0 is open
  CHECK_EQ(open_all(pair.h.client, 10), 2u);
  pair.quiet();
  CHECK_EQ(open_all(pair.h.client, 10), 0u);
  REQUIRE(pair.h.client.reset_stream(4, 1).has_value());
  pair.quiet();
  CHECK(was_reset(pair.h.server, 4));
  REQUIRE(pair.h.server.reset_stream(4, 1).has_value());
  pair.quiet();
  CHECK_EQ(open_all(pair.h.client, 10), 1u);
}

TEST_CASE("quic many streams: who asks for it is told of what arrived on a stream and of its end, "
          "and the stream stays until then") {
  for (const bool asked : {false, true}) {
    lean_pair pair;
    pair.quiet();
    (void)pair.h.events(pair.h.server);
    if (asked)
      pair.h.server.tell_acknowledged();
    const auto told = [&] {
      std::size_t count = 0;
      for (const event& one : pair.h.events(pair.h.server))
        count += one.kind == event_kind::acknowledged && one.stream == 0;
      return count;
    };
    REQUIRE(pair.h.server.write(0, pattern(100, 1), io::flush).has_value());
    CHECK_EQ(told(), 0u);
    pair.quiet();
    CHECK_EQ(told(), asked ? 1u : 0u);
    CHECK_EQ(told(), 0u);
    std::array<std::byte, 128> into{};
    bool fin = false;
    REQUIRE(pair.h.client.write(0, {}, io::flush | io::end).has_value());
    pair.quiet();
    (void)pair.h.server.read(0, into, fin);
    const std::uint64_t before = records();
    REQUIRE(pair.h.server.write(0, {}, io::flush | io::end).has_value());
    pair.quiet();
    CHECK_EQ(before - records(), asked ? 0u : 1u); // the server's record
    CHECK_EQ(told(), asked ? 1u : 0u);
    CHECK_EQ(before - records(), 1u);
  }
}

TEST_CASE("quic many streams: a client that opens and resets without end keeps a server at a "
          "hundred records, also when it acknowledges nothing") {
  for (const bool deaf : {false, true}) {
    lean_pair pair;
    pair.quiet();
    const std::uint64_t before = records();
    std::uint64_t most = 0;
    stream_id next = 4;
    std::size_t round = 0;
    if (deaf)
      pair.deafen_client();
    for (; round < 2000 && pair.h.server.state() == conn_state::established; ++round) {
      if (deaf) {
        pair.to_server(frames([&](writer& w) { write_reset_stream(w, next, 7, 0); }));
      } else {
        const auto id = pair.h.client.open_stream(stream_kind::bidi);
        REQUIRE(id.has_value());
        CHECK_EQ(*id, next);
        REQUIRE(pair.h.client.reset_stream(*id, 7).has_value());
        if (round % 50 == 49)
          pair.quiet();
        for (const event& one : pair.h.events(pair.h.client))
          if (one.kind == event_kind::stream_reset)
            CHECK(was_reset(pair.h.client, one.stream));
      }
      next += 4;
      // What a server's program does with one: it reads the reset, and answers it.
      for (const event& one : pair.h.events(pair.h.server))
        if (one.kind == event_kind::stream_reset) {
          CHECK(was_reset(pair.h.server, one.stream));
          (void)pair.h.server.reset_stream(one.stream, 7);
        }
      while (pair.h.flush()) {
      }
      most = std::max(most, records() - before);
    }
    if (deaf) { // it went past the credit, which did not grow
      CHECK(round <= 210);
      CHECK(pair.h.server.close_reason().code ==
            static_cast<std::uint64_t>(transport_error::stream_limit_error));
    } else {
      CHECK_EQ(round, 2000u);
      pair.quiet();
      for (const event& one : pair.h.events(pair.h.client))
        if (one.kind == event_kind::stream_reset)
          CHECK(was_reset(pair.h.client, one.stream));
      CHECK_EQ(records() - before, 0u);
    }
    CHECK(most <= 500);
  }
}

TEST_CASE("quic many streams: a client that only ever uses the highest stream it may open gets one "
          "more for each, and the ones that it passed over are there when it comes to them") {
  lean_pair pair;
  pair.quiet();
  (void)pair.h.events(pair.h.server);
  const std::uint64_t before = records();
  std::uint64_t opened_by_client = 0, used = 0;
  for (; used < 12; ++used) {
    stream_id highest = 0;
    while (const auto id = pair.h.client.open_stream(stream_kind::bidi)) {
      highest = *id;
      ++opened_by_client;
    }
    REQUIRE(pair.h.client.write(highest, pattern(1, 1), io::flush).has_value());
    pair.quiet();
  }
  CHECK_EQ(opened_by_client, 100u + used - 1);
  CHECK_EQ(opened(pair), used);
  CHECK(records() - before - opened_by_client <= 120); // small ones, for those unused
  // The first that it passed over, from its first byte to its end, and a repeat after that.
  REQUIRE(pair.h.client.write(4, pattern(9, 1), io::flush | io::end).has_value());
  pair.quiet();
  CHECK_EQ(opened(pair), 1u);
  CHECK_EQ(read_all(pair.h.server, 4), 9u);
  REQUIRE(pair.h.server.write(4, pattern(3, 1), io::flush | io::end).has_value());
  pair.quiet();
  CHECK_EQ(read_all(pair.h.client, 4), 3u);
  pair.quiet();
  pair.to_server(stream_frame(4, 0, 9, true));
  CHECK_EQ(opened(pair), 0u);
  CHECK_EQ(pair.h.server.state(), conn_state::established);
}

TEST_CASE("quic many streams: who still works for streams that were reset gets no more than the "
          "limit, or a hundred, and the client its place when that ends") {
  for (const std::uint64_t limit : {std::uint64_t{3}, no_stream_limit}) {
    lean_pair pair({}, [&](lean_harness& h) {
      h.scfg->max_streams_bidi = limit;
      h.reconfigure_server();
    });
    pair.quiet();
    const std::uint64_t before = records();
    connection& client = pair.h.client;
    connection& server = pair.h.server;
    std::vector<stream_id> worked;
    for (int round = 0; round < 300; ++round) {
      if (const auto id = client.open_stream(stream_kind::bidi))
        REQUIRE(client.reset_stream(*id, 7).has_value());
      pair.quiet();
      for (const event& one : pair.h.events(server))
        if (one.kind == event_kind::stream_reset) {
          server.works_for(one.stream, true);
          worked.push_back(one.stream);
          CHECK(was_reset(server, one.stream));
          REQUIRE(server.reset_stream(one.stream, 7).has_value());
        }
      pair.quiet();
      for (const event& one : pair.h.events(client))
        if (one.kind == event_kind::stream_reset)
          CHECK(was_reset(client, one.stream));
    }
    CHECK(worked.size() >= (limit == 3 ? 2u : 50u)); // the pair's first stream is open
    CHECK(worked.size() <= (limit == 3 ? 2u : 101u));
    for (const stream_id id : worked)
      server.works_for(id, false);
    pair.quiet();
    CHECK_EQ(records() - before, 0u);
    CHECK_EQ(open_all(client, 2), 2u);
  }
}

TEST_CASE("quic many streams: with a limit the streams that a client passed over count to it, and "
          "each finds its rings") {
  established<> pair({}, [](harness& h) {
    h.scfg->max_streams_bidi = 4;
    h.scfg->max_streams_uni = h.ccfg->max_streams_uni = 0;
    h.ccfg->max_streams_bidi = 15;
    h.reconfigure_server();
  });
  REQUIRE(pair.h.settle(time::milliseconds(300)));
  pair.to_server(stream_frame(12, 0, 1, false));
  // Ours may not take what the client still has a claim to: 16 rings, four of them the client's.
  int ours = 0;
  while (pair.h.server.open_stream(stream_kind::bidi))
    ++ours;
  CHECK_EQ(ours, 12);
  pair.to_server(stream_frame(4, 0, 1, false));
  pair.to_server(stream_frame(8, 0, 1, false));
  std::array<std::byte, 8> into{};
  bool fin = false;
  for (const stream_id id : {4, 8, 12})
    CHECK_EQ(pair.h.server.read(id, into, fin).value_or(0), 1u);
  CHECK_EQ(pair.h.server.state(), conn_state::established);
  pair.to_server(stream_frame(16, 0, 1, false));
  CHECK(pair.server_failed(transport_error::stream_limit_error));
}

TEST_CASE("quic many streams: who sends challenges, or changes between two addresses, and "
          "acknowledges nothing leaves no more records than the window has packets") {
  for (const bool moves : {false, true}) {
    lean_pair pair;
    pair.quiet();
    pair.h.client_addr[1] = addr(1, 50001); // another port of the same host
    pair.deafen_client();
    const std::uint64_t before = records();
    std::uint64_t sent = pair.h.server.statistics().bytes_sent;
    for (std::uint8_t round = 0, times = 0; times < 10; times += ++round == 200, round %= 200) {
      if (moves)
        pair.to_server(frames([&](writer& w) { w.u8(0x01); }), 0, round % 2); // PING
      else
        pair.to_server(frames([&](writer& w) {
          write_path_frame(w, frame_type::path_challenge, std::array<std::byte, 8>{});
        }));
      REQUIRE(pair.h.server.state() == conn_state::established);
      (void)pair.h.flush();
    }
    sent = pair.h.server.statistics().bytes_sent - sent;
    // A window of packets with 1,200 bytes each, or with three times what came from the address.
    CHECK(records() - before <= (moves ? 12'000u / 64 : 11u));
    CHECK(sent <= (moves ? 100'000u : 12'000u + 2000 * 22)); // and an ACK alone for each of theirs
  }
}

TEST_CASE("quic many streams: a STOP_SENDING or a repeated RESET_STREAM that nobody needs any more "
          "and that is lost does not keep the stream") {
  for (const bool stops : {false, true}) {
    lean_pair pair;
    pair.quiet();
    connection& server = pair.h.server;
    std::array<std::byte, 8> into{};
    bool fin = false;
    sniffer seen = sniff(pair, dir::to_client);
    seen.drop = [](const auto&) { return true; };
    const auto acknowledge = [&](std::uint64_t packet) {
      const std::uint64_t range[2] = {packet, packet};
      pair.to_server(frames([&](writer& w) { write_ack(w, 0, range); }));
    };
    pair.h.tap = std::ref(seen);
    const std::uint64_t before = records();
    if (stops) {
      REQUIRE(server.write(0, {}, io::flush | io::end).has_value());
      (void)pair.h.flush();
      acknowledge(seen.packets.back().pn);
      REQUIRE(server.stop_sending(0, 1).has_value());
      pair.to_server(stream_frame(0, 1, 0, true)); // its end, on the way already
      (void)server.read(0, into, fin);
      REQUIRE(fin);
    } else {
      pair.to_server(stream_frame(0, 1, 0, true));
      (void)server.read(0, into, fin);
      REQUIRE(fin);
      REQUIRE(server.reset_stream(0, 1).has_value());
      (void)pair.h.flush();
      const auto resets = seen.of(frame_type::reset_stream);
      REQUIRE(resets.size() == 1);
      pair.h.now = server.next_timeout();
      server.on_timeout(pair.h.now); // it may repeat it now
      acknowledge(resets[0].first);
    }
    (void)pair.h.flush();
    REQUIRE(pair.h.settle(time::seconds(3)));
    // Only what came last arrives: whatever went before is lost.
    acknowledge(seen.packets.back().pn);
    REQUIRE(pair.h.settle(time::seconds(3)));
    acknowledge(seen.packets.back().pn);
    CHECK_EQ(before - records(), 1u);
  }
}

TEST_CASE("quic many streams: a client at its limit whose streams were reset hears of more when it "
          "acknowledges that, with nothing else to send") {
  lean_pair pair;
  pair.quiet();
  connection& server = pair.h.server;
  sniffer seen = sniff(pair, dir::to_client);
  seen.drop = [](const auto&) { return true; };
  pair.h.tap = std::ref(seen);
  REQUIRE(server.reset_stream(0, 1).has_value());
  for (stream_id id = 4; id < 400; id += 4) {
    pair.to_server(stream_frame(id, 0, 1, false));
    REQUIRE(server.reset_stream(id, 1).has_value());
    (void)pair.h.flush();
  }
  pair.to_server(frames([&](writer& w) { write_streams_blocked(w, stream_kind::bidi, 100); }));
  (void)pair.h.flush();
  CHECK_EQ(seen.of(frame_type::max_streams_bidi).size(), 0u);
  const std::uint64_t range[2] = {seen.packets.back().pn, seen.packets.front().pn};
  pair.to_server(frames([&](writer& w) { write_ack(w, 0, range); }));
  (void)pair.h.flush();
  CHECK_EQ(seen.of(frame_type::max_streams_bidi).size(), 1u);
}
