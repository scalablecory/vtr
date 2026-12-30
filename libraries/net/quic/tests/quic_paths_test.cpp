// Paths (RFC 9000 8.2, 9): the size of path validation's datagrams, what moves the
// connection and what does not, the state a new host starts again, the previous path's
// validation after a peer moves, and the end of a connection with no path left.
#include <utility>
#include <vtr/quic/testing/harness.hpp>
#include <vtr/testing/testing.hpp>

#include "peer.hpp"

using namespace vtr;
using namespace vtr::quic;
using namespace vtr::quic::testing;
using namespace quic_test;

namespace {

// One datagram each way, as the tap saw it, with what its 1-RTT packets carried.
struct seen {
  dir way;
  std::size_t size;
  instant at;
  path_address to; // to_client: where the server sent it
  std::uint8_t local;
  bool challenge = false, response = false, probing_only = true;
  std::array<std::byte, 8> data{}; // the challenge's
};

// Opens both directions' 1-RTT packets and records each datagram; `dark` loses those to
// one address of the client's.
struct path_log {
  sniffer up, down;
  std::vector<seen> all;
  std::optional<path_address> dark;

  template <class E>
  explicit path_log(E& e) : up(sniff(e, dir::to_server)), down(sniff(e, dir::to_client)) {
    e.h.tap = [this, &e](dir d, std::vector<std::byte>& b) {
      auto& s = d == dir::to_server ? up : down;
      const std::size_t before = s.packets.size();
      (void)s(d, b);
      seen x{d, b.size(), e.h.now, e.h.tap_to, e.h.tap_local};
      for (std::size_t i = before; i < s.packets.size(); ++i)
        for (const auto& f : s.packets[i].frames()) {
          x.challenge |= f.type == frame_type::path_challenge;
          if (f.type == frame_type::path_challenge)
            x.data = f.path_data;
          x.response |= f.type == frame_type::path_response;
          x.probing_only &= is_probing(f.type);
        }
      all.push_back(x);
      return !(d == dir::to_client && dark && e.h.tap_to == *dark);
    };
  }
  path_log(const path_log&) = delete;
  path_log& operator=(const path_log&) = delete;
};

bool moved_to(const harness& h, const path_address& a) { return h.server.peer_address() == a; }

// So much time goes by, and what is due in it happens.
void pause(harness& h, duration length) {
  const instant end = h.now + length;
  REQUIRE(h.settle(length));
  h.now = end;
}

// The client sends a byte from `other`, then one from its own address, which the server
// follows each time.
void there_and_back(harness& h, const path_address& other) {
  const path_address own = h.client_addr[0];
  for (const auto& a : {other, own}) {
    h.client_addr[0] = a;
    REQUIRE(h.client.write(0, hex("05"), io::write_option::flush).has_value());
    REQUIRE(h.run_until([&] { return moved_to(h, a); }, time::seconds(1)));
  }
}

// Takes the 1-RTT packet, which is the last one, out of a datagram.
void cut_one_rtt(std::vector<std::byte>& datagram) {
  std::size_t at = 0;
  while (at < datagram.size()) {
    header head;
    if (!is_long_header(datagram[at])) {
      datagram.resize(at);
    } else {
      REQUIRE(parse_header(std::span(datagram).subspan(at), 8, head) == header_status::ok);
      at += head.length;
    }
  }
}

// The client's next 1-RTT datagram (one byte on stream 0; `sender` the server: its ACK of
// such a byte), taken off the wire.
template <class E>
std::vector<std::byte> next_packet(E& e, role sender = role::client) {
  std::vector<std::byte> copy;
  auto inner = e.h.tap;
  e.h.tap = [&](dir d, std::vector<std::byte>& b) {
    if (d == dir::to_server && copy.empty() && !b.empty() && !is_long_header(b[0])) {
      copy = b;
      return false;
    }
    return inner(d, b);
  };
  auto& writer = sender == role::client ? e.h.client : e.h.server;
  REQUIRE(writer.write(0, hex("05"), io::write_option::flush).has_value());
  REQUIRE(e.h.run_until([&] { return !copy.empty(); }, time::seconds(1)));
  e.h.tap = inner;
  return copy;
}

// The server gets `packet` from `source`, which need not be the client's.
void inject_from(harness& h, const path_address& source, std::span<const std::byte> packet) {
  const auto own = std::exchange(h.client_addr[0], source);
  h.inject(dir::to_server, packet);
  h.client_addr[0] = own;
}

// A client moves to a new port (`old_is_dead`: nobody hears the old one from then on). Its last
// packet before a pause, an ACK, also comes from the old port, and first; then the server
// sends. The client has nothing in flight, so it brings the server back by an answer alone.
void reads_after_a_copy(bool old_is_dead) {
  established<> e;
  auto& h = e.h;
  path_log log(e);
  const auto old = h.client_addr[0], now_at = addr(1, 50777);
  h.client_addr[0] = now_at;
  if (old_is_dead)
    log.dark = old;
  REQUIRE(h.client.write(0, hex("05"), io::write_option::flush).has_value());
  REQUIRE(h.run_until([&] { return moved_to(h, now_at); }, time::seconds(1)));
  const auto proven = h.server.statistics().paths_validated;
  REQUIRE(h.run_until([&] { return h.server.statistics().paths_validated > proven; },
                      time::milliseconds(200)));
  const auto copy = next_packet(e, role::server);
  log.dark = old;
  h.client_addr[0] = old;
  h.inject(dir::to_server, copy);
  h.client_addr[0] = now_at;
  h.inject(dir::to_server, copy);
  REQUIRE(moved_to(h, old));
  CHECK(h.run_until([&] { return moved_to(h, now_at); }, time::milliseconds(200)));
  transfer down{h.server, h.client, 0, pattern(30'000, 5)};
  CHECK(h.run_until([&] { return down.pump() || down.got.size() >= 30'000; }, time::seconds(2)));
}

} // namespace

TEST_CASE("quic paths: datagrams with PATH_CHALLENGE or PATH_RESPONSE are at least 1200 "
          "bytes (8.2.1, 8.2.2)") {
  established<> e;
  path_log log(e);
  REQUIRE(e.h.client.migrate(1));
  REQUIRE(e.h.run_until([&] { return e.h.client.local_path() == 1; }, time::seconds(10)));
  REQUIRE(e.h.settle(time::milliseconds(200)));
  std::size_t challenges = 0, responses = 0;
  for (const auto& x : log.all) {
    if (!x.challenge && !x.response)
      continue;
    challenges += x.challenge;
    responses += x.response;
    CHECK(x.size >= 1200u);
  }
  CHECK(challenges >= 2u); // the client's of its new path, the server's of the new address
  CHECK(responses >= 2u);
}

TEST_CASE("quic paths: a PATH_CHALLENGE to an unvalidated address stays within 3x what came "
          "from it (8.2.1)") {
  established<> e;
  path_log log(e);
  const auto rebound = addr(9, 40000);
  e.h.client_addr[0] = rebound; // a NAT rebinding
  REQUIRE(e.h.client.write(0, hex("05"), io::write_option::flush).has_value());
  REQUIRE(e.h.run_until([&] { return moved_to(e.h, rebound); }, time::seconds(2)));
  REQUIRE(e.h.settle(time::milliseconds(5)));
  // The client's datagram from there is small: the server's challenge there cannot be
  // padded to 1200 bytes, only to what three times it allows.
  std::size_t from_there = 0, to_there = 0;
  bool small_challenge = false;
  for (const auto& x : log.all) {
    if (x.way == dir::to_server) {
      from_there += x.size;
      continue;
    }
    if (!(x.to == rebound))
      continue;
    to_there += x.size;
    small_challenge |= x.challenge && x.size < 1200;
    CHECK(to_there <= 3 * from_there);
  }
  REQUIRE(from_there > 0u);
  CHECK(from_there * 3 < 1200u);
  CHECK(small_challenge);
  CHECK(to_there > 0u);
}

TEST_CASE("quic paths: a server following a client to a new host starts congestion control "
          "and the RTT estimate again (9.4)") {
  for (const bool new_host : {true, false}) {
    established<> e;
    // Grow the server's window and take RTT samples.
    const auto id = *e.h.server.open_stream(stream_kind::uni);
    transfer down{e.h.server, e.h.client, id, pattern(30'000)};
    REQUIRE(e.h.run_until([&] { return down.pump(); }, time::seconds(5)));
    REQUIRE(e.h.settle(time::milliseconds(100)));
    // RFC 9002 7.2: min(10 max_datagram_size, max(14720, 2 max_datagram_size)).
    const std::uint64_t initial_window = 10 * 1200;
    REQUIRE(e.h.server.congestion().window() > initial_window);
    REQUIRE(e.h.server.rtt().has_sample());
    const auto window = e.h.server.congestion().window();
    const auto moved = new_host ? addr(9, 40000) : addr(1, 40000); // the old host is 10.0.0.1
    e.h.client_addr[0] = moved;
    REQUIRE(e.h.client.write(0, hex("05"), io::write_option::flush).has_value());
    REQUIRE(e.h.run_until([&] { return moved_to(e.h, moved); }, time::seconds(2)));
    if (new_host) {
      CHECK_EQ(e.h.server.congestion().window(), initial_window);
      CHECK(!e.h.server.rtt().has_sample());
      CHECK(e.h.server.rtt().smoothed() == initial_rtt);
    } else {
      CHECK_EQ(e.h.server.congestion().window(), window);
      CHECK(e.h.server.rtt().has_sample());
    }
  }
}

TEST_CASE("quic paths: neither side migrates before the handshake is confirmed (9)") {
  harness h;
  bool hold = true;
  // The client's Handshake packets (its Finished) are lost while `hold`.
  h.tap = [&](dir d, std::vector<std::byte>& b) {
    header hd;
    return !(hold && d == dir::to_server && parse_header(b, 8, hd) == header_status::ok &&
             hd.type == packet_type::handshake);
  };
  REQUIRE(h.start());
  REQUIRE(
      h.run_until([&] { return h.client.state() == conn_state::established; }, time::seconds(2)));
  REQUIRE(!h.client.handshake_confirmed());
  CHECK(!h.client.migrate(1));
  // The client's Finished comes from a new address: the server does not follow.
  const auto old = h.client_addr[0];
  h.client_addr[0] = addr(9, 40000);
  hold = false;
  REQUIRE(
      h.run_until([&] { return h.server.statistics().migration_refused > 0; }, time::seconds(5)));
  CHECK(h.server.peer_address() == old);
  CHECK(!h.server.handshake_confirmed());
  // Back at its address, the Finished goes again and the handshake completes.
  h.client_addr[0] = old;
  REQUIRE(h.run_until([&] { return h.client.handshake_confirmed(); }, time::seconds(10)));
  CHECK(h.server.peer_address() == old);
  CHECK_EQ(h.server.statistics().migrations, 0u);
}

TEST_CASE("quic paths: only a non-probing packet moves the server, and only the highest "
          "numbered (9.1, 9.3)") {
  established<> e;
  const auto old = e.h.client_addr[0];
  const auto other = e.h.client_addr[1];
  const std::array<std::byte, 8> data{std::byte{1}, std::byte{2}};
  const auto probe = frames([&](writer& w) {
    write_path_frame(w, frame_type::path_challenge, data);
    for (int i = 0; i < 1200; ++i)
      w.u8(0);
  });
  const auto ping = hex("01");
  // Probing frames alone from a new address: answered there, but no move.
  e.to_server(probe, 0, 1);
  CHECK(e.h.server.peer_address() == old);
  CHECK_EQ(e.h.server.statistics().migrations, 0u);
  // A non-probing packet from there moves it.
  const std::uint64_t first = e.pn;
  e.pn = first + 2;
  e.to_server(ping, 0, 1);
  CHECK(e.h.server.peer_address() == other);
  CHECK_EQ(e.h.server.statistics().migrations, 1u);
  // A reordered older one from the old address does not move it back.
  e.pn = first + 1;
  e.to_server(ping, 0, 0);
  CHECK(e.h.server.peer_address() == other);
  CHECK_EQ(e.h.server.statistics().migrations, 1u);
  // A newer one does.
  e.pn = first + 3;
  e.to_server(ping, 0, 0);
  CHECK(e.h.server.peer_address() == old);
  CHECK_EQ(e.h.server.statistics().migrations, 2u);
}

TEST_CASE("quic paths: after an apparent migration the server validates the previous path, "
          "whose answer moves it back (9.3.3)") {
  established<> pair;
  const auto real = pair.h.client_addr[0];
  const auto attacker = pair.h.client_addr[1]; // the real client never sends from here
  path_log log(pair);
  log.dark = attacker; // the attacker cannot answer what the server sends it
  // An off-path attacker forwards a copy of the client's next packet, which arrives
  // first; the original is then a duplicate.
  const auto copy = next_packet(pair);
  auto& h = pair.h;
  h.inject(dir::to_server, copy, 1);
  h.inject(dir::to_server, copy, 0);
  REQUIRE(h.server.peer_address() == attacker);
  const instant moved = h.now;
  REQUIRE(h.run_until([&] { return moved_to(h, real); }, time::seconds(5)));
  // Back long before the attacker's path could fail validation (8.2.4: three PTOs at
  // least): the real client answered a PATH_CHALLENGE on its own path.
  CHECK(h.now - moved < time::milliseconds(200));
  bool challenged_real = false, answered = false;
  for (const auto& x : log.all) {
    challenged_real |= x.way == dir::to_client && x.challenge && x.to == real;
    // 9.3.3: the answer on the active path carries a non-probing frame.
    answered |= x.way == dir::to_server && x.response && !x.probing_only;
  }
  CHECK(challenged_real);
  CHECK(answered);
  CHECK(h.server.state() == conn_state::established);
  CHECK_EQ(h.server.statistics().migrations, 2u);
}

TEST_CASE("quic paths: a duplicate from the peer's own address moves nothing and challenges "
          "nothing") {
  established<> pair;
  const auto real = pair.h.client_addr[0];
  path_log log(pair);
  const auto copy = next_packet(pair);
  pair.h.inject(dir::to_server, copy, 0);
  pair.h.inject(dir::to_server, copy, 0);
  REQUIRE(pair.h.settle(time::seconds(2)));
  CHECK(pair.h.server.peer_address() == real);
  CHECK_EQ(pair.h.server.statistics().migrations, 0u);
  for (const auto& x : log.all)
    CHECK(!x.challenge);
}

TEST_CASE("quic paths: a server with no validated path left ends the connection silently with "
          "NO_VIABLE_PATH (9.3.2)") {
  established<> e;
  path_log log(e);
  const auto old = e.h.client_addr[0];
  const auto rebound = addr(9, 40000);
  e.h.client_addr[0] = rebound;
  // Nothing reaches the client any more: neither its new address nor its old one answers.
  bool dark = true;
  auto inner = e.h.tap;
  e.h.tap = [&](dir d, std::vector<std::byte>& b) {
    return inner(d, b) && (d == dir::to_server || !dark);
  };
  REQUIRE(e.h.client.write(0, hex("05"), io::write_option::flush).has_value());
  REQUIRE(e.h.run_until([&] { return moved_to(e.h, rebound); }, time::seconds(2)));
  REQUIRE(
      e.h.run_until([&] { return e.h.server.state() == conn_state::closed; }, time::seconds(10)));
  const auto& why = e.h.server.close_reason();
  CHECK_EQ(why.code, static_cast<std::uint64_t>(transport_error::no_viable_path));
  CHECK(!why.app);
  CHECK(e.h.server.statistics().path_failures >= 2u); // the new address and the old one
  // Silently: no CONNECTION_CLOSE went to either address.
  CHECK(log.down.of(frame_type::connection_close).empty());
  (void)old;
}

TEST_CASE("quic paths: an address that the client only passed through does not hold up the one it "
          "came back to (8.1)") {
  established<> e;
  auto& h = e.h;
  path_log log(e);
  log.dark = addr(9, 40000);
  there_and_back(h, *log.dark);
  // The next challenge there is due after a PTO of the initial RTT (999 ms), and the only
  // datagram from there was too small for it.
  std::size_t challenges = 0, from_there = 0;
  pause(h, time::milliseconds(1500));
  for (const auto& x : log.all) {
    from_there += x.way == dir::to_client && x.to == *log.dark ? x.size : 0;
    challenges += x.challenge && x.to == *log.dark ? 1 : 0;
  }
  CHECK_EQ(challenges, 1u);
  CHECK(from_there + 64 > 3 * log.all.front().size);
  const instant began = h.now;
  transfer down{h.server, h.client, 0, pattern(3000, 5)};
  CHECK(h.run_until([&] { return down.pump() || down.got.size() >= 3000; }, time::seconds(1)));
  CHECK(h.now - began < time::milliseconds(500)); // before that validation has failed
  CHECK_EQ(h.server.statistics().path_failures, 0u);
}

TEST_CASE("quic paths: back on an address that was validated, an answer that never comes ends "
          "nothing (9.3)") {
  for (const bool hears : {false, true}) { // all that goes there is lost, or the challenges
    established<> pair;
    auto& net = pair.h;
    path_log log(pair);
    log.dark = addr(9, 40000);
    const auto own = net.client_addr[0];
    auto inner = net.tap;
    net.tap = [&](dir d, std::vector<std::byte>& b) {
      return inner(d, b) && !(d == dir::to_client && (log.all.back().challenge || !hears));
    };
    there_and_back(net, *log.dark);
    pause(net, time::seconds(8));
    bool challenged = false;
    for (const auto& x : log.all)
      challenged |= x.challenge && x.to == own;
    CHECK(challenged);
    CHECK_EQ(net.server.statistics().path_failures, 2u); // the address it passed through, and this
    CHECK(net.server.state() == conn_state::established);
    CHECK(moved_to(net, own));
    REQUIRE(net.server.write(0, hex("06"), io::write_option::flush).has_value());
    REQUIRE(net.settle(time::milliseconds(200)));
    // Once the client seems to leave, the address is given up and nothing more is sent there,
    // but not when somebody heard and answered since: then it is the way back (9.3.2).
    net.tap = inner;
    log.dark = addr(1, 41000);
    const auto copy = next_packet(pair);
    net.tap = [&](dir d, std::vector<std::byte>& b) { return inner(d, b) && d == dir::to_client; };
    log.all.clear();
    inject_from(net, *log.dark, copy);
    CHECK(moved_to(net, *log.dark));
    REQUIRE(net.settle(time::milliseconds(200)));
    std::size_t there = 0;
    for (const auto& x : log.all)
      there += x.way == dir::to_client && x.to == own;
    CHECK_EQ(there != 0, hears);
    CHECK(net.server.state() == conn_state::established);
  }
}

TEST_CASE("quic paths: copies that keep coming from an address where nobody is any more do not "
          "hold up a download, nor send much there (9.3.3)") {
  for (const bool other_host : {true, false}) {
    established<> pair({.link = {.latency = time::milliseconds(10)}});
    auto& net = pair.h;
    const auto old = net.client_addr[0], own = addr(other_host ? 9 : 1, 50777);
    net.client_addr[0] = own;
    REQUIRE(net.client.write(0, hex("05"), io::write_option::flush).has_value());
    REQUIRE(net.run_until([&] { return moved_to(net, own); }, time::seconds(1)));
    pause(net, time::milliseconds(1500));
    std::size_t there = 0, copies = 0;
    instant next = net.now;
    net.tap = [&](dir d, std::vector<std::byte>& b) {
      if (d == dir::to_client) {
        there += net.tap_to == old ? b.size() : 0;
        return !(net.tap_to == old);
      }
      if (net.now >= next) { // the copy is there first
        next = net.now + time::milliseconds(20);
        ++copies;
        inject_from(net, old, b);
      }
      return true;
    };
    // 10.2 and 8.1 s, 44 and 190 KB; a validation that each copy begins anew has no end.
    transfer down{net.server, net.client, 0, pattern(300'000, 5)};
    CHECK(net.run_until([&] { return down.pump(); }, time::seconds(15)));
    CHECK(there < 300'000u);
    CHECK(copies >= 100u);
  }
}

TEST_CASE(
    "quic paths: a copy from a new host each round trip draws a PATH_CHALLENGE there, not the "
    "data of a download (9.3.3)") {
  for (const int trip : {20, 100}) {
    established<> pair({.link = {.latency = time::milliseconds(trip / 2)}});
    auto& net = pair.h;
    path_log log(pair);
    const auto other = addr(66, 6000);
    log.dark = other;
    pause(net, time::milliseconds(1500));
    auto inner = net.tap;
    std::size_t copies = 0;
    instant next = net.now;
    net.tap = [&](dir d, std::vector<std::byte>& b) {
      const bool goes = inner(d, b);
      if (d == dir::to_server && net.now >= next) { // the copy is there first
        next = net.now + time::milliseconds(trip);
        ++copies;
        inject_from(net, other, b);
      }
      return goes;
    };
    log.all.clear();
    transfer down{net.server, net.client, 0, pattern(300'000, 5)};
    CHECK(net.run_until([&] { return down.pump(); }, time::seconds(60)));
    std::size_t challenges = 0, data = 0;
    for (const auto& x : log.all)
      if (x.way == dir::to_client && x.to == other)
        ++(x.challenge ? challenges : data);
    CHECK(copies >= 20u);
    CHECK(challenges * 10 >= copies * 9);
    CHECK(data <= copies * 3 / 2); // 3 for each copy where a challenge goes there now and then
  }
}

TEST_CASE("quic paths: a client that moved proves its address though copies from another one come "
          "far more often than a round trip (8.2.1)") {
  established<> pair({.link = {.latency = time::milliseconds(100)}});
  auto& net = pair.h;
  const auto moved = addr(1, 40000), other = addr(66, 6000);
  pause(net, time::milliseconds(500));
  const auto proven = net.server.statistics().paths_validated;
  net.client_addr[0] = moved;
  std::size_t packets = 0, copies = 0;
  path_log log(pair);
  auto inner = net.tap;
  net.tap = [&](dir d, std::vector<std::byte>& b) {
    (void)inner(d, b);
    if (d == dir::to_client) // the challenges to the other two are lost
      return net.tap_to == moved || !log.all.back().challenge;
    // Each is there at once, every second one from the other address: they keep their order.
    copies += packets % 2;
    inject_from(net, ++packets % 2 == 0 ? other : moved, b);
    return false;
  };
  const instant began = net.now;
  while (net.now - began < time::seconds(1)) {
    std::array<std::byte, 4096> in{};
    bool fin = false;
    (void)net.server.read(0, in, fin);
    // As much as the 3x limit needs for a challenge each time.
    (void)net.client.write(0, pattern(420), io::write_option::flush);
    pause(net, time::milliseconds(5));
  }
  std::size_t drawn = 0;
  for (const auto& x : log.all)
    drawn += x.challenge && x.to == moved;
  CHECK(drawn > 20u);
  CHECK(copies > 50u);
  CHECK(net.server.statistics().paths_validated > proven);
}

TEST_CASE(
    "quic paths: while its address is unproven, a packet from a third one without an ID costs "
    "the client no proven address (9.3.2, 9.5)") {
  harness net({.seed = 1});
  net.scfg->active_connection_id_limit = 2;
  net.reconfigure_server();
  REQUIRE(net.handshake());
  pause(net, time::milliseconds(500));
  const auto id = *net.client.open_stream(stream_kind::bidi);
  const auto move = [&](std::uint8_t local, const path_address& to) {
    net.client_addr[local] = to;
    REQUIRE(net.client.migrate(local));
    REQUIRE(net.run_until([&] { return net.client.local_path() == local; }, time::seconds(1)));
  };
  const auto say = [&] {
    REQUIRE(net.client.write(id, hex("05"), io::write_option::flush).has_value());
  };
  // Of one host, so that both validations end at the same time and not the first one before.
  const auto proven = addr(3, 50001), second = addr(3, 50002);
  move(1, proven);
  say();
  pause(net, time::milliseconds(500));
  REQUIRE(moved_to(net, proven));
  move(0, second);
  bool cut = false;
  net.tap = [&](dir d, std::vector<std::byte>&) {
    return d == dir::to_client ? !(net.tap_to == second) : !cut;
  };
  say();
  REQUIRE(net.run_until([&] { return moved_to(net, second); }, time::seconds(1)));
  const auto refused = net.server.statistics().migration_refused;
  net.client_addr[1] = addr(5, 50003);
  REQUIRE(net.client.migrate(1));
  REQUIRE(net.run_until([&] { return net.server.statistics().migration_refused > refused; },
                        time::seconds(1)));
  CHECK(moved_to(net, second));
  cut = true; // the client is gone, so that nothing else brings the server back
  pause(net, time::seconds(5));
  CHECK(net.server.state() == conn_state::established);
  CHECK(moved_to(net, proven));
}

TEST_CASE("quic paths: a server that falls back to the last validated address has a loss timer "
          "for what is in flight (RFC 9002 A.6)") {
  established<> e;
  auto& h = e.h;
  path_log log(e);
  const auto old = h.client_addr[0];
  log.dark = addr(9, 40000);
  h.client_addr[0] = *log.dark;
  REQUIRE(h.client.write(0, hex("05"), io::write_option::flush).has_value());
  REQUIRE(h.run_until([&] { return moved_to(h, *log.dark); }, time::seconds(1)));
  // More than the new address's limit lets out.
  REQUIRE(h.server.write(0, pattern(20'000), io::write_option::flush).value_or(0) > 5000);
  REQUIRE(h.run_until([&] { return h.server.statistics().path_failures != 0; }, time::seconds(9)));
  CHECK(h.server.statistics().amplification_blocked > 0);
  CHECK(moved_to(h, old));
  // Before anything is sent there.
  CHECK(h.server.next_timeout() < h.now + time::seconds(5));
}

TEST_CASE("quic paths: a copy sent from an address that was validated does not end a client that "
          "only reads (9.3.3)") {
  reads_after_a_copy(false);
}

TEST_CASE("quic paths: a copy sent from a validated but dead address does not end one either "
          "(9.3.3)") {
  reads_after_a_copy(true);
}

TEST_CASE("quic paths: copies sent from several new addresses do not cost a client that only reads "
          "its proven one (9.3.2)") {
  for (const int copies : {1, 2, 3, 5}) {
    established<> e;
    auto& h = e.h;
    path_log log(e);
    const auto own = h.client_addr[0];
    std::vector<std::vector<std::byte>> packets; // the client's ACKs, none of which arrived
    for (int i = 0; i < copies; ++i)
      packets.push_back(next_packet(e, role::server));
    // Nobody hears the strangers' addresses; the first challenges of the own one are lost.
    const instant heard = h.now + time::milliseconds(500);
    auto inner = h.tap;
    h.tap = [&](dir d, std::vector<std::byte>& b) {
      return inner(d, b) && (d == dir::to_server || (h.tap_to == own && h.now >= heard));
    };
    std::uint16_t port = 6000;
    for (const auto& packet : packets) {
      inject_from(h, addr(66, ++port), packet);
      CHECK(moved_to(h, addr(66, port)));
    }
    CHECK(h.run_until([&] { return moved_to(h, own); }, time::seconds(2)));
    transfer down{h.server, h.client, 0, pattern(30'000, 5)};
    CHECK(h.run_until([&] { return down.pump() || down.got.size() >= 30'000; }, time::seconds(2)));
    CHECK(h.server.state() == conn_state::established);
  }
}

TEST_CASE("quic paths: of two proven addresses the server goes back to the one it left last "
          "(9.3.2)") {
  for (const int variant : {0, 1, 2, 3}) {
    const bool fourth = (variant & 1) != 0; // another stranger's address after the first
    const bool returned = (variant & 2) != 0;
    const auto second = addr(1, 50777), stranger = addr(66, 6001);
    std::vector<std::byte> answer;
    established<> e;
    auto& h = e.h;
    path_log log(e);
    const auto own = returned ? h.client_addr[0] : second; // the one it left last
    for (const auto& a : {second, own}) {
      h.client_addr[0] = a;
      REQUIRE(h.client.write(0, hex("05"), io::write_option::flush).has_value());
      pause(h, time::milliseconds(300));
    }
    const auto proven = h.server.statistics().paths_validated;
    REQUIRE(proven >= 2u); // both
    const auto copy = next_packet(e);
    // The client's answer is held back, and nothing else reaches the server.
    auto inner = h.tap;
    h.tap = [&](dir d, std::vector<std::byte>& b) {
      (void)inner(d, b);
      if (d == dir::to_server && answer.empty() && log.all.back().response)
        answer = b;
      return d == dir::to_client && h.tap_to == own && answer.empty();
    };
    inject_from(h, stranger, copy);
    REQUIRE(moved_to(h, stranger));
    REQUIRE(h.run_until([&] { return !answer.empty(); }, time::seconds(1)));
    // It comes after a later packet, so it proves its address and moves nothing.
    const auto last = fourth ? addr(67, 6002) : stranger;
    inject_from(h, last, next_packet(e));
    inject_from(h, own, answer);
    CHECK_EQ(h.server.statistics().paths_validated, proven + 1);
    const auto& server = e.h.server;
    REQUIRE(server.peer_address() == last);
    REQUIRE(e.h.run_until([&] { return !(server.peer_address() == last); }, time::seconds(5)));
    CHECK(server.peer_address() == own);
    CHECK(server.state() == conn_state::established);
  }
}

TEST_CASE("quic paths: challenges to an address where nobody is any more come ever later (9.4)") {
  for (const bool other_host : {false, true}) {
    established<> e;
    auto& h = e.h;
    path_log log(e);
    log.dark = h.client_addr[0];
    h.client_addr[0] = other_host ? addr(9, 40000) : addr(1, 40000);
    REQUIRE(h.client.write(0, hex("05"), io::write_option::flush).has_value());
    REQUIRE(
        h.run_until([&] { return h.server.statistics().path_failures == 1; }, time::seconds(5)));
    std::vector<instant> sent;
    for (const auto& x : log.all)
      if (x.challenge && x.to == *log.dark)
        sent.push_back(x.at);
    REQUIRE(sent.size() >= 4); // a lost one or two do not decide
    for (std::size_t i = 2; i < sent.size(); ++i)
      CHECK((sent[i] - sent[i - 1]) - (sent[i - 1] - sent[i - 2]) * 2 > time::milliseconds(-1));
    CHECK(moved_to(h, h.client_addr[0]));
  }
}

TEST_CASE("quic paths: an address where nobody is any more does not hold up what goes to the new "
          "one (9.4)") {
  for (const int pause_ms : {100, 500, 1000, 2000}) {
    established<> e;
    auto& h = e.h;
    path_log log(e);
    log.dark = h.client_addr[0];
    h.client_addr[0] = addr(1, 40000);
    REQUIRE(h.client.write(0, hex("05"), io::write_option::flush).has_value());
    pause(h, time::milliseconds(pause_ms));
    REQUIRE(moved_to(h, h.client_addr[0]));
    for (const auto& x : log.all) // nor an ACK, which nobody would read there
      CHECK(x.probing_only || x.way == dir::to_server || !(x.to == *log.dark));
    CHECK_EQ(h.server.congestion().in_flight(), 0u);
    const instant began = h.now;
    transfer down{h.server, h.client, 0, pattern(3000, 5)};
    CHECK(h.run_until([&] { return down.pump() || down.got.size() >= 3000; }, time::seconds(5)));
    CHECK(h.now - began < time::milliseconds(50)); // one way takes 10
  }
}

TEST_CASE("quic paths: a packet that is lost on the new path is repeated while the old one is "
          "challenged (9.4)") {
  int crossed = 0; // runs with a challenge between the loss and the repeat
  // The loss at many moments, so that a challenge falls into the wait of some.
  for (int after = 50; after < 400; after += 10) {
    established<> e;
    auto& h = e.h;
    path_log log(e);
    log.dark = h.client_addr[0];
    h.client_addr[0] = addr(1, 40000);
    REQUIRE(h.client.write(0, hex("05"), io::write_option::flush).has_value());
    pause(h, time::milliseconds(after));
    auto inner = h.tap;
    bool lost = false;
    h.tap = [&](dir d, std::vector<std::byte>& b) {
      const bool goes = inner(d, b);
      if (d == dir::to_server || lost || !(h.tap_to == h.client_addr[0]))
        return goes;
      lost = true;
      return false;
    };
    const instant began = h.now;
    const std::size_t before = log.all.size();
    transfer down{h.server, h.client, 0, pattern(10, 5)};
    CHECK(h.run_until([&] { return down.pump() || down.got.size() >= 10; }, time::seconds(5)));
    CHECK(lost);
    for (std::size_t i = before; i < log.all.size(); ++i)
      crossed += log.all[i].challenge && log.all[i].at > began && log.all[i].to == *log.dark;
    CHECK(h.now - began < time::milliseconds(80)); // a PTO and one way, not one put off
  }
  CHECK(crossed > 0);
}

TEST_CASE("quic paths: a PING that is owed goes on the active path, not with a challenge of the "
          "other (9.4)") {
  established<> e;
  auto& h = e.h;
  const auto old = h.client_addr[0], now_at = addr(1, 40000);
  h.client_addr[0] = now_at;
  REQUIRE(h.client.write(0, hex("05"), io::write_option::flush).has_value());
  REQUIRE(h.run_until([&] { return moved_to(h, now_at); }, time::seconds(1)));
  pause(h, time::milliseconds(200));
  path_log log(e);
  const auto copy = next_packet(e, role::server);
  h.client_addr[0] = old;
  h.inject(dir::to_server, copy);
  h.client_addr[0] = now_at;
  REQUIRE(moved_to(h, old));
  REQUIRE(h.server.ping());
  log.all.clear();
  pause(h, time::milliseconds(5));
  std::size_t challenged = 0, pinged = 0;
  for (const auto& x : log.all) {
    challenged += x.challenge && x.to == now_at;
    pinged += !x.probing_only && x.to == old;
  }
  CHECK_EQ(challenged, 1u);
  CHECK_EQ(pinged, 1u);
}

TEST_CASE("quic paths: challenges to a new address come ever later while nothing comes from there, "
          "else after a PTO each (RFC 9002 6.2.1)") {
  for (const bool silent : {true, false}) {
    established<> e;
    auto& h = e.h;
    path_log log(e);
    log.dark = addr(1, 40000);
    h.client_addr[0] = *log.dark;
    // Much comes from there, so no limit of the server's holds a challenge back.
    REQUIRE(h.client.write(0, pattern(8000), io::write_option::flush).value_or(0) == 8000);
    REQUIRE(h.run_until([&] { return moved_to(h, *log.dark); }, time::seconds(1)));
    REQUIRE(h.settle(time::milliseconds(15))); // the rest of it
    auto inner = h.tap;
    h.tap = [&](dir d, std::vector<std::byte>& b) {
      const bool goes = inner(d, b);
      return goes && !(silent && d == dir::to_server);
    };
    const instant began = h.now;
    while (h.now - began < time::seconds(2)) {
      (void)h.client.write(0, hex("05"), io::write_option::flush);
      pause(h, time::milliseconds(20));
    }
    std::vector<instant> sent;
    for (const auto& x : log.all)
      if (x.challenge && x.to == *log.dark)
        sent.push_back(x.at);
    REQUIRE(sent.size() >= 4);
    if (silent)
      CHECK(sent.size() <= 7); // 0, 1, 3, 7, 15, 31 PTOs, and one more at most
    else
      CHECK(sent.size() >= 12);
    for (std::size_t i = 1; i < sent.size(); ++i)
      CHECK(sent[i] - sent[i - 1] > time::milliseconds(20)); // a PTO is over the round trip
  }
}

TEST_CASE("quic paths: every PATH_CHALLENGE has data of its own, and an answer that takes longer "
          "than the PTO still proves the address (8.2.1, 13.3)") {
  for (const bool answered : {false, true}) {
    established<> pair;
    auto& net = pair.h;
    path_log log(pair);
    const auto moved = addr(1, 40000);
    if (!answered) {
      log.dark = moved;
      pause(net, time::milliseconds(200)); // no late ACK makes the PTO longer
    }
    const auto proven = net.server.statistics().paths_validated;
    net.client_addr[0] = moved;
    net.opts.link.latency = time::milliseconds(300); // many PTOs of the way so far
    const instant began = net.now;
    // Long enough for more challenges than the server remembers, or for the first one's answer:
    // it is there 0.9 s after the move, and that of the second comes at 1.3 s.
    while (net.now - began < time::milliseconds(answered ? 1000 : 2900)) {
      (void)net.client.write(0, hex("05"), io::write_option::flush);
      pause(net, time::milliseconds(20));
    }
    std::vector<std::array<std::byte, 8>> data;
    std::vector<instant> at;
    for (const auto& x : log.all)
      if (x.challenge && x.to == moved) {
        data.push_back(x.data);
        at.push_back(x.at);
      }
    REQUIRE(data.size() >= (answered ? 2u : 6u));
    // The four that the server remembers go back over two fifths of the time so far, or more.
    for (std::size_t i = 4; i < at.size(); ++i)
      CHECK((at[i] - at[i - 3]) * 5 >= (at[i] - at[0]) * 2);
    for (std::size_t i = 0; i < data.size(); ++i)
      for (std::size_t other = 0; other < i; ++other)
        CHECK(data[i] != data[other]);
    if (answered)
      CHECK_EQ(net.server.statistics().paths_validated, proven + 1);
  }
}

TEST_CASE("quic paths: back on a validated address of another host congestion control and the RTT "
          "estimate begin again (9.4)") {
  for (const bool other_host : {true, false}) {
    established<> e;
    auto& h = e.h;
    const auto old = h.client_addr[0];
    h.client_addr[0] = other_host ? addr(9, 40000) : addr(1, 40000);
    REQUIRE(h.client.write(0, hex("05"), io::write_option::flush).has_value());
    REQUIRE(h.run_until([&] { return moved_to(h, h.client_addr[0]); }, time::seconds(1)));
    transfer down{h.server, h.client, 0, pattern(30'000, 5)};
    REQUIRE(
        h.run_until([&] { return down.pump() || down.got.size() >= 30'000; }, time::seconds(5)));
    REQUIRE(h.settle(time::milliseconds(100)));
    const auto window = h.server.congestion().window();
    REQUIRE(window > 12'000);
    const auto validated = h.server.statistics().paths_validated;
    h.client_addr[0] = old;
    REQUIRE(h.client.write(0, hex("05"), io::write_option::flush).has_value());
    REQUIRE(h.run_until([&] { return moved_to(h, old); }, time::seconds(1)));
    CHECK_EQ(h.server.congestion().window(), other_host ? 12'000u : window);
    CHECK_EQ(h.server.rtt().has_sample(), !other_host);
    CHECK_EQ(h.server.statistics().paths_validated, validated); // it needed no new proof
  }
}

TEST_CASE(
    "quic paths: what was sent to the old host and is acknowledged after the move gives the new "
    "path no RTT and no window (9.4)") {
  struct world {
    bool moves;
    bool lost;   // the client says that it got the last packet only
    bool proven; // it answers the challenge to its new address before that
  };
  for (const auto& [moves, lost, proven] :
       {world{true, false, false}, world{true, false, true}, world{true, true, false},
        world{false, false, false}, world{false, true, false}}) {
    established<> pair;
    auto& net = pair.h;
    auto& server = net.server;
    path_log log(pair);
    REQUIRE(net.settle(time::milliseconds(200)));
    auto inner = net.tap;
    net.tap = [&](dir d, std::vector<std::byte>& b) { return inner(d, b) && false; };
    const std::uint64_t initial_window = 10 * 1200;
    log.down.packets.clear();
    REQUIRE(server.write(0, pattern(8000), io::write_option::flush).value_or(0) == 8000);
    (void)net.flush();
    REQUIRE(server.congestion().in_flight() > initial_window / 2); // so an ACK opens the window
    const auto first = log.down.packets.front().pn, last = log.down.packets.back().pn;
    net.now = net.now + time::milliseconds(150);
    const std::uint8_t local = moves ? 1 : 0;
    pair.to_server(hex("01"), 0, local);
    REQUIRE(moved_to(net, net.client_addr[local]));
    CHECK_EQ(server.congestion().window(), initial_window);
    const auto smoothed = server.rtt().smoothed();
    if (proven) {
      (void)net.flush();
      const auto asked = std::find_if(log.all.begin(), log.all.end(), [&](const seen& x) {
        return x.challenge && x.to == net.client_addr[local];
      });
      REQUIRE(asked != log.all.end());
      const auto before = server.statistics().paths_validated;
      pair.to_server(
          frames([&](writer& w) { write_path_frame(w, frame_type::path_response, asked->data); }),
          0, local);
      REQUIRE(server.statistics().paths_validated == before + 1);
    }
    const auto on_its_way = server.congestion().in_flight();
    const std::uint64_t range[2] = {last, lost ? last : first};
    pair.to_server(frames([&](writer& w) { write_ack(w, 0, range); }), 0, local);
    REQUIRE(server.state() == conn_state::established);
    if (moves) {
      CHECK_EQ(server.congestion().window(), initial_window);
      if (!lost) // else what is repeated is on its way already
        CHECK_EQ(server.congestion().in_flight(), on_its_way);
      CHECK(!server.rtt().has_sample());
    } else if (lost) {
      CHECK(server.congestion().window() < initial_window);
    } else {
      CHECK(server.congestion().window() > initial_window);
      CHECK(server.rtt().smoothed() > smoothed);
    }
  }
}

TEST_CASE("quic paths: a copy of a packet, sent from another host, costs a client neither the "
          "server's window nor its RTT (9.3.2, 9.4)") {
  for (const int variant : {0, 1, 2}) { // the client's next packet; two copies; the fall back
    established<> pair;
    path_log log(pair);
    auto& net = pair.h;
    auto& server = net.server;
    const auto own = net.client_addr[0];
    transfer down{server, net.client, 0, pattern(60'000, 5)};
    const auto all = [&] { return down.pump() || down.got.size() >= 60'000; };
    REQUIRE(net.run_until(all, time::seconds(5)));
    REQUIRE(net.settle(time::milliseconds(100)));
    const auto window = server.congestion().window();
    const auto smoothed = server.rtt().smoothed();
    REQUIRE(window > 20'000);
    const auto copy = next_packet(pair), second = next_packet(pair);
    const auto inner = net.tap;
    net.tap = [&](dir d, std::vector<std::byte>& b) { return inner(d, b) && false; };
    log.all.clear();
    const auto next = *server.open_stream(stream_kind::bidi);
    REQUIRE(server.write(next, pattern(8000), io::write_option::flush).value_or(0) == 8000);
    (void)net.flush();
    const auto in_flight = server.congestion().in_flight();
    REQUIRE(in_flight > 8000);
    inject_from(net, addr(66, 6001), copy);
    REQUIRE(moved_to(net, addr(66, 6001)));
    CHECK_EQ(server.congestion().in_flight(), 0u);
    CHECK_EQ(server.congestion().window(), 12'000u);
    if (variant == 1) {
      inject_from(net, addr(67, 6002), second);
      REQUIRE(moved_to(net, addr(67, 6002)));
    }
    if (variant == 2) {
      // The client answers the challenge at its own address and sends nothing else.
      (void)net.flush();
      const auto asked = std::find_if(log.all.begin(), log.all.end(),
                                      [&](const seen& x) { return x.challenge && x.to == own; });
      REQUIRE(asked != log.all.end());
      pair.to_server(
          frames([&](writer& w) { write_path_frame(w, frame_type::path_response, asked->data); }));
      REQUIRE(moved_to(net, addr(66, 6001)));
      REQUIRE(net.run_until([&] { return moved_to(net, own); }, time::seconds(5)));
    } else {
      pair.to_server(hex("01"));
      REQUIRE(moved_to(net, own));
    }
    CHECK_EQ(server.congestion().window(), window);
    CHECK(server.rtt().smoothed() == smoothed);
    CHECK_EQ(server.congestion().in_flight(), in_flight);
  }
}

TEST_CASE("quic paths: a client that moves on purpose again and again is followed each time "
          "(5.1.2, 9.5)") {
  struct world {
    double loss;
    std::uint64_t ids; // of the client's that the server holds
    std::uint64_t seed;
    std::size_t id_length; // of the client's
  };
  for (const world& a :
       {world{0, 4, 1, 8}, world{0, 2, 1, 8}, world{0.05, 4, 1, 8}, world{0.05, 4, 2, 8},
        world{0.05, 4, 3, 8}, world{0.2, 4, 1, 8}, world{0.2, 4, 2, 8}, world{0.2, 4, 3, 8},
        world{0, 4, 1, 0}, world{0.05, 4, 1, 0}, world{0.2, 4, 1, 0}, world{0.2, 4, 2, 0}}) {
    harness h({.seed = a.seed, .link = {.loss = a.loss}, .client_cid_length = a.id_length});
    h.scfg->active_connection_id_limit = a.ids;
    h.reconfigure_server();
    REQUIRE(h.handshake());
    for (std::uint8_t move = 1; move <= 10; ++move) {
      const std::uint8_t local = move & 1;
      const auto place = addr(static_cast<std::uint8_t>(100 + move), 40000);
      h.client_addr[local] = place;
      const auto there = [&] {
        if (h.client.local_path() != local)
          (void)h.client.migrate(local); // again when a validation failed
        return h.client.local_path() == local && moved_to(h, place);
      };
      REQUIRE(h.run_until(there, time::seconds(20)));
      const auto id = *h.client.open_stream(stream_kind::bidi);
      transfer up{h.client, h.server, id, pattern(3000, 5)};
      REQUIRE(h.run_until([&] { return up.pump(); }, time::seconds(20)));
      transfer down{h.server, h.client, id, pattern(3000, 6)};
      REQUIRE(h.run_until([&] { return down.pump(); }, time::seconds(20)));
      // Of two IDs the second is given up on the proof only, and what replaces it can be lost.
      if (a.ids == 2 || a.loss > 0)
        pause(h, time::seconds(1));
    }
    // Where what replaces an ID gets lost, the client may have to come again before it is followed.
    if (a.loss == 0)
      CHECK_EQ(h.server.statistics().migration_refused, 0u);
    CHECK(h.server.statistics().migrations >= 10u);
    CHECK(h.client.state() == conn_state::established);
  }
}

TEST_CASE("quic paths: a client with an empty connection ID is followed when it takes a new ID of "
          "the server's and when it keeps the old one, and both its addresses are challenged "
          "(5.1.1, 9.3.3, 9.5)") {
  established<> pair({.client_cid_length = 0});
  auto& net = pair.h;
  path_log log(pair);
  struct step {
    bool on_purpose; // else a NAT gives the client another address, and it does not know
    path_address place;
  };
  std::uint8_t local = 0;
  std::uint64_t kept = 0;
  for (const step& a : {step{true, addr(3, 50001)}, step{true, addr(5, 50003)},
                        step{false, addr(7, 50005)}, step{true, addr(9, 50007)}}) {
    const auto left = net.server.peer_address();
    const auto proven = net.server.statistics().paths_validated;
    log.all.clear();
    if (a.on_purpose)
      local ^= 1;
    net.client_addr[local] = a.place;
    net.client.on_timeout(net.now); // migrate() counts from the client's last call
    if (a.on_purpose)
      REQUIRE(net.client.migrate(local));
    else
      REQUIRE(net.client.write(0, hex("05"), io::write_option::flush).has_value());
    kept += !a.on_purpose;
    REQUIRE(net.run_until([&] { return moved_to(net, a.place); }, time::seconds(1)));
    REQUIRE(net.run_until([&] { return net.server.statistics().paths_validated > proven; },
                          time::seconds(1)));
    bool new_one = false, old_one = false;
    for (const auto& x : log.all) {
      new_one |= x.way == dir::to_client && x.challenge && x.to == a.place;
      old_one |= x.way == dir::to_client && x.challenge && x.to == left;
    }
    CHECK(new_one);
    CHECK(old_one);
    CHECK_EQ(net.server.statistics().cid_reused, kept);
    transfer down{net.server, net.client, *net.server.open_stream(stream_kind::uni),
                  pattern(3000, 6)};
    CHECK(net.run_until([&] { return down.pump(); }, time::seconds(1)));
    // The address that it left may fail its validation meanwhile: the client stays.
    pause(net, time::seconds(5));
    CHECK(moved_to(net, a.place));
  }
  CHECK_EQ(net.server.statistics().migration_refused, 0u);
  CHECK(net.server.state() == conn_state::established);
  CHECK(net.client.state() == conn_state::established);
}

TEST_CASE("quic paths: a client with two IDs that turns back at once, and then moves on, is "
          "followed each time (5.1.2, 9.5)") {
  harness h({.seed = 1});
  h.scfg->active_connection_id_limit = 2;
  h.reconfigure_server();
  REQUIRE(h.handshake());
  const auto first = h.client_addr[0];
  const std::array<path_address, 3> places{addr(3, 50001), first, addr(5, 50003)};
  for (std::size_t i = 0; i < places.size(); ++i) {
    const std::uint8_t local = i & 1 ? 0 : 1;
    h.client_addr[local] = places[i];
    const auto there = [&] {
      if (h.client.local_path() != local)
        (void)h.client.migrate(local);
      return h.client.local_path() == local && moved_to(h, places[i]);
    };
    REQUIRE(h.run_until(there, time::milliseconds(500)));
    // It turns back before anything else arrives, and rests before it moves on.
    if (i == 1) {
      CHECK_EQ(h.server.statistics().migration_refused, 0u);
      pause(h, time::seconds(1));
    }
  }
  CHECK(h.server.state() == conn_state::established);
}

TEST_CASE("quic paths: with both addresses of a client in doubt the server stays where it is; one "
          "left in doubt goes, with its ID (5.1.2, 9.3.2)") {
  established<> pair;
  auto& net = pair.h;
  path_log log(pair);
  bool lose = false;
  auto inner = net.tap;
  const auto move = [&](std::uint8_t local) {
    REQUIRE(net.client.migrate(local));
    REQUIRE(net.run_until([&] { return moved_to(net, net.client_addr[local]); }, time::seconds(1)));
  };
  // The first address is challenged as the client leaves it, the second a second later.
  net.tap = [&](dir d, std::vector<std::byte>& b) {
    return inner(d, b) && !(d == dir::to_client && log.all.back().challenge &&
                            (lose || net.tap_to == net.client_addr[0]));
  };
  move(1);
  pause(net, time::seconds(1));
  lose = true;
  move(0);
  REQUIRE(
      net.run_until([&] { return net.server.statistics().path_failures == 1; }, time::seconds(4)));
  CHECK(moved_to(net, net.client_addr[0]));
  CHECK(log.down.of(frame_type::retire_connection_id).empty());
  move(1);
  (void)net.run_until([] { return false; }, time::milliseconds(50));
  CHECK_EQ(net.server.statistics().path_failures, 1u);
  CHECK_EQ(log.down.of(frame_type::retire_connection_id).size(), 1u);
}

TEST_CASE("quic paths: a packet from an address for which there is no ID is read, and a challenge "
          "in it is not answered on another path (8.2.2, 9.5)") {
  established<> pair({}, [](harness& net) { net.ccfg->cid_budget = 0; });
  auto& net = pair.h;
  path_log log(pair);
  const auto refused = net.server.statistics().migration_refused;
  auto inner = net.tap;
  net.tap = [&](dir d, std::vector<std::byte>& b) {
    if (d == dir::to_server && net.tap_local == 1)
      pair.server_cid.assign(b.begin() + 1, b.begin() + 9);
    return inner(d, b);
  };
  REQUIRE(net.client.migrate(1)); // with a new ID of the server's
  bool challenged = false, told = false;
  REQUIRE(net.settle(time::milliseconds(200)));
  for (const auto& x : log.all) {
    challenged |= x.way == dir::to_server && x.challenge && x.local == 1;
    told |= x.way == dir::to_client && x.response;
  }
  CHECK(challenged);
  CHECK(!told);
  CHECK(net.server.statistics().migration_refused > refused);
  // The same with bytes of a stream from there.
  std::array<std::byte, 8> bytes{};
  bool fin = false;
  const auto id = *net.client.open_stream(stream_kind::bidi);
  pair.to_server(frames([&](writer& w) {
                   write_stream_header(w, id, 0, 2, false);
                   w.bytes(hex("0a0b"));
                 }),
                 0, 1);
  CHECK_EQ(net.server.read(id, bytes, fin).value_or(0), 2u);
  CHECK(moved_to(net, net.client_addr[0]));
}

TEST_CASE("quic paths: when the client retires every ID and gives one, it is the active path's; "
          "nothing goes with an old one (5.1.2, 9.5)") {
  established<> pair;
  auto& net = pair.h;
  REQUIRE(net.client.migrate(1));
  REQUIRE(net.run_until([&] { return moved_to(net, net.client_addr[1]); }, time::seconds(1)));
  REQUIRE(net.settle(time::milliseconds(200)));
  // The ID of the server's that the client sends to since its move.
  net.tap = [&](dir d, std::vector<std::byte>& b) {
    if (d == dir::to_server)
      pair.server_cid.assign(b.begin() + 1, b.begin() + 9);
    return true;
  };
  REQUIRE(net.client.write(0, hex("05"), io::write_option::flush).has_value());
  REQUIRE(net.settle(time::milliseconds(100)));
  const auto fresh = hex("0a0a0a0a0a0a0a0a"), later = hex("0b0b0b0b0b0b0b0b");
  const auto give = [&](std::uint64_t sequence, std::span<const std::byte> cid) {
    std::array<std::byte, reset_token_size> token{};
    token.fill(cid[0]);
    pair.to_server(frames([&](writer& w) { write_new_connection_id(w, sequence, 20, cid, token); }),
                   0, 1);
  };
  std::size_t sent = 0, old = 0;
  net.tap = [&](dir d, std::vector<std::byte>& b) {
    if (d == dir::to_client && !is_long_header(b[0])) {
      ++sent;
      old += !std::equal(fresh.begin(), fresh.end(), b.begin() + 1);
    }
    return false;
  };
  give(20, fresh);
  REQUIRE(net.server.write(0, pattern(3000), io::write_option::flush).value_or(0) == 3000);
  (void)net.flush();
  CHECK(sent >= 3u);
  CHECK_EQ(old, 0u);
  // There is none for the first address, so the client is not followed there until it gives one.
  const auto refused = net.server.statistics().migration_refused;
  pair.to_server(hex("01"), 0, 0);
  CHECK(moved_to(net, net.client_addr[1]));
  CHECK_EQ(net.server.statistics().migration_refused, refused + 1);
  give(21, later);
  pair.to_server(hex("01"), 0, 0);
  CHECK(moved_to(net, net.client_addr[0]));
  CHECK(net.server.state() == conn_state::established);
}

TEST_CASE("quic paths: a client whose address changes before any 1-RTT packet of its arrived is "
          "followed (9.5)") {
  harness h;
  bool lost = true;
  h.tap = [&](dir d, std::vector<std::byte>& b) {
    if (d == dir::to_server && lost)
      cut_one_rtt(b);
    return !b.empty();
  };
  REQUIRE(h.handshake());
  CHECK_EQ(h.server.statistics().cid_reused, 0u);
  h.client_addr[0] = addr(9, 40000); // a NAT's new port
  lost = false;
  const auto id = *h.client.open_stream(stream_kind::bidi);
  transfer up{h.client, h.server, id, pattern(3000, 5)};
  CHECK(h.run_until([&] { return up.pump() || up.got.size() >= 3000; }, time::seconds(5)));
  CHECK(moved_to(h, h.client_addr[0]));
  CHECK_EQ(h.server.statistics().migration_refused, 0u);
}

TEST_CASE(
    "quic paths: from a new address, a 1-RTT packet behind a Handshake one in its datagram is "
    "read (12.2)") {
  established<> pair;
  auto& net = pair.h;
  const auto id = *net.client.open_stream(stream_kind::bidi);
  const auto said = frames([&](writer& w) {
    write_stream_header(w, id, 0, 2, false);
    w.bytes(hex("0a0b"));
  });
  // A client repeats its last Handshake packet when it has not heard that the server has it.
  packet_key shaking, running;
  REQUIRE(shaking.install(pair.suite, net.ctls.secret(level::handshake, true)));
  REQUIRE(running.install(pair.suite, net.ctls.secret(level::application, true)));
  auto datagram =
      seal_packet(shaking, packet_type::handshake, pair.server_cid, {}, 100, hex("01"), 0);
  const auto second = seal_packet(running, packet_type::one_rtt, pair.server_cid, {}, pair.pn++,
                                  said, 0, net.client.key_phase());
  datagram.insert(datagram.end(), second.begin(), second.end());
  const auto refused = net.server.statistics().migration_refused;
  net.inject(dir::to_server, datagram, 1);
  std::array<std::byte, 8> bytes{};
  bool fin = false;
  CHECK_EQ(net.server.read(id, bytes, fin).value_or(0), 2u);
  CHECK_EQ(net.server.statistics().migration_refused, refused + 1); // the Handshake packet
}

TEST_CASE("quic paths: a client that repeats only NEW_CONNECTION_ID, a probing frame, is followed "
          "to its new address (9.1, RFC 9002 6.2.4)") {
  harness h;
  const auto old = h.client_addr[0];
  bool lost = true, moved = false;
  h.tap = [&](dir d, std::vector<std::byte>& b) {
    if (d == dir::to_client)
      return !(moved && h.tap_to == old); // the NAT forgot the old port
    if (lost)
      cut_one_rtt(b);
    return !b.empty();
  };
  REQUIRE(h.handshake());
  // The new IDs that the client announced are lost, and so is its last ACK, which would move
  // the server.
  (void)h.run_until([] { return false; }, time::milliseconds(20));
  const std::uint64_t probes = h.client.statistics().pto_count;
  moved = true;
  h.client_addr[0] = addr(9, 40000);
  lost = false;
  REQUIRE(h.run_until([&] { return h.client.statistics().pto_count > probes; }, time::seconds(2)));
  CHECK(h.run_until([&] { return moved_to(h, h.client_addr[0]); }, time::milliseconds(50)));
}
