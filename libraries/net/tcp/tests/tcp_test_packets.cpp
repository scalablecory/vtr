// tcp_test: segments in whole packets (packet.hpp) in both families, the first numbers of a
// connection, and the connection that ends by itself (limited_connection.hpp). The scaffolding
// and the list of files are in tcp_test.hpp.
#include "tcp_test.hpp"

#include <vtr/tcp/limited_connection.hpp>
#include <vtr/tcp/packet.hpp>

namespace {
using ip::offload;
using ip::verify;
using bytes = std::vector<std::byte>;

constexpr io::ipv4_endpoint a4{{0x0a00'0001}, 40000}, b4{{0x0a00'0002}, 80};
constexpr io::ipv6_endpoint a6{io::ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 0, 7), 40000},
    b6{io::ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 0, 0x20), 80};

template <class Endpoint>
constexpr std::size_t head = ip::header_size_for<typename Endpoint::address_type>;

template <class Endpoint>
std::expected<tcp::received<Endpoint>, ip::error> read(std::span<const std::byte> packet,
                                                       verify sums = verify::yes) {
  if constexpr (std::same_as<Endpoint, io::ipv4_endpoint>) {
    const auto outer = ip::parse(packet, verify::yes);
    REQUIRE(outer.has_value());
    return tcp::parse(*outer, sums);
  } else {
    const auto outer = ip::v6::parse(packet);
    REQUIRE(outer.has_value());
    return tcp::parse(*outer, sums);
  }
}
template <class T>
ip::error why(const std::expected<T, ip::error>& got) {
  REQUIRE(!got.has_value());
  return got.error();
}
// The IP header's byte with the ECN bits.
std::uint8_t tos_of(std::span<const std::byte> packet, const io::ipv4_endpoint&) {
  return ip::parse(packet, verify::yes)->h.tos;
}
std::uint8_t tos_of(std::span<const std::byte> packet, const io::ipv6_endpoint&) {
  return ip::v6::parse(packet)->h.traffic_class;
}

template <class Endpoint>
void there_and_back(const Endpoint& from, const Endpoint& to) {
  const bytes data = pattern(57, 3);
  tcp::segment out;
  out.sequence = {0x1234'5678};
  out.acknowledgment = {77};
  out.flags = tcp::flag::ack | tcp::flag::psh;
  out.window = 501;
  out.payload = data;
  bytes room(head<Endpoint> + tcp::header_length(out) + data.size());
  const auto sent = tcp::write_packet(room, out, from, to);
  REQUIRE(sent.has_value());
  CHECK_EQ(sent->size(), room.size());
  const auto got = read<Endpoint>(*sent);
  REQUIRE(got.has_value());
  CHECK(got->from == from);
  CHECK(got->to == to);
  CHECK(got->segment.sequence == out.sequence);
  CHECK(got->segment.acknowledgment == out.acknowledgment);
  CHECK_EQ(got->segment.flags, out.flags);
  CHECK_EQ(got->segment.window, 501);
  CHECK(std::ranges::equal(got->segment.payload, data));

  // Its refusal, written over it.
  const auto no = tcp::refusal(got->segment);
  REQUIRE(no.has_value());
  const auto answer = tcp::write_packet(room, *no, got->to, got->from);
  REQUIRE(answer.has_value());
  const auto back = read<Endpoint>(*answer);
  REQUIRE(back.has_value());
  CHECK(back->from == to);
  CHECK(back->to == from);
  CHECK_EQ(back->segment.flags, tcp::flag::rst);
  CHECK(back->segment.sequence == tcp::seq{77});

  bytes small(room.size() - 1);
  CHECK(why(tcp::write_packet(small, out, from, to)) == ip::error::no_room);
}

template <class Endpoint>
void refused(const Endpoint& from, const Endpoint& to) {
  tcp::segment out;
  out.flags = tcp::flag::ack;
  bytes room(head<Endpoint> + 20);
  REQUIRE(tcp::write_packet(room, out, from, to).has_value());
  std::byte* const segment = room.data() + head<Endpoint>;
  segment[15] ^= std::byte{1};
  CHECK(why(read<Endpoint>(room)) == ip::error::bad_checksum);
  CHECK(read<Endpoint>(room, verify::no).has_value());
  segment[12] = std::byte{0x40}; // 16 bytes of header
  CHECK(why(read<Endpoint>(room, verify::no)) == ip::error::bad_header_length);
  segment[12] = std::byte{0x60}; // 24, of which 20 are there
  CHECK(why(read<Endpoint>(room, verify::no)) == ip::error::bad_header_length);
  bytes other(100);
  const auto cut = ip::write_packet(other, ip::proto::tcp, bytes(19), from.address(), to.address());
  REQUIRE(cut.has_value());
  CHECK(why(read<Endpoint>(*cut)) == ip::error::truncated);
  const auto udp = ip::write_packet(other, ip::proto::udp, bytes(20), from.address(), to.address());
  REQUIRE(udp.has_value());
  CHECK(why(read<Endpoint>(*udp)) == ip::error::other_protocol);
}

template <class Endpoint>
void overlaps(const Endpoint& from, const Endpoint& to, offload device) {
  bool ok = true;
  for (const std::size_t size : {1u, 16u, 33u, 200u}) {
    const bytes data = pattern(size, 5);
    for (std::size_t at = 0; at <= 100; ++at) {
      bytes room(size + 100);
      std::ranges::copy(data, room.begin() + static_cast<std::ptrdiff_t>(at));
      tcp::segment out;
      out.flags = tcp::flag::ack;
      out.payload = std::span(room).subspan(at, size);
      const auto sent = tcp::write_packet(room, out, from, to, {.offload = device});
      REQUIRE(sent.has_value());
      const auto got = read<Endpoint>(*sent, device == offload::yes ? verify::no : verify::yes);
      ok &= got.has_value() && std::ranges::equal(got->segment.payload, data);
    }
  }
  CHECK(ok);
}

template <class Endpoint>
void device_finishes(const Endpoint& from, const Endpoint& to) {
  const bytes data = pattern(33, 5);
  tcp::segment out;
  out.flags = tcp::flag::ack;
  out.payload = data;
  bytes room(100);
  const auto sent = tcp::write_packet(room, out, from, to, {.offload = offload::yes});
  REQUIRE(sent.has_value());
  CHECK(why(read<Endpoint>(*sent)) == ip::error::bad_checksum);
  const auto segment = sent->subspan(head<Endpoint>);
  store_be16(segment.data() + 16, ip::checksum(segment)); // as the device does
  CHECK(read<Endpoint>(*sent).has_value());
}

// Two connections that talk only through whole packets.
template <class Endpoint>
void a_connection(const Endpoint& me, const Endpoint& peer, offload device) {
  bytes memory(4 * 8192);
  const auto part = [&](std::size_t i) { return std::span(memory).subspan(i * 8192, 8192); };
  tcp::connection client;
  tcp::limited_connection server;
  client.reset(part(0), part(1), test_config());
  server.reset(part(2), part(3), test_config());
  instant now{};
  client.open_active(random::key{1, 2}, me, peer, now);
  const bytes data = pattern(3001, 1);
  bytes got, room(1500);
  bool listening = true;
  CHECK_EQ(client.write(data), data.size());
  for (int i = 0; i < 40; ++i) {
    now = now + milliseconds(300);
    client.on_timer(now);
    server.on_timer(now);
    while (const auto out = client.next_output(now)) {
      const auto sent = tcp::write_packet(room, client, *out, me, peer, {.offload = device});
      REQUIRE(sent.has_value());
      const auto in = read<Endpoint>(*sent, device == offload::yes ? verify::no : verify::yes);
      REQUIRE(in.has_value());
      if (std::exchange(listening, false))
        server.open_passive(in->segment, random::key{3, 4}, in->to, in->from, now);
      else
        server.on_segment(in->segment, now);
    }
    std::byte chunk[700];
    while (const std::size_t n = server.read(chunk))
      got.insert(got.end(), chunk, chunk + n);
    while (const auto out = server.next_output(now)) {
      const auto sent = tcp::write_packet(room, server, *out, peer, me, {.offload = device});
      REQUIRE(sent.has_value());
      const auto in = read<Endpoint>(*sent, device == offload::yes ? verify::no : verify::yes);
      REQUIRE(in.has_value());
      client.on_segment(in->segment, now);
    }
  }
  CHECK(got == data);
}

// A server that says it is done, and a visitor. The harness has no limited connection, so this
// one talks to a plain connection step by step, a tenth of a second at a time.
struct visit {
  bytes memory = bytes(4 * 4096);
  tcp::connection visitor;
  tcp::limited_connection server;
  instant now{};

  explicit visit(const tcp::config& cfg = test_config()) {
    const auto part = [&](std::size_t i) { return std::span(memory).subspan(i * 4096, 4096); };
    visitor.reset(part(0), part(1), cfg);
    server.reset(part(2), part(3), cfg);
    visitor.open_active({1000}, now, 0);
    const auto syn = visitor.next_output(now);
    REQUIRE(syn.has_value());
    server.open_passive(syn->seg, {5000}, now, 0);
    run(1);
    REQUIRE(server.current() == tcp::state::established);
  }
  // `cut`: nothing gets through.
  void run(int tenths, bool cut = false) {
    for (int i = 0; i < tenths; ++i) {
      now = now + milliseconds(100);
      visitor.on_timer(now);
      server.on_timer(now);
      for (int turn = 0; turn < 4; ++turn) {
        carry(visitor, server, cut);
        carry(server, visitor, cut);
      }
    }
  }
  template <class From, class To>
  void carry(From& from, To& to, bool cut) {
    while (auto out = from.next_output(now)) {
      bytes data(out->payload_length);
      from.copy_payload(*out, data);
      out->seg.payload = data;
      if (!cut)
        to.on_segment(out->seg, now);
    }
  }
};
} // namespace

// --- whole packets -----------------------------------------------------------------------------

TEST_CASE("tcp: a segment is written and read as a whole packet, and refused over itself") {
  there_and_back(a4, b4);
  there_and_back(a6, b6);
}

TEST_CASE("tcp: a packet that holds no good segment is refused with its own error") {
  refused(a4, b4);
  refused(a6, b6);
}

TEST_CASE("tcp: data that lies in the room already is moved before the headers are written") {
  overlaps(a4, b4, offload::no);
  overlaps(a6, b6, offload::no);
  overlaps(a4, b4, offload::yes);
  overlaps(a6, b6, offload::yes);
}

TEST_CASE("tcp: with offload::yes the checksum field holds what a device goes on from") {
  device_finishes(a4, b4);
  device_finishes(a6, b6);
}

#if VTR_TCP_ECN
TEST_CASE("tcp: a segment's ECN bits travel in the IP header, and the other six are the caller's") {
  const auto check = [](const auto& from, const auto& to) {
    using endpoint = std::remove_cvref_t<decltype(from)>;
    for (std::uint8_t mark = 0; mark < 4; ++mark) {
      tcp::segment out;
      out.flags = tcp::flag::ack;
      out.ecn = mark;
      bytes room(100);
      const auto sent = tcp::write_packet(room, out, from, to, {.tos = 0xbb});
      REQUIRE(sent.has_value());
      CHECK_EQ(tos_of(*sent, from), 0xb8 | mark);
      const auto got = read<endpoint>(*sent);
      REQUIRE(got.has_value());
      CHECK_EQ(got->segment.ecn, mark);
    }
  };
  check(a4, b4);
  check(a6, b6);
}
#else
TEST_CASE("tcp: without ECN the IP header's two bits are zero, and the other six the caller's") {
  tcp::segment out;
  out.flags = tcp::flag::ack;
  bytes room(100);
  const auto four = tcp::write_packet(room, out, a4, b4, {.tos = 0xbb});
  REQUIRE(four.has_value());
  CHECK_EQ(tos_of(*four, a4), 0xb8);
  const auto six = tcp::write_packet(room, out, a6, b6, {.tos = 0xbb});
  REQUIRE(six.has_value());
  CHECK_EQ(tos_of(*six, a6), 0xb8);
}
#endif

TEST_CASE("tcp: two connections talk through whole packets, with and without a device's help") {
  a_connection(a4, b4, offload::no);
  a_connection(a6, b6, offload::no);
  a_connection(a4, b4, offload::yes);
  a_connection(a6, b6, offload::yes);
}

TEST_CASE("tcp: output that finds no room is taken back and sent again at once") {
  bytes memory(2 * 4096), room(1500);
  tcp::connection client;
  client.reset(std::span(memory).first(4096), std::span(memory).last(4096), test_config());
  client.open_active(random::key{1, 2}, a4, b4, {});
  const auto out = client.next_output({});
  REQUIRE(out.has_value());
  CHECK(why(tcp::write_packet(std::span(room).first(39), client, *out, a4, b4)) ==
        ip::error::no_room);
  client.not_sent(*out);
  const auto again = client.next_output({});
  REQUIRE(again.has_value());
  CHECK(again->seg.sequence == out->seg.sequence);
  CHECK(tcp::write_packet(room, client, *again, a4, b4).has_value());
}

TEST_CASE("tcp: refusal is the reset of RFC 9293 3.10.7.1, and never answers one") {
  tcp::segment in;
  in.source_port = 40000;
  in.destination_port = 80;
  in.sequence = {100};
  in.flags = tcp::flag::syn;
  auto no = tcp::refusal(in);
  REQUIRE(no.has_value());
  CHECK_EQ(no->source_port, 80);
  CHECK_EQ(no->destination_port, 40000);
  CHECK_EQ(no->flags, tcp::flag::rst | tcp::flag::ack);
  CHECK(no->sequence == tcp::seq{0});
  CHECK(no->acknowledgment == tcp::seq{101}); // the SYN counts as one
  in.flags = tcp::flag::ack;
  in.acknowledgment = {5000};
  no = tcp::refusal(in);
  REQUIRE(no.has_value());
  CHECK_EQ(no->flags, tcp::flag::rst);
  CHECK(no->sequence == tcp::seq{5000});
  in.flags = tcp::flag::rst | tcp::flag::ack;
  CHECK(!tcp::refusal(in).has_value());
}

TEST_CASE("tcp: a segment opens a connection if it is a SYN and nothing but ECN is asked with it") {
  const auto opens = [](std::uint8_t flags) {
    tcp::segment in;
    in.flags = flags;
    return in.opens();
  };
  namespace f = tcp::flag;
  CHECK(opens(f::syn));
  CHECK(opens(f::syn | f::ece | f::cwr));
  CHECK(!opens(f::syn | f::ack));
  CHECK(!opens(f::syn | f::rst));
  CHECK(!opens(f::syn | f::fin));
  CHECK(!opens(f::ack));
  CHECK(!opens(0));
}

// --- the first numbers -------------------------------------------------------------------------

TEST_CASE("tcp: first numbers depend on each end, the secret, and a clock of 4 microseconds") {
  const random::key secret{1, 2};
  const instant now = instant{} + seconds(3);
  const auto check = [&](const auto& me, const auto& peer) {
    using endpoint = std::remove_cvref_t<decltype(me)>;
    const auto n = tcp::make_first_numbers(secret, me, peer, now);
    CHECK(tcp::make_first_numbers(secret, me, peer, now).iss == n.iss);
    // The clock moves the sequence number alone.
    const auto later = tcp::make_first_numbers(secret, me, peer, now + seconds(1));
    CHECK_EQ(later.iss - n.iss, 250'000);
    CHECK_EQ(later.ts_offset, n.ts_offset);
    const endpoint other_me{me.address(), static_cast<std::uint16_t>(me.port() + 1)};
    const endpoint other_peer{peer.address(), static_cast<std::uint16_t>(peer.port() + 1)};
    for (const auto& m :
         {tcp::make_first_numbers(secret, other_me, peer, now),
          tcp::make_first_numbers(secret, me, other_peer, now),
          tcp::make_first_numbers(secret, peer, me, now),
          tcp::make_first_numbers(secret, endpoint{peer.address(), me.port()}, peer, now),
          tcp::make_first_numbers(secret, me, endpoint{me.address(), peer.port()}, now),
          tcp::make_first_numbers(random::key{1, 3}, me, peer, now)}) {
      CHECK(!(m.iss == n.iss));
      CHECK(m.ts_offset != n.ts_offset);
    }
  };
  check(a4, b4);
  check(a6, b6);
}

TEST_CASE("tcp: a connection opened with a secret starts at its first numbers") {
  bytes memory(2 * 4096);
  tcp::connection client;
  client.reset(std::span(memory).first(4096), std::span(memory).last(4096), test_config());
  const instant now = instant{} + seconds(3);
  client.open_active(random::key{1, 2}, a4, b4, now);
  const auto syn = client.next_output(now);
  REQUIRE(syn.has_value());
  CHECK(syn->seg.sequence == tcp::make_first_numbers({1, 2}, a4, b4, now).iss);
  tcp::connection server;
  bytes other(2 * 4096);
  server.reset(std::span(other).first(4096), std::span(other).last(4096), test_config());
  server.open_passive(syn->seg, random::key{3, 4}, b4, a4, now);
  const auto answer = server.next_output(now);
  REQUIRE(answer.has_value());
  CHECK(answer->seg.sequence == tcp::make_first_numbers({3, 4}, b4, a4, now).iss);
}

// --- a connection that ends by itself ------------------------------------------------------------

TEST_CASE("tcp: close sends what was written, and ends in the usual way when the visitor does") {
  visit v;
  const bytes page = pattern(2500, 1);
  CHECK_EQ(v.server.write(page), page.size());
  v.server.close(v.now, seconds(10));
  CHECK(v.server.closing());
  v.run(5);
  bytes got(4096);
  got.resize(v.visitor.read(got));
  CHECK(got == page);
  CHECK(v.visitor.eof());
  v.visitor.shutdown_write();
  v.run(5);
  CHECK(v.server.current() == tcp::state::time_wait);
  v.run(700); // the limit passes, and TIME-WAIT ends in its own time
  CHECK(v.server.finished());
  CHECK(!v.server.error().has_value());
}

TEST_CASE("tcp: a visitor that sends a byte now and then, forever, does not outlive the limit") {
  visit v;
  v.server.close(v.now, seconds(10));
  const instant start = v.now;
  const bytes one(1);
  while (!v.server.finished() && v.now < start + seconds(60)) {
    v.visitor.write(one);
    v.server.close(v.now, seconds(10)); // again and again, as at every packet
    CHECK_EQ(v.server.readable_bytes(), 0u);
    v.run(5);
  }
  CHECK(v.server.finished());
  CHECK(v.server.error() == errc::connection_aborted);
  CHECK(v.now - start >= seconds(10));
  CHECK(v.now - start <= seconds(11));
  v.run(1);
  CHECK(v.visitor.error().has_value()); // the reset reached it
}

TEST_CASE("tcp: a window that is full of what nobody reads does not hold a closing connection") {
  visit v;
  CHECK_EQ(v.visitor.write(bytes(4096)), 4096u);
  v.run(5);
  CHECK_EQ(v.server.readable_bytes(), 4096u);
  v.server.close(v.now, seconds(10));
  CHECK_EQ(v.server.readable_bytes(), 0u);
  for (int windows = 0; windows < 3; ++windows) { // more than the memory that close() emptied
    CHECK_EQ(v.visitor.write(bytes(4096)), 4096u);
    v.run(20);
  }
  v.visitor.shutdown_write();
  v.run(20);
  CHECK(v.server.current() == tcp::state::closed || v.server.current() == tcp::state::time_wait);
  CHECK(!v.server.error().has_value());
}

TEST_CASE("tcp: of several limits the earliest stands, whichever call set it") {
  const auto ends_after = [](auto&& set) {
    visit both;
    set(both);
    const instant start = both.now;
    CHECK(both.server.next_deadline() <= start + seconds(40));
    while (!both.server.finished() && both.now < start + seconds(60))
      both.run(1, true);
    return (both.now - start).count_ms() / 1000;
  };
  CHECK_EQ(ends_after([](visit& v) { v.server.give_up_at(v.now + seconds(20)); }), 20);
  CHECK_EQ(ends_after([](visit& v) {
             v.server.give_up_at(v.now + seconds(5));
             v.server.give_up_at(v.now + seconds(20));
           }),
           5);
  CHECK_EQ(ends_after([](visit& v) {
             v.server.close(v.now, seconds(20));
             v.server.close(v.now, seconds(5));
           }),
           5);
  CHECK_EQ(ends_after([](visit& v) {
             v.server.close(v.now, seconds(5));
             v.server.close(v.now, seconds(20));
           }),
           5);
  CHECK_EQ(ends_after([](visit& v) {
             v.server.give_up_at(v.now + seconds(5));
             v.server.close(v.now, seconds(20));
           }),
           5);
  CHECK_EQ(ends_after([](visit& v) {
             v.server.close(v.now, seconds(20));
             v.server.give_up_at(v.now + seconds(5));
           }),
           5);
}

TEST_CASE("tcp: reset takes the limit and the close back") {
  visit v;
  v.server.close(v.now, seconds(1));
  bytes memory(2 * 4096);
  v.server.reset(std::span(memory).first(4096), std::span(memory).last(4096), test_config());
  CHECK(!v.server.closing());
  CHECK(v.server.next_deadline() == instant::max());
  v.visitor.reset(std::span(v.memory).first(4096), std::span(v.memory).subspan(4096, 4096),
                  test_config());
  v.visitor.open_active({1000}, v.now, 0);
  const auto syn = v.visitor.next_output(v.now);
  REQUIRE(syn.has_value());
  v.server.open_passive(syn->seg, {5000}, v.now, 0);
  v.visitor.write(bytes(10));
  v.run(50); // past the old limit
  CHECK(v.server.current() == tcp::state::established);
  CHECK_EQ(v.server.readable_bytes(), 10u);
}

TEST_CASE("tcp: a limited connection costs at most two words more than a connection") {
  CHECK(sizeof(tcp::limited_connection) <=
        sizeof(tcp::connection) + sizeof(instant) + alignof(instant));
}
