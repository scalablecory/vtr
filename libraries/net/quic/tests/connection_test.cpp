// A client and a server connection end to end: the RFC 9001 A.2 Initial from the
// connection's own send path, handshakes, transfers with the write options, links with
// loss, duplication, reordering and corruption under fixed seeds, key updates, migration,
// idle timeout, closing, stateless reset, Version Negotiation and Retry.
#include <limits>
#include <memory>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/quic/testing/harness.hpp>
#include <vtr/testing/testing.hpp>

#include "decode.hpp"
#include "rfc9001_vectors.hpp"
#include "util.hpp"

using namespace vtr;
using namespace vtr::quic;
using namespace vtr::quic::testing;
using namespace quic_test;
namespace v = quic_test::rfc9001;

namespace {

// Entropy that gives the bytes it was made with, then a constant.
struct scripted_entropy {
  std::vector<std::byte> bytes;
  std::size_t at = 0;
  bool fill(std::span<std::byte> out) noexcept {
    for (auto& b : out)
      b = at < bytes.size() ? bytes[at++] : std::byte{0x11};
    return true;
  }
};

std::vector<std::byte> client_hello() {
  const auto f = hex(v::client_crypto_frame);
  return {f.begin() + 4, f.end()}; // type, offset and 2-byte length
}

eavesdropper app_eavesdropper(const fake_tls& tls, bool sender_writes, cipher_suite s) {
  eavesdropper e;
  REQUIRE(e.keys[2].install(s, tls.secret(level::application, sender_writes)));
  REQUIRE(e.keys[1].install(s, tls.secret(level::handshake, sender_writes)));
  return e;
}

} // namespace

TEST_CASE("rfc9001 A.2: after two PTOs the client's Initial is A.2's packet byte for byte") {
  scripted_entropy e{hex(v::dcid)};
  const std::array<std::byte, 32> key{};
  config cfg{.entropy = random::entropy_ref(e), .static_key = key};
  cfg.local_cid_length = 0; // A.2 has an empty Source Connection ID
  auto st = std::make_unique<storage>();
  connection c(st->memory());
  scripted_client tls(client_hello());
  instant now{1'000'000'000};
  REQUIRE(c.connect(cfg, tls, addr(2, 443), now));
  CHECK(same(c.original_dcid(), hex(v::dcid)));
  std::array<std::byte, 1500> out{};
  std::vector<std::vector<std::byte>> sent;
  for (int i = 0; i < 3; ++i) {
    if (i > 0) {
      now = c.next_timeout();
      c.on_timeout(now);
    }
    const auto d = c.send(out, now);
    REQUIRE(d.size == 1200); // 14.1: padded
    sent.emplace_back(out.begin(), out.begin() + static_cast<std::ptrdiff_t>(d.size));
    CHECK_EQ(c.send(out, now).size, 0u); // one probe per PTO
  }
  CHECK_EQ(c.statistics().pto_count, 2u);
  // Packet numbers 0, 1, 2 with the same CRYPTO frame; the third is A.2's.
  CHECK_EQ(to_hex(sent[2]), std::string(v::client_packet));
  CHECK(to_hex(sent[0]) != std::string(v::client_packet));
  // The PTO doubles each time (RFC 9002 6.2.1): 1 s initial timeout with no RTT sample.
  const auto pto3 = c.next_timeout() - now;
  CHECK(pto3 >= time::seconds(3));
}

TEST_CASE("rfc9001 A.2: a server opens A.2's packet and its TLS gets the ClientHello") {
  random::seeded_source e(5);
  const std::array<std::byte, 32> key{};
  config cfg{.entropy = random::entropy_ref(e), .static_key = key};
  auto st = std::make_unique<storage>();
  connection s(st->memory());
  collecting_server tls;
  connection* slots[] = {&s};
  endpoint ep(endpoint_config{.connection = cfg,
                              .tls = {&tls,
                                      +[](void* c, std::size_t) noexcept -> tls_session* {
                                        return static_cast<collecting_server*>(c);
                                      }}},
              slots);
  auto pkt = hex(v::client_packet);
  std::array<std::byte, 1500> reply{};
  instant now{1'000'000'000};
  const auto r = ep.receive(pkt, addr(1, 5000), now, reply);
  REQUIRE(r.accepted);
  CHECK(r.conn == &s);
  CHECK_EQ(r.reply, 0u);
  CHECK(same(tls.received[0], client_hello()));
  CHECK(same(s.original_dcid(), hex(v::dcid)));
  CHECK_EQ(s.statistics().packets_received, 1u);
  // Its Initial acknowledges packet 2, under the server Initial keys of A.1.
  std::array<std::byte, 1500> out{};
  const auto d = s.send(out, now);
  REQUIRE(d.size > 0);
  CHECK(d.size <= 3 * 1200); // 8.1
  CHECK(d.to == addr(1, 5000));
  eavesdropper ev;
  packet_key unused;
  initial_keys(hex(v::dcid), role::client, ev.keys[0], unused);
  const auto ps = ev.open(std::span(out.data(), d.size));
  REQUIRE(ps.size() == 1);
  CHECK(ps[0].type == packet_type::initial);
  const auto fs = ps[0].frames();
  REQUIRE(!fs.empty());
  CHECK(fs[0].type == frame_type::ack);
  CHECK_EQ(fs[0].acks.largest(), 2u);
}

TEST_CASE("quic handshake: client and server confirm over a clean link") {
  harness h;
  REQUIRE(h.handshake());
  CHECK(h.client.state() == conn_state::established);
  CHECK(h.server.state() == conn_state::established);
  CHECK(h.server.address_validated());
  bool connected = false;
  for (const auto& e : h.events(h.client))
    connected |= e.kind == event_kind::connected;
  CHECK(connected);
  connected = false;
  for (const auto& e : h.events(h.server))
    connected |= e.kind == event_kind::connected;
  CHECK(connected);
  // The transport parameters crossed: each side sees the other's limits.
  CHECK_EQ(h.client.peer_parameters().initial_max_data, h.scfg->max_data);
  CHECK_EQ(h.server.peer_parameters().initial_max_streams_bidi, h.ccfg->max_streams_bidi);
  CHECK(h.client.peer_parameters().has_original_dcid);
  CHECK(h.client.peer_parameters().original_dcid == h.client.original_dcid());
  // An RTT sample of about the round trip (20 ms on this link).
  CHECK(h.client.rtt().has_sample());
  CHECK(h.client.rtt().min() >= time::milliseconds(20));
  CHECK(h.client.rtt().min() < time::milliseconds(30));
  // The Initial and Handshake keys are gone (4.9): no more long headers.
  h.record = true;
  auto id = h.client.open_stream(stream_kind::bidi);
  REQUIRE(id.has_value());
  const auto ping = hex("68656c6c6f");
  REQUIRE(h.client.write(*id, ping, io::flush).has_value());
  h.flush();
  for (const auto& [d, bytes] : h.log)
    CHECK(!is_long_header(bytes[0]));
  // Every Initial the client sent was 1200 bytes or more (14.1): checked in a replay.
}

TEST_CASE("quic handshake: every client datagram with an Initial is padded to 1200 bytes") {
  harness h;
  h.record = true;
  REQUIRE(h.handshake());
  std::size_t initials = 0;
  for (const auto& [d, bytes] : h.log) {
    if (d != dir::to_server || !is_long_header(bytes[0]))
      continue;
    header hd;
    REQUIRE(parse_header(bytes, 8, hd) == header_status::ok);
    if (hd.type == packet_type::initial) {
      ++initials;
      CHECK(bytes.size() >= 1200);
    }
  }
  CHECK(initials >= 1);
}

TEST_CASE("quic parameters: the receive limit goes as max_udp_payload_size, else the send "
          "size") {
  harness h;
  h.scfg->max_udp_payload_size = 2048;
  h.reconfigure_server();
  REQUIRE(h.handshake());
  CHECK_EQ(h.client.peer_parameters().max_udp_payload_size, 2048u);
  CHECK_EQ(h.server.peer_parameters().max_udp_payload_size, h.ccfg->max_datagram_size);
  CHECK_EQ(h.ccfg->max_udp_payload_size, 0u);
}

TEST_CASE("quic parameters: a receive limit under the send size or past 65527 is refused") {
  struct trial {
    std::size_t limit;
    bool starts;
  };
  // The send size is 1200: the last values inside and the first outside, each way.
  for (const trial t : {trial{1199, false}, trial{1200, true}, trial{65527, true},
                        trial{65528, false}, trial{0, true}}) {
    harness h;
    REQUIRE(h.ccfg->max_datagram_size == 1200);
    h.ccfg->max_udp_payload_size = t.limit;
    CHECK_EQ(h.start(), t.starts);
  }
}

TEST_CASE("quic streams: a 100 KB transfer each way with FIN, over a clean link") {
  harness h;
  REQUIRE(h.handshake());
  const auto id = h.client.open_stream(stream_kind::bidi);
  REQUIRE(id.has_value());
  CHECK_EQ(*id, 0u);
  transfer up{h.client, h.server, *id, pattern(100'000, 1)};
  transfer down{h.server, h.client, *id, pattern(100'000, 2)};
  REQUIRE(h.run_until([&] {
    up.pump();
    down.pump();
    return up.fin && down.fin;
  }));
  CHECK(up.got == up.data);
  CHECK(down.got == down.data);
  // The stream is gone on both sides once everything is acknowledged and read.
  REQUIRE(h.run_until(
      [&] { return h.client.writable(*id) == 0 && !h.client.write(*id, {}).has_value(); },
      time::seconds(5)));
  CHECK_EQ(h.client.statistics().lost_packets, 0u);
}

namespace {
constexpr std::uint32_t own_ring = 8192, large_ring = 32768;

// Streams that send from 8 KiB. The receive rings, which are the peer's credit, are larger:
// only the send ring limits what is on its way.
struct small_sender : connection_storage<16, 65536, 4096, 64> {
  connection_memory memory() noexcept {
    const connection_memory laid_out = connection_storage::memory();
    for (auto& s : laid_out.streams)
      s.tx.reset(s.tx.mem, own_ring);
    return laid_out;
  }
};

// A client whose streams borrow from `rings`.
struct lender {
  explicit lender(std::uint32_t ring = large_ring, harness_options options = {})
      : rings(ring), net(std::move(options)) {
    net.ccfg->send_rings = &rings;
  }
  // Sends `size` bytes on a stream of its own. The most that was on its way at once, or 0 if
  // they did not arrive as they were sent.
  std::uint64_t send(std::size_t size) {
    const auto id = net.client.open_stream(stream_kind::uni);
    if (!id)
      return 0;
    transfer up{net.client, net.server, *id, pattern(size, 7)};
    std::uint64_t most = 0;
    const bool arrived = net.run_until([&] {
      up.pump();
      most = std::max(most, net.client.congestion().in_flight());
      return up.fin;
    });
    return arrived && up.got == up.data ? most : 0;
  }
  [[nodiscard]] std::size_t lent() const { return rings.stats().live_bytes; }

  paged_buffer_pool<> rings; // outlives the harness, whose storage holds what is lent
  basic_harness<small_sender> net;
};
constexpr std::uint64_t with_overhead(std::uint64_t bytes) { return bytes + bytes / 4; }
} // namespace

TEST_CASE("quic streams: a long one goes on in a larger ring, and gives it back at its end") {
  lender from;
  REQUIRE(from.net.handshake());
  const std::uint64_t whole_ring = from.send(own_ring); // nothing waits for room
  CHECK(whole_ring != 0);
  CHECK(whole_ring < with_overhead(own_ring));
  CHECK_EQ(from.rings.stats().high_water_live, 0u);
  for (int i = 0; i < 2; ++i) { // the second stream takes the first one's slot
    const std::uint64_t most = from.send(200'000);
    CHECK(most > large_ring);
    CHECK(most < with_overhead(large_ring));
    CHECK(from.net.run_until([&] { return from.lent() == 0; }, time::seconds(5)));
  }
  CHECK_EQ(from.rings.stats().high_water_live, std::size_t{large_ring});
}

TEST_CASE("quic streams: a larger ring goes only to the stream that its own holds back") {
  constexpr std::size_t packet = 200;
  paged_buffer_pool<> rings(large_ring);
  std::array<std::byte, 1000> ring{};
  quic::detail::stream_slot stream;
  stream.tx.reset(ring.data(), ring.size());
  const auto data = pattern(2 * ring.size(), 3);
  const auto first = std::span(data).first(ring.size()), second = std::span(data).last(ring.size());
  CHECK_EQ(stream.tx.write(first), ring.size());
  stream.tx.sent(0, ring.size(), false);
  stream.grow(rings, packet);
  CHECK(stream.lent.empty()); // nothing is acknowledged: a short stream looks like this too
  REQUIRE(stream.tx.on_ack(0, ring.size()));
  CHECK_EQ(stream.tx.write(second), ring.size());
  stream.tx.sent(ring.size(), ring.size() - packet, false);
  stream.grow(rings, packet);
  CHECK(stream.lent.empty()); // a packet still waits: something else holds it back
  stream.tx.sent(2 * ring.size() - packet, packet, false);
  stream.grow(rings, packet);
  CHECK(!stream.lent.empty());
  std::vector<std::byte> kept(second.size());
  stream.tx.copy_out(ring.size(), kept);
  CHECK(std::ranges::equal(kept, second));
}

TEST_CASE("quic streams: the bytes on their way when the ring grows are sent again if lost") {
  for (const std::uint64_t seed : {1, 2, 3, 4, 5, 6}) {
    lender from(large_ring, {.seed = seed, .link = {.loss = 0.1, .reorder = 0.2}});
    REQUIRE(from.net.handshake());
    CHECK(from.send(200'000) != 0);
    CHECK_EQ(from.rings.stats().high_water_live, std::size_t{large_ring});
  }
}

TEST_CASE("quic streams: a pool without a larger ring leaves a stream its own") {
  lender same(own_ring);
  REQUIRE(same.net.handshake());
  const std::uint64_t most = same.send(100'000);
  CHECK(most != 0);
  CHECK(most < with_overhead(own_ring));
  CHECK_EQ(same.lent(), 0u);
  // A pool with nothing to lend: the harness's client asks it, and goes on.
  std::array<std::byte, buffer_pool::memory_required(large_ring, 0)> no_buffers{};
  buffer_pool dry(no_buffers, large_ring, 0);
  lender none;
  none.net.ccfg->send_rings = &dry;
  REQUIRE(none.net.handshake());
  CHECK(none.send(100'000) != 0);
  CHECK(dry.stats().acquire_failures > 0);
}

TEST_CASE("quic streams: a connection that is reset gives the lent rings back, and goes on in "
          "its own") {
  lender from;
  REQUIRE(from.net.handshake());
  const auto id = from.net.client.open_stream(stream_kind::uni);
  REQUIRE(id.has_value());
  transfer up{from.net.client, from.net.server, *id, pattern(200'000, 7)};
  REQUIRE(from.net.run_until([&] {
    up.pump();
    return from.lent() != 0;
  }));
  from.net.client.reset();
  CHECK_EQ(from.lent(), 0u);
  const auto& slots = from.net.cs.front().streams;
  CHECK(std::ranges::all_of(slots, [](const auto& s) { return s.tx.cap == own_ring; }));
}

TEST_CASE("quic write modes: a small write that names no mode goes at the next turn") {
  harness h;
  REQUIRE(h.handshake());
  const auto id = *h.client.open_stream(stream_kind::uni);
  REQUIRE(h.client.write(id, pattern(100, 3)).value() == 100);
  std::byte got[200]; // no write follows
  bool fin = false;
  std::size_t count = 0;
  const auto came = [&] { return (count += h.server.read(id, got, fin).value_or(0)) != 0; };
  CHECK(h.run_until(came, time::seconds(1)));
  CHECK_EQ(count, 100u);
  CHECK(!fin);
}

TEST_CASE("quic write modes: io::end puts FIN on the last STREAM frame") {
  harness h;
  REQUIRE(h.handshake());
  auto ev = app_eavesdropper(h.ctls, true, cipher_suite::aes128_gcm_sha256);
  std::vector<opened_packet> seen;
  h.tap = [&](dir d, std::vector<std::byte>& b) {
    if (d == dir::to_server)
      for (auto& p : ev.open(b))
        seen.push_back(std::move(p));
    return true;
  };
  const auto id = *h.client.open_stream(stream_kind::uni);
  // io::more: a small write waits for more (a packet's worth) and is not sent.
  const auto first = pattern(100, 3);
  REQUIRE(h.client.write(id, first, io::more).value() == 100);
  h.flush();
  for (const auto& p : seen)
    CHECK(!p.has(frame_type::stream));
  // Not even when another stream's flush builds a packet with room for it.
  const auto other = *h.client.open_stream(stream_kind::uni);
  REQUIRE(h.client.write(other, pattern(10, 6), io::flush).value() == 10);
  h.flush();
  bool other_sent = false;
  for (const auto& p : seen)
    for (const auto& f : p.frames()) {
      CHECK(!(f.type == frame_type::stream && f.stream == id));
      other_sent = other_sent || (f.type == frame_type::stream && f.stream == other);
    }
  CHECK(other_sent);
  // With io::end: both writes leave in one STREAM frame with FIN.
  const auto second = pattern(100, 4);
  REQUIRE(h.client.write(id, second, io::flush | io::end).value() == 100);
  seen.clear();
  h.flush();
  std::size_t stream_frames = 0;
  for (const auto& p : seen)
    for (const auto& f : p.frames())
      if (f.type == frame_type::stream && f.stream == id) {
        ++stream_frames;
        CHECK_EQ(f.offset, 0u);
        CHECK_EQ(f.data.size(), 200u);
        CHECK(f.fin);
      }
  CHECK_EQ(stream_frames, 1u);
  // A write after the shutdown fails.
  CHECK(h.client.write(id, first).error() == stream_error::finished);

  // 5000 bytes with io::end: as few packets as fit (5 of 1200 bytes),
  // FIN on the last frame, no FIN-only frame.
  const auto id2 = *h.client.open_stream(stream_kind::uni);
  const auto big = pattern(5000, 5);
  REQUIRE(h.client.write(id2, big, io::flush | io::end).value() == 5000);
  seen.clear();
  h.flush();
  std::size_t packets = 0, fins = 0, bytes = 0;
  std::uint64_t fin_end = 0;
  for (const auto& p : seen) {
    bool any = false;
    for (const auto& f : p.frames())
      if (f.type == frame_type::stream && f.stream == id2) {
        any = true;
        bytes += f.data.size();
        if (f.fin) {
          ++fins;
          fin_end = f.offset + f.data.size();
          CHECK(!f.data.empty());
        }
      }
    packets += any;
  }
  CHECK_EQ(bytes, 5000u);
  CHECK_EQ(fins, 1u);
  CHECK_EQ(fin_end, 5000u);
  CHECK_EQ(packets, 5u);

  // flush without shutdown: sent now, no FIN.
  const auto id3 = *h.client.open_stream(stream_kind::uni);
  REQUIRE(h.client.write(id3, first, io::flush).value() == 100);
  seen.clear();
  h.flush();
  std::size_t n3 = 0;
  for (const auto& p : seen)
    for (const auto& f : p.frames())
      if (f.type == frame_type::stream && f.stream == id3) {
        ++n3;
        CHECK(!f.fin);
        CHECK_EQ(f.data.size(), 100u);
      }
  CHECK_EQ(n3, 1u);
  // An empty write with io::end later sends a FIN-only frame.
  REQUIRE(h.client.write(id3, {}, io::flush | io::end).value() == 0);
  seen.clear();
  h.flush();
  std::size_t fin_only = 0;
  for (const auto& p : seen)
    for (const auto& f : p.frames())
      if (f.type == frame_type::stream && f.stream == id3 && f.fin && f.data.empty() &&
          f.offset == 100)
        ++fin_only;
  CHECK_EQ(fin_only, 1u);
  // The server reads all three streams to their ends.
  std::vector<std::byte> got;
  REQUIRE(h.run_until([&] {
    std::array<std::byte, 8192> b{};
    bool fin = false;
    auto r = h.server.read(id2, b, fin);
    if (r)
      got.insert(got.end(), b.begin(), b.begin() + static_cast<std::ptrdiff_t>(*r));
    return fin;
  }));
  CHECK(got == big);
}

TEST_CASE("quic lossy link: handshakes and transfers complete under fixed seeds") {
  // Loss, duplication, reordering and corruption together; each seed is a different
  // schedule, the same on every run. (Load on the shared machine was ~36 when the
  // timeouts were set; the test runs in virtual time.)
  for (std::uint64_t seed = 1; seed <= 12; ++seed) {
    harness_options o;
    o.seed = seed;
    o.link = {.loss = 0.1,
              .duplicate = 0.05,
              .reorder = 0.2,
              .corrupt = 0.03,
              .latency = time::milliseconds(15)};
    o.client_tls.seed = static_cast<std::uint8_t>(seed);
    o.server_tls.seed = static_cast<std::uint8_t>(seed + 100);
    harness h(o);
    REQUIRE(h.handshake(time::seconds(120)));
    const auto id = h.client.open_stream(stream_kind::bidi);
    REQUIRE(id.has_value());
    transfer up{h.client, h.server, *id, pattern(40'000, static_cast<std::uint8_t>(seed))};
    transfer down{h.server, h.client, *id, pattern(30'000, static_cast<std::uint8_t>(seed + 1))};
    const bool done = h.run_until(
        [&] {
          up.pump();
          down.pump();
          return up.fin && down.fin;
        },
        time::seconds(300));
    CHECK(done);
    CHECK(up.got == up.data);
    CHECK(down.got == down.data);
    CHECK(h.client.state() == conn_state::established);
    CHECK(h.server.state() == conn_state::established);
    // Corrupted packets fail authentication and are dropped, not processed.
    CHECK(h.client.statistics().decrypt_failures + h.server.statistics().decrypt_failures +
              h.client.statistics().malformed + h.server.statistics().malformed >
          0);
  }
}

TEST_CASE("quic lossy link: heavy loss (30%) still completes, with retransmissions") {
  harness_options o;
  o.seed = 77;
  o.link = {.loss = 0.3, .latency = time::milliseconds(20)};
  harness h(o);
  REQUIRE(h.handshake(time::seconds(300)));
  const auto id = *h.client.open_stream(stream_kind::uni);
  transfer up{h.client, h.server, id, pattern(60'000, 9)};
  CHECK(h.run_until([&] { return up.pump(); }, time::seconds(600)));
  CHECK(up.got == up.data);
  CHECK(h.client.statistics().lost_packets > 0);
  CHECK(h.client.statistics().retransmitted_bytes > 0);
  // NewReno backed off.
  CHECK(h.client.congestion().ssthresh() != ~std::uint64_t{0});
}

TEST_CASE("quic flow control: small windows, many window updates, data intact") {
  harness h;
  h.scfg->max_data = 3000; // the connection window, opened as the server reads
  h.reconfigure_server();
  REQUIRE(h.handshake());
  const auto id = *h.client.open_stream(stream_kind::uni);
  transfer up{h.client, h.server, id, pattern(50'000, 11)};
  std::size_t read_rounds = 0;
  REQUIRE(h.run_until([&] {
    ++read_rounds;
    return up.pump();
  }));
  CHECK(up.got == up.data);
}

TEST_CASE("quic stream limits: opening beyond the peer's MAX_STREAMS fails until credit") {
  harness h;
  h.scfg->max_streams_bidi = 2;
  h.scfg->max_streams_uni = 1;
  h.reconfigure_server();
  REQUIRE(h.handshake());
  const auto a = h.client.open_stream(stream_kind::bidi);
  const auto b = h.client.open_stream(stream_kind::bidi);
  REQUIRE(a.has_value());
  REQUIRE(b.has_value());
  // STREAMS_BLOCKED goes once per limit (19.14), however often the application asks.
  auto ev = app_eavesdropper(h.ctls, true, cipher_suite::aes128_gcm_sha256);
  std::size_t blocked = 0;
  h.tap = [&](dir d, std::vector<std::byte>& bytes) {
    if (d == dir::to_server)
      for (const auto& p : ev.open(bytes))
        for (const auto& f : p.frames())
          blocked += f.type == frame_type::streams_blocked_bidi;
    return true;
  };
  for (int i = 0; i < 5; ++i) {
    CHECK(h.client.open_stream(stream_kind::bidi).error() == stream_error::limit);
    h.flush();
  }
  CHECK_EQ(blocked, 1u);
  // Finish stream a both ways: the server frees it and sends MAX_STREAMS.
  REQUIRE(h.client.write(*a, hex("01"), io::flush | io::end).has_value());
  REQUIRE(h.run_until([&] {
    std::array<std::byte, 16> buf{};
    bool fin = false;
    (void)h.server.read(*a, buf, fin);
    if (fin)
      (void)h.server.write(*a, {}, io::flush | io::end);
    bool cfin = false;
    (void)h.client.read(*a, buf, cfin);
    return h.client.open_stream(stream_kind::bidi).has_value();
  }));
}

TEST_CASE("quic streams: RESET_STREAM and STOP_SENDING reach the peer as events") {
  harness h;
  REQUIRE(h.handshake());
  const auto id = *h.client.open_stream(stream_kind::bidi);
  REQUIRE(h.client.write(id, pattern(500), io::flush).has_value());
  REQUIRE(h.run_until([&] {
    for (const auto& e : h.events(h.server))
      if (e.kind == event_kind::stream_opened && e.stream == id)
        return true;
    return false;
  }));
  REQUIRE(h.client.reset_stream(id, 42).has_value());
  bool reset = false;
  REQUIRE(h.run_until([&] {
    for (const auto& e : h.events(h.server))
      if (e.kind == event_kind::stream_reset && e.stream == id) {
        reset = true;
        CHECK_EQ(e.code, 42u);
      }
    return reset;
  }));
  std::array<std::byte, 16> buf{};
  bool fin = false;
  CHECK(h.server.read(id, buf, fin).error() == stream_error::reset);
  // STOP_SENDING from the server: the client answers with RESET_STREAM (3.5) and reports
  // the event.
  const auto id2 = *h.client.open_stream(stream_kind::bidi);
  REQUIRE(h.client.write(id2, pattern(10), io::flush).has_value());
  REQUIRE(h.run_until([&] {
    for (const auto& e : h.events(h.server))
      if (e.kind == event_kind::stream_opened && e.stream == id2)
        return true;
    return false;
  }));
  REQUIRE(h.server.stop_sending(id2, 9).has_value());
  bool stop = false;
  REQUIRE(h.run_until([&] {
    for (const auto& e : h.events(h.client))
      if (e.kind == event_kind::stop_sending && e.stream == id2) {
        stop = true;
        CHECK_EQ(e.code, 9u);
      }
    return stop;
  }));
  CHECK(h.client.write(id2, pattern(10)).error() == stream_error::reset);
}

TEST_CASE("quic key update: initiated by either side, by interval, transfers continue") {
  harness h;
  h.ccfg->key_update_interval = 25;
  REQUIRE(h.handshake());
  const bool phase0 = h.client.key_phase();
  REQUIRE(h.server.update_keys());
  CHECK(!h.server.update_keys()); // not again before an ACK in the new phase (6.5)
  const auto id = *h.client.open_stream(stream_kind::bidi);
  transfer up{h.client, h.server, id, pattern(80'000, 13)};
  transfer down{h.server, h.client, id, pattern(40'000, 14)};
  REQUIRE(h.run_until([&] {
    up.pump();
    down.pump();
    return up.fin && down.fin;
  }));
  CHECK(up.got == up.data);
  CHECK(down.got == down.data);
  CHECK(h.server.statistics().key_updates >= 1);
  CHECK(h.client.statistics().key_updates >= 2);
  (void)phase0;
  CHECK(h.client.state() == conn_state::established);
}

TEST_CASE(
    "quic key update: the confidentiality limit forces an update before it is reached (6.6)") {
  harness h;
  h.ccfg->confidentiality_limit = 20; // lowered so the test reaches it
  REQUIRE(h.handshake());
  const auto id = *h.client.open_stream(stream_kind::uni);
  transfer up{h.client, h.server, id, pattern(60'000, 23)};
  REQUIRE(h.run_until([&] { return up.pump(); }));
  CHECK(up.got == up.data);
  // About 55 packets at 20 per key: at least two updates, and the connection lives on.
  CHECK(h.client.statistics().key_updates >= 2);
  CHECK(h.client.state() == conn_state::established);
}

TEST_CASE("quic migration: the client moves to a new local address; the server follows") {
  harness h;
  REQUIRE(h.handshake());
  const auto id = *h.client.open_stream(stream_kind::bidi);
  transfer up{h.client, h.server, id, pattern(30'000, 15)};
  bool moved = false;
  REQUIRE(h.run_until([&] {
    up.pump();
    if (!moved && up.got.size() > 5000) {
      REQUIRE(h.client.migrate(1));
      moved = true;
    }
    return up.fin;
  }));
  CHECK(up.got == up.data);
  REQUIRE(h.run_until(
      [&] { return h.client.local_path() == 1 && h.server.peer_address() == h.client_addr[1]; },
      time::seconds(10)));
  CHECK(h.client.statistics().paths_validated >= 1);
  CHECK(h.server.statistics().migrations >= 1);
  bool migrated = false;
  for (const auto& e : h.events(h.server))
    migrated |= e.kind == event_kind::migrated;
  CHECK(migrated);
}

TEST_CASE("quic migration: refused when the peer disabled active migration") {
  harness h;
  h.scfg->disable_active_migration = true;
  h.reconfigure_server();
  REQUIRE(h.handshake());
  CHECK(!h.client.migrate(1));
}

TEST_CASE("quic idle timeout: both sides close silently after the negotiated period") {
  harness h;
  h.ccfg->idle_timeout = time::seconds(5);
  h.scfg->idle_timeout = time::seconds(10);
  h.reconfigure_server();
  REQUIRE(h.handshake());
  const instant start = h.now;
  REQUIRE(h.run_until(
      [&] {
        return h.client.state() == conn_state::closed && h.server.state() == conn_state::closed;
      },
      time::seconds(30)));
  CHECK(h.client.close_reason().idle);
  CHECK(h.server.close_reason().idle);
  CHECK(h.now - start >= time::seconds(5));
  CHECK(h.now - start < time::seconds(7));
}

TEST_CASE("quic idle timeout: never shorter than three PTOs (10.1)") {
  harness h;
  h.ccfg->idle_timeout = time::milliseconds(1);
  h.scfg->idle_timeout = time::milliseconds(1);
  h.reconfigure_server();
  REQUIRE(h.handshake());
  const instant start = h.now;
  REQUIRE(h.run_until([&] { return h.client.state() == conn_state::closed; }, time::seconds(30)));
  CHECK(h.client.close_reason().idle);
  // A PTO includes the peer's max_ack_delay (25 ms by default): three are over 75 ms.
  CHECK(h.now - start >= time::milliseconds(75));
}

TEST_CASE("quic close: CONNECTION_CLOSE with an application code; draining; closed") {
  harness h;
  REQUIRE(h.handshake());
  const auto reason = hex("627965");
  h.client.close(7, reason);
  CHECK(h.client.state() == conn_state::closing);
  REQUIRE(h.run_until([&] {
    return h.server.state() == conn_state::draining || h.server.state() == conn_state::closed;
  }));
  CHECK(!h.server.close_reason().local);
  CHECK(h.server.close_reason().app);
  CHECK_EQ(h.server.close_reason().code, 7u);
  bool closed = false;
  for (const auto& e : h.events(h.server))
    closed |= e.kind == event_kind::closed;
  CHECK(closed);
  REQUIRE(h.run_until([&] {
    return h.client.state() == conn_state::closed && h.server.state() == conn_state::closed;
  }));
  // Streams are gone with the connection.
  CHECK(h.client.open_stream(stream_kind::bidi).error() == stream_error::connection_closed);
}

TEST_CASE("quic close: an application close before confirmation is APPLICATION_ERROR") {
  harness h;
  REQUIRE(h.start());
  h.step(); // the client's Initial goes out
  h.client.close(5);
  REQUIRE(h.run_until([&] {
    return h.server.state() == conn_state::draining || h.server.state() == conn_state::closed;
  }));
  CHECK(!h.server.close_reason().app);
  CHECK_EQ(h.server.close_reason().code,
           static_cast<std::uint64_t>(transport_error::application_error));
}

TEST_CASE("quic stateless reset: a server that lost the connection resets the client") {
  harness h;
  REQUIRE(h.handshake());
  h.server.reset(); // the server lost its state (a restart with the same static key)
  const auto id = *h.client.open_stream(stream_kind::bidi);
  REQUIRE(h.client.write(id, pattern(100), io::flush).has_value());
  REQUIRE(h.run_until([&] {
    return h.client.state() == conn_state::draining || h.client.state() == conn_state::closed;
  }));
  CHECK(h.client.close_reason().reset);
  CHECK_EQ(h.client.statistics().stateless_resets, 1u);
  CHECK_EQ(h.ep->statistics().stateless_resets, 1u);
}

TEST_CASE("quic version negotiation: the client gives up on a server without version 1") {
  harness h;
  REQUIRE(h.start());
  // A Version Negotiation answering the client's Initial, listing only other versions.
  std::array<std::byte, 1500> out{};
  const auto d = h.client.send(out, h.now);
  REQUIRE(d.size >= 1200);
  header hd;
  REQUIRE(parse_header(std::span(out.data(), d.size), 0, hd) == header_status::ok);
  std::array<std::byte, 64> vn{};
  const std::uint32_t others[] = {0xff00001d, 0x0a0a0a0a};
  std::size_t n = write_version_negotiation(vn, hd.dcid, hd.scid, others, 0);
  h.inject(dir::to_client, std::span(vn.data(), n));
  CHECK(h.client.state() == conn_state::closed);
  CHECK(h.client.close_reason().version_negotiation);

  // One that lists version 1 is ignored (6.2), as is one for another connection.
  harness h2;
  REQUIRE(h2.start());
  const auto d2 = h2.client.send(out, h2.now);
  REQUIRE(parse_header(std::span(out.data(), d2.size), 0, hd) == header_status::ok);
  const std::uint32_t with_v1[] = {0x0a0a0a0a, 1};
  n = write_version_negotiation(vn, hd.dcid, hd.scid, with_v1, 0);
  h2.inject(dir::to_client, std::span(vn.data(), n));
  CHECK(h2.client.state() == conn_state::handshaking);
  REQUIRE(h2.run_until([&] { return h2.client.handshake_confirmed(); }));

  // One that does not echo the client's IDs is ignored (6.2, review P11Q-30): each ID.
  for (const bool wrong_dcid : {false, true}) {
    harness h3;
    REQUIRE(h3.start());
    const auto d3 = h3.client.send(out, h3.now);
    REQUIRE(parse_header(std::span(out.data(), d3.size), 0, hd) == header_status::ok);
    const auto other = hex("0101010101010101");
    n = write_version_negotiation(vn, wrong_dcid ? std::span<const std::byte>(other) : hd.dcid,
                                  wrong_dcid ? hd.scid : std::span<const std::byte>(other), others,
                                  0);
    h3.inject(dir::to_client, std::span(vn.data(), n));
    CHECK(h3.client.state() == conn_state::handshaking);
    CHECK_EQ(h3.client.statistics().unsupported, 1u);
  }
}

TEST_CASE("quic retry: a Retry whose SCID is the client's DCID is discarded (17.2.5.2)") {
  harness h;
  REQUIRE(h.start());
  std::array<std::byte, 1500> out{};
  const auto d = h.client.send(out, h.now);
  header hd;
  REQUIRE(parse_header(std::span(out.data(), d.size), 0, hd) == header_status::ok);
  // A Retry with a valid tag and token, but "from" the ID the client sent to.
  std::array<std::byte, 256> retry{};
  const auto token = hex("0102030405060708");
  const std::size_t n = write_retry(retry, hd.scid, hd.dcid, hd.dcid, token, 0);
  REQUIRE(n > 0);
  REQUIRE(verify_retry(std::span(retry.data(), n), hd.dcid));
  h.inject(dir::to_client, std::span(retry.data(), n));
  CHECK_EQ(h.client.statistics().unsupported, 1u);
  // The datagram that was taken from the wire goes again; the handshake has no Retry.
  REQUIRE(h.run_until([&] { return h.client.handshake_confirmed(); }));
  CHECK(!h.client.peer_parameters().has_retry_scid);
}

TEST_CASE("quic handshake: a server datagram with an ack-eliciting Initial is padded (14.1)") {
  harness h;
  h.record = true;
  REQUIRE(h.handshake());
  eavesdropper ev;
  packet_key unused;
  initial_keys(h.client.original_dcid(), role::client, ev.keys[0], unused);
  std::size_t eliciting = 0;
  for (const auto& [d, bytes] : h.log) {
    if (d != dir::to_client)
      continue;
    for (const auto& p : ev.open(bytes)) {
      if (p.type != packet_type::initial || !(p.has(frame_type::crypto) || p.has(frame_type::ping)))
        continue;
      ++eliciting;
      CHECK(bytes.size() >= 1200);
    }
  }
  CHECK(eliciting >= 1);
}

TEST_CASE("quic migration: a path that fails validation is abandoned; the old one stays") {
  // Review P11Q-30: the client's probe of a new path gets no answer (9.3.2 for the
  // client; the server-side fallback is below).
  harness h;
  REQUIRE(h.handshake());
  h.tap = [&](dir, std::vector<std::byte>&) { return h.tap_local != 1; }; // local 1 is dead
  REQUIRE(h.client.migrate(1));
  REQUIRE(h.run_until([&] { return h.client.statistics().path_failures > 0; }, time::seconds(10)));
  CHECK(h.client.local_path() == 0);
  CHECK(h.client.state() == conn_state::established);
  const auto id = *h.client.open_stream(stream_kind::bidi);
  transfer up{h.client, h.server, id, pattern(5000, 3)};
  REQUIRE(h.run_until([&] { return up.pump(); }));
  CHECK(up.got == up.data);
  CHECK(h.client.migrate(1)); // another attempt is allowed
}

TEST_CASE("quic migration: a server whose validation of a new peer address fails goes back") {
  harness h;
  REQUIRE(h.handshake());
  const auto old = h.client_addr[0];
  h.client_addr[0] = addr(9, 40000); // a NAT rebinding: same socket, new address
  const auto rebound = h.client_addr[0];
  bool dark = true; // the new address gets nothing from the server; the old one answers
  h.tap = [&](dir d, std::vector<std::byte>&) {
    return d == dir::to_server || !dark || !(h.tap_to == rebound);
  };
  const auto id = *h.client.open_stream(stream_kind::bidi);
  REQUIRE(h.client.write(id, pattern(10), io::flush).has_value());
  REQUIRE(h.run_until([&] { return h.server.peer_address() == h.client_addr[0]; }));
  REQUIRE(h.run_until([&] { return h.server.statistics().path_failures > 0; }, time::seconds(10)));
  CHECK(h.server.peer_address() == old); // 9.3.2: back to the last validated address
  CHECK(h.server.state() == conn_state::established);
  // The client comes back to its old address: the connection carries on.
  h.client_addr[0] = old;
  dark = false;
  transfer up{h.client, h.server, id, pattern(3000, 5)};
  REQUIRE(h.run_until([&] { return up.pump() || up.got.size() >= 3000; }));
}

TEST_CASE("quic migration: a server that disabled active migration does not follow (9)") {
  harness h;
  h.scfg->disable_active_migration = true;
  h.reconfigure_server();
  REQUIRE(h.handshake());
  const auto old = h.client_addr[0];
  h.client_addr[0] = addr(9, 40000);
  const auto id = *h.client.open_stream(stream_kind::bidi);
  REQUIRE(h.client.write(id, pattern(10), io::flush).has_value());
  REQUIRE(
      h.run_until([&] { return h.server.statistics().migration_refused > 0; }, time::seconds(2)));
  CHECK(h.server.peer_address() == old);
  CHECK_EQ(h.server.statistics().migrations, 0u);
}

TEST_CASE("quic migration: NAT rebinding keeps the connection ID; a new one needs a spare (9.5)") {
  // Review P11Q-21. A rebinding (the client's packets keep their DCID) may keep the ID
  // the server sends with; an intentional migration (a new DCID) must not reuse it, so a
  // server with no spare ID of the client's does not follow.
  {
    harness h;
    REQUIRE(h.handshake());
    h.client_addr[0] = addr(9, 40000);
    const auto id = *h.client.open_stream(stream_kind::bidi);
    REQUIRE(h.client.write(id, pattern(10), io::flush).has_value());
    REQUIRE(h.run_until([&] { return h.server.peer_address() == h.client_addr[0]; }));
    CHECK(h.server.state() == conn_state::established);
  }
  {
    harness h;
    h.ccfg->cid_budget = 0; // the client gives the server no spare IDs
    REQUIRE(h.handshake());
    REQUIRE(h.client.migrate(1));
    (void)h.run_until([] { return false; }, time::seconds(3));
    CHECK_EQ(h.server.statistics().cid_reused, 0u);
    CHECK(h.server.peer_address() == h.client_addr[0]);
    CHECK(h.server.statistics().migration_refused > 0);
    CHECK(h.client.local_path() == 0); // validation failed: the client stays
    CHECK(h.client.statistics().path_failures > 0);
    CHECK(h.client.state() == conn_state::established);
  }
}

TEST_CASE("quic migration: a lost RETIRE_CONNECTION_ID is sent again until acknowledged") {
  // Review P11Q-34: retirements are tracked until acknowledged, so a lost one goes again
  // (and its loss never closes the connection).
  harness h;
  REQUIRE(h.handshake());
  auto ev = app_eavesdropper(h.ctls, true, cipher_suite::aes128_gcm_sha256);
  std::vector<std::uint64_t> retired;
  bool dropped = false;
  h.tap = [&](dir d, std::vector<std::byte>& b) {
    if (d != dir::to_server)
      return true;
    bool has_retire = false;
    for (const auto& p : ev.open(b))
      for (const auto& f : p.frames())
        if (f.type == frame_type::retire_connection_id) {
          retired.push_back(f.sequence);
          has_retire = true;
        }
    if (has_retire && !dropped) {
      dropped = true;
      return false;
    }
    return true;
  };
  const auto issued = h.server.statistics().cids_issued;
  REQUIRE(h.client.migrate(1));
  // The server replaces the retired ID once the retirement arrives.
  REQUIRE(
      h.run_until([&] { return h.server.statistics().cids_issued > issued; }, time::seconds(10)));
  REQUIRE(retired.size() >= 2);
  CHECK_EQ(retired[0], retired[1]);
  CHECK(h.client.state() == conn_state::established);
  CHECK(h.client.local_path() == 1);
}

TEST_CASE("quic recovery: a long outage is persistent congestion (RFC 9002 7.6)") {
  harness h;
  REQUIRE(h.handshake());
  const auto id = *h.client.open_stream(stream_kind::uni);
  transfer up{h.client, h.server, id, pattern(60'000, 21)};
  // A short loss: not persistent congestion.
  bool armed = false, dropped = false;
  h.tap = [&](dir d, std::vector<std::byte>&) {
    if (!armed || dropped || d != dir::to_server)
      return true;
    dropped = true;
    return false;
  };
  REQUIRE(h.run_until([&] {
    up.pump();
    armed = up.got.size() > 5000;
    return up.got.size() > 20'000;
  }));
  CHECK(h.client.statistics().lost_packets >= 1);
  CHECK_EQ(h.client.statistics().persistent_congestions, 0u);
  // An outage of two seconds: everything sent in it is lost.
  bool dark = true;
  h.tap = [&](dir d, std::vector<std::byte>&) { return !(dark && d == dir::to_server); };
  const instant start = h.now;
  (void)h.run_until(
      [&] {
        up.pump();
        return h.now - start > time::seconds(2);
      },
      time::seconds(3));
  CHECK(!h.stalled);
  dark = false;
  REQUIRE(h.run_until([&] { return up.pump(); }, time::seconds(60)));
  CHECK(up.got == up.data);
  CHECK(h.client.statistics().persistent_congestions >= 1);
}

TEST_CASE("quic retry: the server validates the address first; the handshake completes") {
  harness_options o;
  o.require_retry = true;
  harness h(o);
  REQUIRE(h.handshake());
  CHECK_EQ(h.ep->statistics().retries, 1u);
  CHECK(h.client.peer_parameters().has_retry_scid);
  CHECK(h.server.address_validated());
  // A second Retry is ignored (17.2.5.2): the client already took one.
  CHECK_EQ(h.client.statistics().unsupported, 0u);
}

TEST_CASE("quic amplification: before validation the server sends at most 3x what it got") {
  harness h;
  h.record = true;
  std::size_t client_sent = 0;
  int client_packets = 0;
  // Only the client's first datagram arrives; the server's flight is large.
  h.tap = [&](dir d, std::vector<std::byte>& b) {
    if (d == dir::to_server) {
      if (++client_packets > 1)
        return false;
      client_sent += b.size();
    }
    return true;
  };
  // A 3.7 KB flight: more than three datagrams, within the 4 KB Handshake CRYPTO ring of
  // the test storage.
  h.stls = fake_tls({.side = role::server, .seed = 2, .padding = 3600});
  REQUIRE(h.start());
  (void)h.run_until([] { return false; }, time::seconds(5));
  std::size_t server_sent = 0;
  for (const auto& [d, b] : h.log)
    if (d == dir::to_client)
      server_sent += b.size();
  CHECK(client_sent >= 1200);
  CHECK(server_sent <= 3 * client_sent);
  CHECK(server_sent > 2 * client_sent); // it used the allowance
  CHECK(h.server.statistics().amplification_blocked > 0);
  CHECK(!h.server.address_validated());
}

TEST_CASE("quic handshake: a large server flight (8 KB) with loss completes") {
  harness_options o;
  o.seed = 31;
  o.link = {.loss = 0.15, .latency = time::milliseconds(30)};
  o.server_tls.padding = 3500;
  harness h(o);
  REQUIRE(h.handshake(time::seconds(120)));
}

TEST_CASE("quic handshake: a client Initial repeating the ClientHello resends the server's "
          "flight at once, at most three times (RFC 9002 6.2.3)") {
  harness h;
  h.record = true;
  int n = 0;
  // The client's first datagram reaches the server; the server's flight, and the client's
  // own retransmissions, are lost.
  h.tap = [&](dir d, std::vector<std::byte>&) { return d == dir::to_server && ++n == 1; };
  REQUIRE(h.start());
  REQUIRE(h.run_until([&] { return h.server.statistics().datagrams_sent > 0; },
                      time::milliseconds(100)));
  const auto first_sent = h.server.statistics().datagrams_sent;
  header hd;
  REQUIRE(parse_header(h.log[0].second, 0, hd) == header_status::ok); // the client's first
  packet_key read, write;
  initial_keys(h.client.original_dcid(), role::client, read, write);
  std::vector<std::byte> again(64);
  writer w(again);
  const std::byte hello_start[8] = {};
  write_crypto(w, 0, hello_start); // bytes the server read already
  REQUIRE(w.ok());
  again.resize(w.size());
  std::uint64_t resent = 0;
  for (std::uint64_t pn = 7; pn < 12; ++pn) {
    h.inject(dir::to_server, seal_packet(write, packet_type::initial, h.client.original_dcid(),
                                         hd.scid, pn, again, 1200));
    (void)h.flush();
    const auto& s = h.server.statistics();
    CHECK_EQ(s.pto_count, 0u); // before the server's own probe timeout
    if (pn < 7 + max_handshake_speedups) {
      CHECK(s.retransmitted_bytes > resent); // its Initial and Handshake data again
      CHECK(s.datagrams_sent > first_sent);
    } else {
      CHECK_EQ(s.retransmitted_bytes, resent); // the limit: an ACK only
    }
    resent = s.retransmitted_bytes;
  }
}

TEST_CASE("quic suites: the handshake and a transfer under AES-256-GCM and ChaCha20") {
  for (const auto s : {cipher_suite::aes256_gcm_sha384, cipher_suite::chacha20_poly1305_sha256}) {
    harness_options o;
    o.client_tls.suite = s;
    o.server_tls.suite = s;
    harness h(o);
    REQUIRE(h.handshake());
    const auto id = *h.client.open_stream(stream_kind::uni);
    transfer up{h.client, h.server, id, pattern(20'000, 17)};
    REQUIRE(h.run_until([&] { return up.pump(); }));
    CHECK(up.got == up.data);
  }
}

TEST_CASE("quic harness: a link's fault probabilities lie in [0, 1] and its latency is not "
          "negative") {
  CHECK(link_config{}.valid());
  CHECK(link_config{.loss = 1, .duplicate = 1, .reorder = 1, .corrupt = 1}.valid());
  CHECK(!link_config{.loss = -0.1}.valid());
  CHECK(!link_config{.duplicate = 1.5}.valid());
  CHECK(!link_config{.reorder = std::numeric_limits<double>::quiet_NaN()}.valid());
  CHECK(!link_config{.corrupt = 2}.valid());
  CHECK(!link_config{.latency = time::milliseconds(-1)}.valid());
}
