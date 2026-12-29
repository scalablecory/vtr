// A connection's memory on demand (connection_memory.hpp): when a ring, the handshake's
// buffer and the TLS session come and go, and what happens when a pool is dry. That such a
// connection answers its peer as one with fixed storage does is shown by the other suites,
// which run over it as well (quic_*_on_demand_test).
#include <algorithm>
#include <cstdint>
#include <optional>
#include <vector>
#include <vtr/quic/testing/harness.hpp>
#include <vtr/testing/testing.hpp>

#include "peer.hpp"

using namespace vtr;
using namespace vtr::quic;
using namespace vtr::quic::testing;
using namespace quic_test;

namespace {

constexpr std::size_t ring = 8192;
using lean = pooled_connection_storage<16, ring, 4096, 64>;
using lean_harness = basic_harness<lean>;

struct lean_pair : established<lean> {
  using established<lean>::established;

  lean& server() { return h.ss.front(); }
  lean& client() { return h.cs.front(); }
  // Rings that the server, or the client, holds now.
  std::size_t server_rings() { return server().rings.stats().live_bytes / ring; }
  std::size_t client_rings() { return client().rings.stats().live_bytes / ring; }
  void quiet() { REQUIRE(h.settle(time::milliseconds(300))); }
  // The client goes deaf: packets forged in its name are acknowledged to it otherwise.
  void deafen_client() {
    h.tap = [](dir d, std::vector<std::byte>&) { return d == dir::to_server; };
  }
};

// The client's receive rings, which are the server's credit, are larger than the server's
// send rings. A harness makes the client's storage first.
struct roomy_client : lean {
  connection_memory memory() noexcept {
    return is_client ? records.memory(wide, handshakes) : lean::memory();
  }
  static inline bool next_is_client = true;
  bool is_client = std::exchange(next_is_client, !next_is_client);
  pool wide{65536, left};
};

std::size_t opened(lean_pair& e) {
  std::size_t count = 0;
  for (const event& one : e.h.events(e.h.server))
    count += one.kind == event_kind::stream_opened;
  return count;
}

std::size_t read_all(connection& c, stream_id id) {
  std::array<std::byte, 2 * ring> into{};
  bool fin = false;
  const auto n = c.read(id, into, fin);
  return n ? *n : 0;
}

bool was_reset(connection& c, stream_id id) {
  std::array<std::byte, 8> into{};
  bool fin = false;
  const auto n = c.read(id, into, fin);
  return !n && n.error() == stream_error::reset;
}

std::vector<std::byte> join(std::vector<std::byte> first, const std::vector<std::byte>& second) {
  first.insert(first.end(), second.begin(), second.end());
  return first;
}

} // namespace

TEST_CASE("quic on demand: an idle connection holds no ring, no handshake memory, no session") {
  lean_pair e;
  e.quiet();
  CHECK_EQ(e.server_rings(), 0u);
  CHECK_EQ(e.client_rings(), 0u);
  CHECK(e.server().rings.stats().high_water_live > 0);
  CHECK_EQ(e.server().handshakes.stats().live_bytes, 0u);
  CHECK_EQ(e.client().handshakes.stats().live_bytes, 0u);
  CHECK(e.server().handshakes.stats().high_water_live > 0);
  CHECK_EQ(e.h.sessions_done, 1u);
}

TEST_CASE("quic on demand: a ring is held while bytes wait for their ACK or for the reader") {
  lean_pair e;
  e.quiet();
  REQUIRE(e.h.client.write(0, pattern(3000, 1), io::write_option::flush).has_value());
  CHECK_EQ(e.client_rings(), 1u);
  CHECK_EQ(e.server_rings(), 0u);
  e.quiet();
  CHECK_EQ(e.client_rings(), 0u); // acknowledged, the stream still open
  CHECK_EQ(e.server_rings(), 1u); // not read
  std::array<std::byte, 1000> some{};
  bool fin = false;
  REQUIRE(e.h.server.read(0, some, fin).has_value());
  CHECK_EQ(e.server_rings(), 1u);
  CHECK_EQ(read_all(e.h.server, 0), 2000u);
  CHECK_EQ(e.server_rings(), 0u);
}

TEST_CASE("quic on demand: a packet that lacks one of its rings changes nothing, and counts "
          "when it comes again") {
  lean_pair e;
  e.quiet();
  (void)e.h.events(e.h.server);
  e.deafen_client();
  auto held = e.server().take_all(e.server().rings);
  held.pop_back(); // one ring is left, and the packet needs two
  const auto received = e.h.server.statistics().packets_received;
  // The first bytes of two new streams, a reset of an old one, then the end of the third.
  const auto payload = join(
      join(stream_frame(4, 0, 10, true), frames([](writer& w) { write_reset_stream(w, 0, 7, 1); })),
      stream_frame(8, 0, 20, true));
  e.to_server(payload);
  CHECK_EQ(e.h.server.statistics().packets_received, received + 1);
  CHECK_EQ(e.h.server.statistics().no_memory, 1u);
  CHECK(e.h.events(e.h.server).empty());
  CHECK_EQ(read_all(e.h.server, 4), 0u);
  held.push_back(e.server().rings.try_acquire());
  CHECK(!held.back().empty()); // the first stream's went back
  held.clear();
  --e.pn; // the same packet number: it was not taken for received
  e.to_server(payload);
  CHECK_EQ(e.h.server.statistics().no_memory, 1u);
  CHECK_EQ(opened(e), 2u);
  CHECK_EQ(read_all(e.h.server, 4), 10u);
  CHECK_EQ(read_all(e.h.server, 8), 20u);
  CHECK(was_reset(e.h.server, 0));
  CHECK_EQ(e.server_rings(), 0u);
}

TEST_CASE("quic on demand: each new stream of a packet gets its own bytes, in any order") {
  lean_pair e;
  e.quiet();
  e.deafen_client();
  // Stream 12 first: opening it opens 4 and 8 before it, which have no bytes or theirs later.
  e.to_server(join(stream_frame(12, 0, 12, false), stream_frame(4, 0, 4, false)));
  CHECK_EQ(e.server_rings(), 2u);
  CHECK_EQ(read_all(e.h.server, 4), 4u);
  CHECK_EQ(read_all(e.h.server, 8), 0u);
  CHECK_EQ(read_all(e.h.server, 12), 12u);
  CHECK_EQ(e.server_rings(), 0u);
}

TEST_CASE("quic on demand: an ACK that ends a stream does not let the STREAM frame behind it past "
          "the limit that the client was told") {
  lean_pair e;
  e.quiet();
  REQUIRE(e.h.client.write(0, pattern(10, 1), io::write_option::flush_and_shutdown_write));
  e.quiet();
  CHECK_EQ(read_all(e.h.server, 0), 10u);
  sniffer down = sniff(e, dir::to_client);
  e.h.tap = [&](dir d, std::vector<std::byte>& bytes) {
    (void)down(d, bytes);
    return false; // the client hears nothing, and says nothing
  };
  REQUIRE(e.h.server.write(0, pattern(10, 2), io::write_option::flush_and_shutdown_write));
  e.h.flush();
  REQUIRE(!down.packets.empty());
  CHECK(!e.h.server.send_acknowledged(0));
  const std::uint64_t last[] = {down.packets.back().pn, down.packets.back().pn};
  const std::uint64_t limit = e.h.scfg->max_streams_bidi;
  e.to_server(join(frames([&](writer& w) { write_ack(w, 0, last); }),
                   stream_frame(4 * limit, 0, 20, false)));
  CHECK(e.h.server.send_acknowledged(0)); // the ACK counted, and the stream is over
  CHECK(e.server_failed(transport_error::stream_limit_error));
}

TEST_CASE("quic on demand: two CRYPTO frames of one packet are both read, and leave no ring") {
  lean_pair e;
  e.quiet();
  e.to_client(frames([](writer& w) { // two tickets, a frame each
    write_crypto(w, 0, hex("04000000"));
    write_crypto(w, 4, hex("04000000"));
  }));
  CHECK(e.h.client.state() == conn_state::established);
  CHECK_EQ(e.client_rings(), 0u);
  // Both were read: a third goes on behind them, and needs a ring no longer than its packet.
  e.to_client(frames([](writer& w) { write_crypto(w, 8, hex("04000000")); }));
  CHECK_EQ(e.client_rings(), 0u);
  // Behind a gap it stays, until the packet that fills the gap.
  e.to_client(frames([](writer& w) { write_crypto(w, 16, hex("04000000")); }));
  CHECK_EQ(e.client_rings(), 1u);
  e.to_client(frames([](writer& w) { write_crypto(w, 12, hex("04000000")); }));
  CHECK_EQ(e.client_rings(), 0u);
  CHECK(e.h.client.state() == conn_state::established);
}

TEST_CASE("quic on demand: a STREAM frame behind the RESET_STREAM of its stream leaves no ring") {
  lean_pair e;
  e.quiet();
  e.deafen_client();
  e.to_server(join(frames([](writer& w) { write_reset_stream(w, 0, 7, 20); }),
                   stream_frame(0, 1, 19, true)));
  CHECK_EQ(e.server_rings(), 0u); // also before the program reads that it was reset
  CHECK(was_reset(e.h.server, 0));
  CHECK(e.h.server.state() == conn_state::established);
}

TEST_CASE("quic on demand: a packet that breaks a rule leaves no ring for the frames behind it") {
  lean_pair e;
  e.quiet();
  e.deafen_client();
  // A reset of a stream on which only the server sends, then the first bytes of a new one.
  e.to_server(join(frames([](writer& w) { write_reset_stream(w, 3, 7, 0); }),
                   stream_frame(4, 0, 10, false)));
  CHECK(e.server_failed(transport_error::stream_state_error));
  CHECK_EQ(e.server_rings(), 0u); // at once, not when the closing period is over
}

TEST_CASE("quic on demand: bytes without a ring to lie in end the connection, not the program") {
  // No packet is known that comes so far: take_rings_for finds each ring before the first frame
  // counts. So the ring is taken away here, from a connection that does not look for one.
  established<> e;
  for (auto& slot : e.h.ss.front().streams)
    slot.rx.mem = nullptr;
  e.to_server(stream_frame(0, 1, 10, false));
  CHECK(e.server_failed(transport_error::internal_error));
}

TEST_CASE("quic on demand: a refused packet does not count as the peer's key update") {
  lean_pair e;
  e.quiet();
  e.deafen_client();
  packet_key now, next;
  REQUIRE(now.install(e.suite, e.h.ctls.secret(level::application, true)));
  REQUIRE(now.next(next));
  const bool phase = e.h.server.key_phase();
  const auto packet = seal_packet(next, packet_type::one_rtt, e.server_cid, {}, e.pn,
                                  stream_frame(4, 0, 10, false), 0, !phase);
  auto held = e.server().take_all(e.server().rings);
  e.h.inject(dir::to_server, packet);
  CHECK_EQ(e.h.server.statistics().no_memory, 1u);
  CHECK_EQ(e.h.server.key_phase(), phase);
  held.clear();
  e.h.inject(dir::to_server, packet);
  CHECK_EQ(e.h.server.key_phase(), !phase);
  CHECK_EQ(read_all(e.h.server, 4), 10u);
}

TEST_CASE("quic on demand: bytes that were read already need no ring") {
  lean_pair e;
  e.quiet();
  e.deafen_client();
  const auto held = e.server().take_all(e.server().rings);
  e.to_server(stream_frame(0, 0, 1, false)); // the byte that the pair exchanged
  CHECK_EQ(e.h.server.statistics().no_memory, 0u);
  // Half of a stream already read, the rest new: that does.
  e.to_server(stream_frame(0, 0, 2, false));
  CHECK_EQ(e.h.server.statistics().no_memory, 1u);
}

TEST_CASE("quic on demand: a connection that gets no ring for ring_timeout is closed") {
  lean_pair e;
  e.quiet();
  // It holds a ring itself, with bytes that its reader leaves.
  REQUIRE(e.h.client.write(0, pattern(100, 1), io::write_option::flush).has_value());
  e.quiet();
  REQUIRE(e.server_rings() == 1);
  const auto held = e.server().take_all(e.server().rings);
  const auto id = e.h.client.open_stream(stream_kind::bidi);
  REQUIRE(id.has_value());
  REQUIRE(e.h.client.write(*id, pattern(100, 2), io::write_option::flush).has_value());
  const instant began = e.h.now;
  REQUIRE(e.h.run_until([&] { return e.h.server.state() != conn_state::established; },
                        time::seconds(60)));
  CHECK(e.server_failed(transport_error::internal_error));
  CHECK(e.h.now - began >= time::seconds(10));
  CHECK(e.h.now - began < time::seconds(25)); // before the idle timeout
  CHECK(e.client_told(transport_error::internal_error));
  REQUIRE(e.h.run_until([&] { return e.h.server.state() == conn_state::closed; }));
  CHECK_EQ(e.server_rings(), held.size()); // its own went back
}

TEST_CASE("quic on demand: a refusal long after the last one, or after a success, begins anew") {
  lean_pair e;
  e.quiet();
  e.deafen_client();
  const auto refuse = [&](stream_id id) {
    const auto held = e.server().take_all(e.server().rings);
    e.to_server(stream_frame(id, 0, 1, false));
    return e.h.server.state() == conn_state::established;
  };
  CHECK(refuse(4));
  e.h.now = e.h.now + time::seconds(10); // a pause as long as the timeout
  CHECK(refuse(4));
  e.h.now = e.h.now + time::seconds(6);
  CHECK(refuse(4));
  e.to_server(stream_frame(8, 0, 1, false)); // there is one now
  e.h.now = e.h.now + time::seconds(6);
  CHECK(refuse(12)); // 12 s after the first of the row, had it gone on
  e.h.now = e.h.now + time::seconds(6);
  CHECK(refuse(12));
  e.h.now = e.h.now + time::seconds(4);
  CHECK(!refuse(12));
  CHECK_EQ(e.h.server.statistics().no_memory, 6u);
}

TEST_CASE("quic on demand: a write without a ring takes nothing and says no_memory") {
  lean_pair e;
  e.quiet();
  auto held = e.server().take_all(e.server().rings);
  const auto refused = e.h.server.write(0, hex("0102"), io::write_option::flush_and_shutdown_write);
  REQUIRE(!refused);
  CHECK(refused.error() == stream_error::no_memory);
  CHECK_EQ(e.h.server.statistics().no_memory, 1u);
  held.clear();
  const auto taken = e.h.server.write(0, hex("0102"), io::write_option::flush_and_shutdown_write);
  REQUIRE(taken.has_value());
  CHECK_EQ(*taken, 2u);
  e.quiet();
  CHECK_EQ(read_all(e.h.client, 0), 2u);
  // An end without bytes needs none.
  held = e.client().take_all(e.client().rings);
  CHECK(e.h.client.write(0, {}, io::write_option::flush_and_shutdown_write).has_value());
}

TEST_CASE("quic on demand: a client is refused when there is no memory for its handshake") {
  lean_harness h;
  const auto held = h.ss.front().left.left();
  void* const all = h.ss.front().left.allocate(held);
  REQUIRE(all != nullptr);
  REQUIRE(h.start());
  REQUIRE(h.run_until([&] { return h.client.state() == conn_state::closed; }));
  CHECK_EQ(h.client.close_reason().code,
           static_cast<std::uint64_t>(transport_error::connection_refused));
  CHECK_EQ(h.sessions_done, 1u); // it was made for nothing
  h.ss.front().left.deallocate(all, held);
  // And our own client does not start.
  lean_harness other;
  const auto rest = other.cs.front().left.left();
  void* const its = other.cs.front().left.allocate(rest);
  CHECK(!other.start());
  other.cs.front().left.deallocate(its, rest);
}

TEST_CASE("quic on demand: a ticket that is lost is sent again after the handshake's memory "
          "and the session are gone") {
  struct trial {
    std::size_t ticket, lost; // the server's first datagrams with 1-RTT packets
  };
  // Whole twice; and the first half of a long one, whose second half is acknowledged.
  for (const trial t : {trial{300, 2}, trial{2000, 1}}) {
    lean_harness h({.server_tls = {.side = role::server, .seed = 2, .ticket = t.ticket}});
    std::size_t lost = 0;
    h.tap = [&](dir d, std::vector<std::byte>& b) {
      if (d == dir::to_server || is_long_header(b[0]) || lost == t.lost)
        return true;
      ++lost;
      return false;
    };
    REQUIRE(h.start());
    REQUIRE(h.run_until([&] { return h.server.handshake_confirmed(); }));
    h.flush();
    CHECK_EQ(h.sessions_done, 1u);
    CHECK_EQ(h.ss.front().handshakes.stats().live_bytes, 0u);
    CHECK_EQ(h.ss.front().rings.stats().live_bytes, ring); // the ticket's
    CHECK_EQ(h.ctls.provided(level::application), 0u);
    REQUIRE(h.run_until([&] { return h.ctls.provided(level::application) == t.ticket + 4; }));
    CHECK_EQ(lost, t.lost);
    REQUIRE(h.settle(time::seconds(1)));
    CHECK_EQ(h.ss.front().rings.stats().live_bytes, 0u); // acknowledged
    CHECK_EQ(h.cs.front().rings.stats().live_bytes, 0u); // read by the client's TLS
    CHECK_EQ(h.cs.front().handshakes.stats().live_bytes, 0u);
  }
}

TEST_CASE("quic on demand: a handshake whose ticket finds no ring fails") {
  lean_harness h({.server_tls = {.side = role::server, .seed = 2, .ticket = 300}});
  REQUIRE(h.start());
  REQUIRE(h.run_until([&] { return h.server.state() == conn_state::handshaking; }));
  const auto held = h.ss.front().take_all(h.ss.front().rings);
  REQUIRE(h.run_until([&] { return h.server.state() == conn_state::closing; }));
  CHECK_EQ(h.server.statistics().no_memory, 1u);
  CHECK_EQ(h.server.close_reason().code,
           static_cast<std::uint64_t>(crypto_alert(alert_internal_error)));
}

TEST_CASE("quic on demand: a Handshake packet that comes late is dropped") {
  lean_pair e; // its log has the client's
  std::vector<std::byte> late;
  for (const auto& [way, bytes] : e.h.log)
    if (way == dir::to_server && carries(bytes, packet_type::handshake))
      late = bytes;
  REQUIRE(!late.empty());
  const auto before = e.h.server.statistics().no_keys;
  e.h.inject(dir::to_server, late);
  CHECK(e.h.server.statistics().no_keys > before);
  CHECK(e.h.server.state() == conn_state::established);
}

TEST_CASE("quic on demand: CRYPTO from a client after its handshake is unexpected_message") {
  lean_pair e;
  e.to_server(frames([](writer& w) { write_crypto(w, 0, hex("18000001")); }));
  CHECK(e.server_failed(crypto_alert(alert_unexpected_message)));
  // A client keeps its session, which is asked.
  lean_pair other;
  const auto before = other.h.ctls.provided(level::application);
  other.to_client(frames([](writer& w) { write_crypto(w, 0, hex("04000000")); }));
  CHECK_EQ(other.h.ctls.provided(level::application), before + 4);
  CHECK(other.h.client.state() == conn_state::established);
  CHECK_EQ(other.client_rings(), 0u);
}

TEST_CASE("quic on demand: the key before an update opens late packets for three PTOs") {
  for (const bool dry : {false, true}) {
    lean_pair e;
    e.quiet();
    e.deafen_client();
    packet_key old, next;
    REQUIRE(old.install(e.suite, e.h.ctls.secret(level::application, true)));
    REQUIRE(old.next(next));
    const bool phase = e.h.client.key_phase();
    std::vector<lease> held;
    if (dry)
      held = e.server().take_all(e.server().rings);
    const std::size_t others = e.server_rings();
    const auto ping = hex("01");
    const std::uint64_t first = e.pn;
    e.h.inject(dir::to_server, seal_packet(next, packet_type::one_rtt, e.server_cid, {}, first + 2,
                                           ping, 0, !phase));
    REQUIRE(e.h.server.key_phase() == !phase);
    CHECK_EQ(e.server_rings(), others + (dry ? 0 : 1));
    const auto received = e.h.server.statistics().packets_received;
    e.h.inject(dir::to_server,
               seal_packet(old, packet_type::one_rtt, e.server_cid, {}, first, ping, 0, phase));
    // Without the memory for it, a late packet is lost, and that is all.
    CHECK_EQ(e.h.server.statistics().packets_received, received + (dry ? 0 : 1));
    REQUIRE(e.h.settle(time::seconds(2)));
    CHECK_EQ(e.server_rings(), others);
    e.h.inject(dir::to_server,
               seal_packet(old, packet_type::one_rtt, e.server_cid, {}, first + 1, ping, 0, phase));
    CHECK_EQ(e.h.server.statistics().packets_received, received + (dry ? 0 : 1));
    CHECK(e.h.server.state() == conn_state::established);
  }
}

TEST_CASE("quic on demand: a long answer goes on in a larger ring, which goes back when all "
          "of it is acknowledged") {
  constexpr std::uint32_t large = 32768;
  paged_buffer_pool<> rings(large); // outlives the harness
  basic_harness<roomy_client> h;
  h.scfg->send_rings = &rings;
  h.reconfigure_server();
  REQUIRE(h.handshake());
  const auto id = h.server.open_stream(stream_kind::bidi);
  REQUIRE(id.has_value());
  const auto all = pattern(200'000, 5);
  std::vector<std::byte> got;
  std::size_t written = 0;
  REQUIRE(h.run_until([&] {
    if (written < all.size()) // the stream stays open behind it
      written +=
          h.server.write(*id, std::span(all).subspan(written), io::write_option::flush).value_or(0);
    std::array<std::byte, 4096> into{};
    bool fin = false;
    while (const auto n = h.client.read(*id, into, fin).value_or(0))
      got.insert(got.end(), into.begin(), into.begin() + static_cast<std::ptrdiff_t>(n));
    (void)h.events(h.server); // that there is room again
    return got.size() == all.size();
  }));
  CHECK(got == all);
  CHECK_EQ(rings.stats().high_water_live, std::size_t{large});
  REQUIRE(h.settle(time::milliseconds(300)));
  CHECK_EQ(rings.stats().live_bytes, 0u);
  CHECK_EQ(h.server.writable(*id), ring); // the usual one is the next
  REQUIRE(h.server.write(*id, pattern(10, 6), io::write_option::flush).has_value());
  CHECK_EQ(rings.stats().live_bytes, 0u);
  CHECK_EQ(h.ss.front().rings.stats().live_bytes, ring);
}

TEST_CASE("quic on demand: a stream that is reset gives its rings back at once") {
  lean_pair e;
  e.quiet();
  REQUIRE(e.h.client.write(0, pattern(100, 1), io::write_option::flush).has_value());
  REQUIRE(e.h.server.write(0, pattern(100, 2), io::write_option::flush).has_value());
  e.quiet();
  REQUIRE(e.server_rings() == 1); // what the client wrote
  REQUIRE(e.h.server.write(0, pattern(100, 3), io::write_option::flush).has_value());
  REQUIRE(e.server_rings() == 2);
  REQUIRE(e.h.server.reset_stream(0, 5).has_value());
  CHECK_EQ(e.server_rings(), 1u);
  REQUIRE(e.h.client.reset_stream(0, 6).has_value());
  e.quiet();
  CHECK_EQ(e.server_rings(), 0u);
}

TEST_CASE("quic on demand: a closed connection holds nothing") {
  // By its peer, by itself, and by silence; with bytes to read and bytes not acknowledged.
  for (const int way : {0, 1, 2}) {
    lean_pair e;
    e.quiet();
    REQUIRE(e.h.client.write(0, pattern(100, 1), io::write_option::flush).has_value());
    e.quiet();
    e.h.tap = [&](dir d, std::vector<std::byte>&) { return d == dir::to_server && way == 0; };
    REQUIRE(e.h.server.write(0, pattern(100, 2), io::write_option::flush).has_value());
    REQUIRE(e.server_rings() == 2);
    if (way == 0)
      e.h.client.close(0, {});
    if (way == 1)
      e.h.server.close(0, {});
    REQUIRE(e.h.run_until([&] { return e.h.server.state() == conn_state::closed; }));
    CHECK_EQ(e.server_rings(), 0u);
    CHECK_EQ(read_all(e.h.server, 0), 0u);
  }
}

TEST_CASE("quic on demand: a handshake that never ends gives its memory and session back") {
  lean_harness h;
  h.tap = [](dir d, std::vector<std::byte>&) { return d == dir::to_server; };
  REQUIRE(h.start());
  REQUIRE(h.run_until([&] { return h.server.state() == conn_state::handshaking; }));
  CHECK_EQ(h.sessions_done, 0u);
  CHECK(h.ss.front().handshakes.stats().live_bytes > 0);
  REQUIRE(h.run_until([&] { return h.server.state() == conn_state::closed; }));
  CHECK_EQ(h.sessions_done, 1u);
  CHECK_EQ(h.ss.front().handshakes.stats().live_bytes, 0u);
  // An endpoint that ends first says so too.
  lean_harness other;
  other.tap = h.tap;
  REQUIRE(other.start());
  REQUIRE(other.run_until([&] { return other.server.state() == conn_state::handshaking; }));
  other.ep.reset();
  CHECK_EQ(other.sessions_done, 1u);
}
