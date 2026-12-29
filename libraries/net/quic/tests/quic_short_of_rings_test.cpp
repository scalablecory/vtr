// Packets that reach a connection for whose bytes there is no ring (connection_memory.hpp): the
// frame is skipped, the packet's other frames count, and all of them come again in another
// packet, which must change nothing twice.
#include <algorithm>
#include <array>
#include <cstdint>
#include <tuple>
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

using bytes = std::vector<std::byte>;

// What a packet did to the side that got it, as its program and its peer see it.
struct effect {
  std::vector<std::tuple<event_kind, stream_id, std::uint64_t>> events;
  // The frames that it sent, but for ACK, PADDING and PING.
  std::vector<std::tuple<frame_type, stream_id, std::uint64_t, std::uint64_t, std::uint64_t>> sent;
  bool acknowledged = false;
  std::size_t opens = 0, writes = 0; // streams it can open, and bytes it can write on stream 0
  conn_state state = conn_state::idle;

  friend bool operator==(const effect&, const effect&) = default;
};

// One side has 10 bytes on its way on stream 0. Then it gets the frames that `make` gives for
// the number of that packet, and behind them the first bytes of two new streams: once, or first
// without a ring for these and then again, under the next packet number.
effect effect_of(bool client, bytes (*make)(std::uint64_t), bool twice) {
  lean_pair both;
  both.quiet();
  connection& side = client ? both.h.client : both.h.server;
  lean& storage = client ? both.client() : both.server();
  const auto send = [&](const bytes& payload) {
    client ? both.to_client(payload) : both.to_server(payload);
  };
  sniffer from = sniff(both, client ? dir::to_server : dir::to_client);
  both.h.tap = [&](dir d, bytes& datagram) {
    if (d == from.way)
      (void)from(d, datagram);
    return false; // neither hears the other
  };
  (void)both.h.events(side);
  REQUIRE(side.write(0, pattern(10, 2), io::write_option::flush).has_value());
  both.h.flush();
  REQUIRE(!from.packets.empty());
  // Two streams: the frame may free the ring of stream 0, which serves the first of them.
  const stream_id opened = client ? 5 : 4;
  const bytes payload =
      join(make(from.packets.back().pn),
           join(stream_frame(opened, 0, 9, false), stream_frame(opened + 4, 0, 9, false)));
  from.packets.clear();
  effect out;
  std::array<std::size_t, 2> got{};
  // The program looks after each packet: what it was told already would be told again.
  const auto look = [&] {
    both.h.flush();
    (void)read_all(side, 0);
    got[0] += read_all(side, opened);
    got[1] += read_all(side, opened + 4);
    for (const event& one : both.h.events(side))
      if (one.kind != event_kind::readable)
        out.events.emplace_back(one.kind, one.stream, one.code);
  };
  if (twice) {
    auto held = lean::take_all(storage.rings);
    send(payload);
    look();
    CHECK_EQ(side.statistics().no_memory, 1u);
    held.clear();
  }
  send(payload);
  look();
  CHECK_EQ(got[0], 9u);
  CHECK_EQ(got[1], 9u);
  std::ranges::sort(out.events);
  for (const auto& packet : from.packets)
    for (const frame& f : packet.frames())
      if (f.type != frame_type::ack && f.type != frame_type::padding && f.type != frame_type::ping)
        out.sent.emplace_back(f.type, f.stream, f.offset + f.sequence, f.value, f.error_code);
  std::ranges::sort(out.sent);
  out.acknowledged = side.unacknowledged(0) == 0;
  out.state = side.state();
  while (out.opens < 100 && side.open_stream(stream_kind::uni).has_value())
    ++out.opens;
  const auto wrote = side.write(0, pattern(ring, 3), io::write_option::none);
  out.writes = wrote ? *wrote : 0;
  return out;
}

struct row {
  const char* name;
  bytes (*make)(std::uint64_t pn);
  bool answered = false; // each frame of this type asks for an answer, and each gets one
};

constexpr std::array<std::byte, reset_token_size> token{std::byte{9}};

bytes one_ack(std::uint64_t pn) {
  const std::uint64_t range[] = {pn, pn};
  return frames([&](writer& w) { write_ack(w, 0, range); });
}
bytes max_data(std::uint64_t) {
  return frames([](writer& w) { write_max_data(w, 1u << 24); });
}
bytes max_stream_data(std::uint64_t) {
  return frames([](writer& w) { write_max_stream_data(w, 0, 1u << 20); });
}
bytes max_streams(std::uint64_t) {
  return frames([](writer& w) { write_max_streams(w, stream_kind::uni, 9); });
}
bytes data_blocked(std::uint64_t) {
  return frames([](writer& w) { write_data_blocked(w, 100); });
}
bytes stream_data_blocked(std::uint64_t) {
  return frames([](writer& w) { write_stream_data_blocked(w, 0, 1); });
}
bytes streams_blocked(std::uint64_t) {
  return frames([](writer& w) { write_streams_blocked(w, stream_kind::bidi, 1); });
}
bytes reset_stream(std::uint64_t) {
  return frames([](writer& w) { write_reset_stream(w, 0, 7, 1); });
}
bytes stop_sending(std::uint64_t) {
  return frames([](writer& w) { write_stop_sending(w, 0, 7); });
}
bytes end_of_stream(std::uint64_t) { // without bytes: it needs no ring
  return stream_frame(0, 1, 0, true);
}
bytes new_connection_id(std::uint64_t) { // retires those before it
  return frames(
      [](writer& w) { write_new_connection_id(w, 20, 20, hex("c1c2c3c4c5c6c7c8"), token); });
}
bytes retire_connection_id(std::uint64_t) {
  return frames([](writer& w) { write_retire_connection_id(w, 1); });
}
bytes path_challenge(std::uint64_t) {
  constexpr std::array<std::byte, 8> data{std::byte{5}};
  return frames([&](writer& w) { write_path_frame(w, frame_type::path_challenge, data); });
}
bytes path_response(std::uint64_t) {
  constexpr std::array<std::byte, 8> data{std::byte{5}};
  return frames([&](writer& w) { write_path_frame(w, frame_type::path_response, data); });
}
bytes ping(std::uint64_t) { return hex("01"); }
bytes handshake_done(std::uint64_t) { return hex("1e"); }
bytes new_token(std::uint64_t) {
  return frames([](writer& w) { write_new_token(w, token); });
}

void check(const row& of, bool client) {
  const effect once = effect_of(client, of.make, false);
  effect twice = effect_of(client, of.make, true);
  if (of.answered) {
    CHECK_EQ(twice.sent.size(), once.sent.size() + 1);
    twice.sent.erase(std::unique(twice.sent.begin(), twice.sent.end()), twice.sent.end());
  }
  if (once != twice)
    std::printf("the frame that differs: %s to the %s (events %zu, %zu; sent %zu, %zu)\n", of.name,
                client ? "client" : "server", once.events.size(), twice.events.size(),
                once.sent.size(), twice.sent.size());
  CHECK(once.events == twice.events);
  CHECK(once.sent == twice.sent);
  CHECK_EQ(once.acknowledged, twice.acknowledged);
  CHECK_EQ(once.opens, twice.opens);
  CHECK_EQ(once.writes, twice.writes);
  CHECK(once.state == conn_state::established);
  CHECK(twice.state == conn_state::established);
}

constexpr row from_both[] = {
    {"ACK", one_ack},
    {"MAX_DATA", max_data},
    {"MAX_STREAM_DATA", max_stream_data},
    {"MAX_STREAMS", max_streams},
    {"DATA_BLOCKED", data_blocked, true},
    {"STREAM_DATA_BLOCKED", stream_data_blocked, true},
    {"STREAMS_BLOCKED", streams_blocked},
    {"RESET_STREAM", reset_stream},
    {"STOP_SENDING", stop_sending},
    {"STREAM, an end alone", end_of_stream},
    {"NEW_CONNECTION_ID", new_connection_id},
    {"RETIRE_CONNECTION_ID", retire_connection_id},
    {"PATH_CHALLENGE", path_challenge, true}, // a peer that asks again asks something else (13.3)
    {"PATH_RESPONSE", path_response},
    {"PING", ping},
};

} // namespace

TEST_CASE("quic short of rings: a frame without a ring is skipped, and the packet's others count") {
  lean_pair e;
  e.quiet();
  (void)e.h.events(e.h.server);
  sniffer down = sniff(e, dir::to_client);
  e.h.tap = [&](dir d, bytes& datagram) {
    (void)down(d, datagram);
    return false;
  };
  auto held = lean::take_all(e.server().rings);
  held.pop_back(); // one ring is left, and the packet needs two
  const auto payload = join(
      join(stream_frame(4, 0, 10, true), frames([](writer& w) { write_reset_stream(w, 0, 7, 1); })),
      stream_frame(8, 0, 20, true));
  const std::uint64_t first = e.pn;
  e.to_server(payload);
  e.h.settle(time::milliseconds(50));
  CHECK_EQ(e.h.server.statistics().no_memory, 1u);
  CHECK_EQ(read_all(e.h.server, 4), 10u);
  CHECK_EQ(read_all(e.h.server, 8), 0u);
  CHECK(was_reset(e.h.server, 0));
  held.clear();
  e.to_server(payload);
  e.h.settle(time::milliseconds(50));
  CHECK_EQ(read_all(e.h.server, 4), 0u); // not again
  CHECK_EQ(read_all(e.h.server, 8), 20u);
  CHECK_EQ(e.server_rings(), 0u);
  CHECK_EQ(opened(e), 2u);
  // The second packet was acknowledged, the first never.
  bool acknowledged_first = false, acknowledged_second = false;
  for (const auto& [number, f] : down.of(frame_type::ack))
    f.acks.for_each([&](std::uint64_t low, std::uint64_t high) {
      acknowledged_first |= low <= first && first <= high;
      acknowledged_second |= low <= first + 1 && first + 1 <= high;
      return true;
    });
  CHECK(!acknowledged_first);
  CHECK(acknowledged_second);
}

TEST_CASE("quic short of rings: what counted of a packet does nothing when it comes again") {
  for (const row& of : from_both) {
    check(of, false);
    check(of, true);
  }
  check({"HANDSHAKE_DONE", handshake_done}, true);
  check({"NEW_TOKEN", new_token}, true);
}

TEST_CASE("quic short of rings: a frame that breaks a rule ends the connection, ring or none") {
  struct {
    const char* name;
    bytes payload;
    transport_error error;
  } const table[] = {
      {"a stream past the limit", stream_frame(4 * 8, 0, 9, false),
       transport_error::stream_limit_error},
      {"a stream that is the server's to send on", stream_frame(3, 0, 9, false),
       transport_error::stream_state_error},
      {"past the stream's window", stream_frame(4, ring - 8, 9, false),
       transport_error::flow_control_error},
      {"past the connection's window", stream_frame(4, 6000, 9, false),
       transport_error::flow_control_error},
      {"an end before bytes that came", stream_frame(0, 1, 9, true),
       transport_error::final_size_error},
      {"CRYPTO data of a client", frames([](writer& w) { write_crypto(w, 0, hex("04000000")); }),
       transport_error{0x100 + 10}},
  };
  for (const auto& [name, payload, error] : table)
    for (const bool dry : {false, true}) {
      lean_pair e({}, [](lean_harness& h) {
        h.scfg->max_data = 6000;
        h.reconfigure_server();
      });
      e.quiet();
      e.deafen_client();
      e.to_server(stream_frame(0, 1, 20, false)); // which has a ring, and keeps it
      std::vector<lease> held;
      if (dry)
        held = lean::take_all(e.server().rings);
      e.to_server(payload);
      if (!e.server_failed(error))
        std::printf("not refused: %s, %s\n", name, dry ? "without a ring" : "with one");
      CHECK(e.server_failed(error));
    }
}

TEST_CASE("quic short of rings: a skipped frame counts neither for a window nor as an end") {
  lean_pair e({}, [](lean_harness& h) {
    h.scfg->max_data = 1500;
    h.reconfigure_server();
  });
  e.quiet();
  e.deafen_client();
  auto held = lean::take_all(e.server().rings);
  // Together more than the window, but none of it was kept.
  e.to_server(stream_frame(4, 0, 1000, true));
  e.to_server(stream_frame(8, 0, 1000, true));
  CHECK_EQ(e.h.server.statistics().no_memory, 2u);
  held.clear();
  e.to_server(stream_frame(4, 0, 1100, true)); // the end at another place: the first was not one
  CHECK(e.h.server.state() == conn_state::established);
  CHECK_EQ(read_all(e.h.server, 4), 1100u);
}

TEST_CASE("quic short of rings: bytes behind a gap leave the last ring to those that fill one") {
  lean_pair e;
  e.quiet();
  e.deafen_client();
  auto held = lean::take_all(e.server().rings);
  held.pop_back();
  e.to_server(stream_frame(4, 10, 10, false));
  CHECK_EQ(e.h.server.statistics().no_memory, 1u);
  e.to_server(stream_frame(4, 0, 10, false)); // in order: it takes it
  CHECK_EQ(e.h.server.statistics().no_memory, 1u);
  CHECK_EQ(read_all(e.h.server, 4), 10u);
  held.pop_back(); // two are free, so one may wait behind a gap
  e.to_server(stream_frame(8, 10, 10, false));
  CHECK_EQ(e.h.server.statistics().no_memory, 1u);
  e.to_server(stream_frame(12, 10, 10, false));
  CHECK_EQ(e.h.server.statistics().no_memory, 2u);
  e.to_server(stream_frame(8, 0, 10, false)); // the gap of one that has its ring needs none
  CHECK_EQ(read_all(e.h.server, 8), 20u);
  CHECK_EQ(e.server_rings(), held.size());
}

TEST_CASE("quic short of rings: a packet that lacked a ring counts, also when it ends the "
          "connection") {
  lean_pair e;
  e.quiet();
  e.deafen_client();
  const auto held = lean::take_all(e.server().rings);
  auto frames = stream_frame(4, 0, 10, false);
  frames.push_back(std::byte{0x3f}); // no frame has this type
  e.to_server(frames);
  CHECK_EQ(e.h.server.statistics().no_memory, 1u);
  CHECK(e.h.server.state() == conn_state::closing);
  CHECK_EQ(e.h.server.close_reason().code,
           static_cast<std::uint64_t>(transport_error::frame_encoding_error));
}

TEST_CASE("quic short of rings: a skipped frame's packet is authentic, so its key counts") {
  lean_pair e;
  e.quiet();
  e.deafen_client();
  packet_key now, next;
  REQUIRE(now.install(e.suite, e.h.ctls.secret(level::application, true)));
  REQUIRE(now.next(next));
  const bool phase = e.h.server.key_phase();
  const auto packet = [&] {
    return seal_packet(next, packet_type::one_rtt, e.server_cid, {}, e.pn++,
                       stream_frame(4, 0, 10, false), 0, !phase);
  };
  auto held = lean::take_all(e.server().rings);
  e.h.inject(dir::to_server, packet());
  CHECK_EQ(e.h.server.statistics().no_memory, 1u);
  CHECK_EQ(e.h.server.key_phase(), !phase);
  held.clear();
  e.h.inject(dir::to_server, packet());
  CHECK_EQ(e.h.server.key_phase(), !phase); // the same key, not a second update
  CHECK_EQ(e.h.server.statistics().key_updates, 1u);
  CHECK_EQ(read_all(e.h.server, 4), 10u);
}
