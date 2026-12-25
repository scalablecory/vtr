// The wire codecs: variable-length integers (RFC 9000 16, A.1), packet headers (17), packet
// numbers (17.1, A.2, A.3), frames (19) and transport parameters (18), each malformed form
// rejected with the right error.
#include <array>
#include <vector>
#include <vtr/quic/frame.hpp>
#include <vtr/quic/packet.hpp>
#include <vtr/quic/ranges.hpp>
#include <vtr/quic/transport_params.hpp>
#include <vtr/quic/varint.hpp>
#include <vtr/testing/testing.hpp>

#include "util.hpp"

using namespace vtr;
using namespace vtr::quic;
using namespace quic_test;

namespace {

transport_error parse_one(const std::vector<std::byte>& b, frame& f) {
  reader r(b);
  const auto e = parse_frame(r, f);
  if (e == transport_error::no_error && !r.empty())
    return transport_error::internal_error; // the test wanted the whole input consumed
  return e;
}

template <class F>
std::vector<std::byte> build(F&& f) {
  std::array<std::byte, 256> buf{};
  writer w(buf);
  f(w);
  REQUIRE(w.ok());
  return {buf.begin(), buf.begin() + static_cast<std::ptrdiff_t>(w.size())};
}

} // namespace

TEST_CASE("quic varint: RFC 9000 A.1's examples, both ways; minimal and maximal sizes") {
  struct ex {
    const char* hex;
    std::uint64_t v;
  };
  const ex cases[] = {{"c2197c5eff14e88c", 151288809941952652u},
                      {"9d7f3e7d", 494878333},
                      {"7bbd", 15293},
                      {"25", 37},
                      {"4025", 37}};
  for (const auto& c : cases) {
    const auto b = hex(c.hex);
    reader r(b);
    std::uint64_t v = 0;
    std::size_t len = 0;
    REQUIRE(r.varint(v, &len));
    CHECK_EQ(v, c.v);
    CHECK_EQ(len, b.size());
  }
  CHECK_EQ(to_hex(build([](writer& w) { w.varint(151288809941952652u); })),
           std::string("c2197c5eff14e88c"));
  CHECK_EQ(to_hex(build([](writer& w) { w.varint(37); })), std::string("25"));
  CHECK_EQ(to_hex(build([](writer& w) { w.varint(37, 2); })), std::string("4025"));
  CHECK_EQ(varint_size(63), 1u);
  CHECK_EQ(varint_size(64), 2u);
  CHECK_EQ(varint_size(16383), 2u);
  CHECK_EQ(varint_size(16384), 4u);
  CHECK_EQ(varint_size((1u << 30) - 1), 4u);
  CHECK_EQ(varint_size(1u << 30), 8u);
  CHECK_EQ(varint_size(max_varint), 8u);
  // Too large to encode: the writer fails rather than wrapping.
  std::array<std::byte, 8> buf{};
  writer w(buf);
  w.varint(max_varint + 1);
  CHECK(!w.ok());
  // Truncated input fails.
  const auto t = hex("c2197c");
  reader r(t);
  std::uint64_t v = 0;
  CHECK(!r.varint(v));
}

TEST_CASE("quic packet number: RFC 9000 A.2 and A.3's examples, and the edges") {
  CHECK_EQ(decode_packet_number(0xa82f30ea, 0x9b32, 2), std::uint64_t{0xa82f9b32});
  CHECK_EQ(packet_number_length(0xac5c02, 0xabe8b3), 2u);
  CHECK_EQ(packet_number_length(0xace8fe, 0xabe8b3), 3u);
  CHECK_EQ(packet_number_length(0, ~std::uint64_t{0}), 1u);
  // The first packet of a space with no packets received: the truncated value as is.
  CHECK_EQ(decode_packet_number(~std::uint64_t{0}, 5, 1), 5u);
  // Near zero the candidate does not go below zero.
  CHECK_EQ(decode_packet_number(1, 0xff, 1), 0xffu);
  // Near 2^62 it does not go above.
  const std::uint64_t top = (std::uint64_t{1} << 62) - 1;
  CHECK_EQ(decode_packet_number(top - 1, top & 0xff, 1), top);
  CHECK_EQ(decode_packet_number(top - 1, 0, 1), top - 0xff);
}

TEST_CASE("quic header: long headers of each type, short headers, and truncation") {
  // A Handshake packet.
  const auto hs = hex("e000000001"
                      "0401020304"
                      "020506"
                      "05"
                      "00000000aa");
  header h;
  REQUIRE(parse_header(hs, 0, h) == header_status::ok);
  CHECK(h.type == packet_type::handshake);
  CHECK_EQ(h.dcid.size(), 4u);
  CHECK_EQ(h.scid.size(), 2u);
  CHECK_EQ(h.pn_offset, 14u);
  CHECK_EQ(h.length, 19u);
  // Every truncation of it is malformed.
  for (std::size_t n = 0; n < hs.size(); ++n)
    CHECK(parse_header(std::span(hs.data(), n), 0, h) == header_status::malformed);
  // A Length past the datagram.
  auto bad = hs;
  bad[13] = std::byte{6};
  CHECK(parse_header(bad, 0, h) == header_status::malformed);
  // A DCID of 21 bytes is malformed in version 1 (17.2), fine in an unknown version.
  std::vector<std::byte> lng = hex("c000000001");
  lng.push_back(std::byte{21});
  lng.resize(lng.size() + 21);
  lng.push_back(std::byte{0});
  lng.resize(lng.size() + 30);
  CHECK(parse_header(lng, 0, h) == header_status::malformed);
  lng[4] = std::byte{2}; // version 0x00000002
  REQUIRE(parse_header(lng, 0, h) == header_status::ok);
  CHECK(h.type == packet_type::unknown_version);
  // The fixed bit clear in version 1.
  auto nofix = hs;
  nofix[0] = std::byte{0xa0};
  CHECK(parse_header(nofix, 0, h) == header_status::fixed_bit);
  // A short header: the DCID's length is ours.
  const auto sh = hex("41"
                      "0102030405060708"
                      "00"
                      "112233445566778899aabbccddeeff00");
  REQUIRE(parse_header(sh, 8, h) == header_status::ok);
  CHECK(h.type == packet_type::one_rtt);
  CHECK_EQ(h.dcid.size(), 8u);
  CHECK_EQ(h.pn_offset, 9u);
  CHECK_EQ(h.length, sh.size());
  CHECK(parse_header(std::span(sh.data(), 8), 8, h) == header_status::malformed);
  // Version Negotiation: version 0, the list in 4-byte units.
  const std::uint32_t vs[] = {1, 0x1a2a3a4a};
  std::array<std::byte, 64> out{};
  const auto d = hex("0102"), s = hex("030405");
  const std::size_t n = write_version_negotiation(out, d, s, vs, 0x15);
  REQUIRE(n == 7 + 3 + 2 + 8);
  REQUIRE(parse_header(std::span(out.data(), n), 0, h) == header_status::ok);
  CHECK(h.type == packet_type::version_negotiation);
  CHECK(same(h.dcid, s)); // swapped
  CHECK(same(h.scid, d));
  CHECK_EQ(h.versions.size(), 8u);
  CHECK(parse_header(std::span(out.data(), n - 1), 0, h) == header_status::malformed);
  CHECK(static_cast<std::uint8_t>(out[0]) & 0x80);
}

TEST_CASE("quic header: an Initial's token length past the packet, or a Retry shorter than its "
          "tag, is malformed (17.2.2, 17.2.5)") {
  header parsed;
  // An Initial with a 2-byte token: fine, the token read.
  const auto ok = hex("c000000001"
                      "0401020304"
                      "020506"
                      "02aabb"
                      "05"
                      "00000000aa");
  REQUIRE(parse_header(ok, 0, parsed) == header_status::ok);
  CHECK(parsed.type == packet_type::initial);
  CHECK(same(parsed.token, hex("aabb")));
  // Token lengths one past what is left, and far past it.
  auto past = ok;
  past[13] = std::byte{9}; // 2 + 1 + 5 bytes follow the length
  CHECK(parse_header(past, 0, parsed) == header_status::malformed);
  past[13] = std::byte{8}; // the token takes the rest: no room for the Length
  CHECK(parse_header(past, 0, parsed) == header_status::malformed);
  const auto huge = hex("c000000001"
                        "0401020304"
                        "020506"
                        "bfffffff"
                        "05"
                        "00000000aa");
  CHECK(parse_header(huge, 0, parsed) == header_status::malformed);
  // A Retry: the token is what precedes the 16-byte tag; shorter than the tag is malformed.
  std::vector<std::byte> retry = hex("f000000001"
                                     "0401020304"
                                     "020506");
  retry.resize(retry.size() + 16);
  REQUIRE(parse_header(retry, 0, parsed) == header_status::ok);
  CHECK(parsed.type == packet_type::retry);
  CHECK(parsed.token.empty());
  retry.pop_back();
  CHECK(parse_header(retry, 0, parsed) == header_status::malformed);
}

TEST_CASE("quic stateless reset: the size asked for, the token last, a short header bit") {
  std::array<std::byte, 16> token{};
  token.fill(std::byte{0xee});
  std::array<std::byte, 64> random{};
  random.fill(std::byte{0x33});
  std::array<std::byte, 64> out{};
  CHECK_EQ(write_stateless_reset(out, 20, token, random), 0u);
  REQUIRE(write_stateless_reset(out, 21, token, random) == 21);
  CHECK_EQ(static_cast<int>(out[0]) & 0xc0, 0x40);
  CHECK(same(std::span(out.data() + 5, 16), token));
  CHECK_EQ(write_stateless_reset(std::span(out.data(), 30), 31, token, random), 0u);
}

TEST_CASE("quic frames: every writer's output parses back to the same values") {
  frame f;
  const std::uint64_t ranges[] = {100, 90, 80, 80, 10, 0};
  auto b = build([&](writer& w) { write_ack(w, 7, ranges); });
  REQUIRE(parse_one(b, f) == transport_error::no_error);
  CHECK(f.type == frame_type::ack);
  CHECK_EQ(f.ack_delay, 7u);
  CHECK_EQ(f.acks.count(), 3u);
  std::vector<std::uint64_t> seen;
  f.acks.for_each([&](std::uint64_t lo, std::uint64_t hi) {
    seen.push_back(hi);
    seen.push_back(lo);
    return true;
  });
  CHECK(seen == std::vector<std::uint64_t>(std::begin(ranges), std::end(ranges)));

  b = build([](writer& w) { write_reset_stream(w, 4, 9, 1000); });
  REQUIRE(parse_one(b, f) == transport_error::no_error);
  CHECK(f.type == frame_type::reset_stream);
  CHECK_EQ(f.stream, 4u);
  CHECK_EQ(f.error_code, 9u);
  CHECK_EQ(f.value, 1000u);

  b = build([](writer& w) { write_stop_sending(w, 8, 3); });
  REQUIRE(parse_one(b, f) == transport_error::no_error);
  CHECK(f.type == frame_type::stop_sending);
  CHECK_EQ(f.error_code, 3u);

  const auto data = hex("0102030405");
  b = build([&](writer& w) { write_crypto(w, 77, data); });
  REQUIRE(parse_one(b, f) == transport_error::no_error);
  CHECK(f.type == frame_type::crypto);
  CHECK_EQ(f.offset, 77u);
  CHECK(same(f.data, data));

  b = build([&](writer& w) {
    write_stream_header(w, 5, 1234, data.size(), true);
    w.bytes(data);
  });
  CHECK_EQ(stream_header_size(5, 1234, data.size()), b.size() - data.size());
  REQUIRE(parse_one(b, f) == transport_error::no_error);
  CHECK(f.type == frame_type::stream);
  CHECK_EQ(f.stream, 5u);
  CHECK_EQ(f.offset, 1234u);
  CHECK(f.fin);
  CHECK(same(f.data, data));
  b = build([&](writer& w) { write_stream_header(w, 5, 0, 0, true); });
  REQUIRE(parse_one(b, f) == transport_error::no_error);
  CHECK_EQ(f.offset, 0u);
  CHECK(f.fin);
  CHECK(f.data.empty());

  b = build([](writer& w) { write_max_data(w, 1u << 20); });
  REQUIRE(parse_one(b, f) == transport_error::no_error);
  CHECK(f.type == frame_type::max_data);
  CHECK_EQ(f.value, 1u << 20);
  b = build([](writer& w) { write_max_stream_data(w, 1, 500); });
  REQUIRE(parse_one(b, f) == transport_error::no_error);
  CHECK(f.type == frame_type::max_stream_data);
  CHECK_EQ(f.stream, 1u);
  b = build([](writer& w) { write_max_streams(w, stream_kind::uni, 12); });
  REQUIRE(parse_one(b, f) == transport_error::no_error);
  CHECK(f.type == frame_type::max_streams_uni);
  CHECK_EQ(f.value, 12u);
  b = build([](writer& w) { write_data_blocked(w, 99); });
  REQUIRE(parse_one(b, f) == transport_error::no_error);
  CHECK(f.type == frame_type::data_blocked);
  b = build([](writer& w) { write_stream_data_blocked(w, 2, 98); });
  REQUIRE(parse_one(b, f) == transport_error::no_error);
  CHECK(f.type == frame_type::stream_data_blocked);
  CHECK_EQ(f.value, 98u);
  b = build([](writer& w) { write_streams_blocked(w, stream_kind::bidi, 4); });
  REQUIRE(parse_one(b, f) == transport_error::no_error);
  CHECK(f.type == frame_type::streams_blocked_bidi);

  std::array<std::byte, 16> token{};
  token.fill(std::byte{0xab});
  const auto cid = hex("0102030405060708");
  b = build([&](writer& w) { write_new_connection_id(w, 3, 1, cid, token); });
  REQUIRE(parse_one(b, f) == transport_error::no_error);
  CHECK(f.type == frame_type::new_connection_id);
  CHECK_EQ(f.sequence, 3u);
  CHECK_EQ(f.retire_prior_to, 1u);
  CHECK(f.cid == std::span<const std::byte>(cid));
  CHECK(f.reset_token == token);
  b = build([](writer& w) { write_retire_connection_id(w, 6); });
  REQUIRE(parse_one(b, f) == transport_error::no_error);
  CHECK_EQ(f.sequence, 6u);

  std::array<std::byte, 8> pd{};
  pd.fill(std::byte{0x42});
  b = build([&](writer& w) { write_path_frame(w, frame_type::path_challenge, pd); });
  REQUIRE(parse_one(b, f) == transport_error::no_error);
  CHECK(f.type == frame_type::path_challenge);
  CHECK(f.path_data == pd);

  const auto reason = hex("6f6f7073");
  b = build([&](writer& w) { write_connection_close(w, false, 0x0a, 0x08, reason); });
  REQUIRE(parse_one(b, f) == transport_error::no_error);
  CHECK(f.type == frame_type::connection_close);
  CHECK_EQ(f.error_code, 0x0au);
  CHECK_EQ(f.frame_kind, 0x08u);
  CHECK(same(f.data, reason));
  b = build([&](writer& w) { write_connection_close(w, true, 77, 0, {}); });
  REQUIRE(parse_one(b, f) == transport_error::no_error);
  CHECK(f.type == frame_type::connection_close_app);
  CHECK_EQ(f.error_code, 77u);

  b = build([&](writer& w) { write_new_token(w, reason); });
  REQUIRE(parse_one(b, f) == transport_error::no_error);
  CHECK(f.type == frame_type::new_token);

  // PADDING runs are one frame.
  b = hex("0000000001");
  reader r(b);
  REQUIRE(parse_frame(r, f) == transport_error::no_error);
  CHECK(f.type == frame_type::padding);
  CHECK_EQ(f.padding_length, 4u);
  REQUIRE(parse_frame(r, f) == transport_error::no_error);
  CHECK(f.type == frame_type::ping);
  CHECK(r.empty());
  CHECK(is_ack_eliciting(frame_type::ping));
  CHECK(!is_ack_eliciting(frame_type::ack));
  CHECK(!is_ack_eliciting(frame_type::connection_close));
  CHECK(is_probing(frame_type::path_response));
  CHECK(!is_probing(frame_type::stream));
}

TEST_CASE("quic frames: malformed frames are FRAME_ENCODING_ERROR, each rule") {
  frame f;
  auto enc = [&](const char* h) { return parse_one(hex(h), f); };
  const auto fe = transport_error::frame_encoding_error;
  CHECK(enc("1f") == fe);                                    // an unknown frame type
  CHECK(enc("4000") == transport_error::protocol_violation); // PADDING in two bytes
  CHECK(enc("02050000") == fe);                              // ACK: the first range missing
  CHECK(enc("0205000006") == fe);                            // ACK: first range larger than largest
  CHECK(enc("02050001030100") == fe);                        // ACK: a gap below zero
  CHECK(enc("0205000100") == fe);                            // ACK: a range missing
  CHECK(enc("06") == fe);                                    // CRYPTO truncated
  CHECK(enc("0600050102") == fe);                            // CRYPTO: data shorter than its length
  // CRYPTO and STREAM past 2^62 - 1.
  CHECK(enc("06ffffffffffffffff0100") == fe);
  CHECK(enc("0e00ffffffffffffffff0100") == fe);
  CHECK(enc("0a0005010203") == fe);       // STREAM with LEN, short
  CHECK(enc("12d000000000000001") == fe); // MAX_STREAMS above 2^60
  CHECK(enc("16d000000000000001") == fe); // STREAMS_BLOCKED above 2^60
  // NEW_CONNECTION_ID: a zero-length CID, a 21-byte CID, retire_prior_to above sequence.
  CHECK(enc("18010000"
            "00000000000000000000000000000000") == fe);
  CHECK(enc("180100150102030405060708090a0b0c0d0e0f101112131415"
            "00000000000000000000000000000000") == fe);
  CHECK(enc("18010208"
            "0102030405060708"
            "00000000000000000000000000000000") == fe);
  CHECK(enc("07") == fe); // NEW_TOKEN empty
  CHECK(enc("0700") == fe);
  CHECK(enc("1a01020304050607") == fe); // PATH_CHALLENGE short
  CHECK(enc("1c0a0005") == fe);         // CONNECTION_CLOSE reason past the end
}

TEST_CASE("quic ranges: merges, splits, overflow and pruning") {
  range_set<3> s;
  CHECK(s.add(10, 20));
  CHECK(s.add(30, 40));
  CHECK(s.add(20, 30)); // joins both
  CHECK_EQ(s.ranges().size(), 1u);
  CHECK(s.covers(10, 40));
  CHECK(s.add(50, 60));
  CHECK(s.add(70, 80));
  CHECK(!s.add(90, 100)); // full
  CHECK(s.contains(75));
  CHECK(!s.contains(80));
  CHECK(!s.remove(12, 14)); // full: a split is refused
  CHECK(s.remove(10, 12));  // a trim is not a split
  CHECK(s.covers(12, 40));
  CHECK(!s.contains(11));
  s.remove_below(55);
  CHECK_EQ(s.front().lo, 55u);
  s.add_merge(0, 100);
  CHECK_EQ(s.ranges().size(), 1u);
  range_set<2> d;
  CHECK(d.add(10, 11));
  CHECK(d.add(20, 21));
  CHECK_EQ(d.add_drop_lowest(30, 31), 20u); // the lowest dropped, the new floor reported
  CHECK(!d.contains(10));
  CHECK(d.contains(30));
}

TEST_CASE("quic transport parameters: round trip, defaults omitted, every 18.2 rule") {
  transport_parameters p;
  p.has_original_dcid = true;
  p.original_dcid = connection_id(hex("0102030405060708"));
  p.max_idle_timeout_ms = 30000;
  p.has_reset_token = true;
  p.reset_token.fill(std::byte{9});
  p.max_udp_payload_size = 1452;
  p.initial_max_data = 1u << 20;
  p.initial_max_stream_data_bidi_local = 1000;
  p.initial_max_stream_data_bidi_remote = 2000;
  p.initial_max_stream_data_uni = 3000;
  p.initial_max_streams_bidi = 8;
  p.initial_max_streams_uni = 4;
  p.ack_delay_exponent = 5;
  p.max_ack_delay_ms = 40;
  p.disable_active_migration = true;
  p.active_connection_id_limit = 4;
  p.has_initial_scid = true;
  p.initial_scid = connection_id(hex("aabb"));
  p.has_retry_scid = true;
  p.retry_scid = connection_id(hex("ccdd"));
  std::array<std::byte, 256> buf{};
  const std::size_t n = encode_transport_parameters(p, role::server, buf);
  REQUIRE(n > 0);
  transport_parameters q;
  REQUIRE(decode_transport_parameters(std::span(buf.data(), n), role::server, q) ==
          transport_error::no_error);
  CHECK(q.original_dcid == p.original_dcid);
  CHECK_EQ(q.max_idle_timeout_ms, 30000u);
  CHECK(q.reset_token == p.reset_token);
  CHECK_EQ(q.max_udp_payload_size, 1452u);
  CHECK_EQ(q.initial_max_stream_data_uni, 3000u);
  CHECK_EQ(q.ack_delay_exponent, 5u);
  CHECK_EQ(q.max_ack_delay_ms, 40u);
  CHECK(q.disable_active_migration);
  CHECK_EQ(q.active_connection_id_limit, 4u);
  CHECK(q.initial_scid == p.initial_scid);
  CHECK(q.retry_scid == p.retry_scid);
  // A server-only parameter from a client.
  CHECK(decode_transport_parameters(std::span(buf.data(), n), role::client, q) ==
        transport_error::transport_parameter_error);
  // A client's encoding leaves them out.
  const std::size_t m = encode_transport_parameters(p, role::client, buf);
  REQUIRE(decode_transport_parameters(std::span(buf.data(), m), role::client, q) ==
          transport_error::no_error);
  CHECK(!q.has_original_dcid);
  CHECK(!q.has_reset_token);
  // Defaults are not written.
  CHECK_EQ(encode_transport_parameters(transport_parameters{}, role::client, buf), 0u);

  const auto tpe = transport_error::transport_parameter_error;
  auto dec = [&](const char* h, role r = role::client) {
    transport_parameters t;
    return decode_transport_parameters(hex(h), r, t);
  };
  CHECK(dec("0302447f") == tpe);                       // max_udp_payload_size 1151 < 1200
  CHECK(dec("0a0115") == tpe);                         // ack_delay_exponent 21
  CHECK(dec("0b0480004000") == tpe);                   // max_ack_delay 2^14
  CHECK(dec("0b047fff") == tpe);                       // a length that does not match the value
  CHECK(dec("0b027fff") == transport_error::no_error); // 2^14 - 1
  CHECK(dec("0e0101") == tpe);                         // active_connection_id_limit 1
  CHECK(dec("0808d000000000000001") == tpe);           // initial_max_streams_bidi > 2^60
  CHECK(dec("0c0100") == tpe);                         // disable_active_migration with a value
  CHECK(dec("040140") == tpe);   // the value's encoding longer than its length
  CHECK(dec("04020101") == tpe); // two values in one parameter
  CHECK(dec("010105"
            "010105") == tpe); // the same parameter twice
  CHECK(dec("0f15"
            "0102030405060708090a0b0c0d0e0f101112131415") == tpe); // CID of 21
  CHECK(dec("0210"
            "00000000000000000000000000000000",
            role::server) == transport_error::no_error);
  CHECK(dec("020f"
            "000000000000000000000000000000",
            role::server) == tpe);                   // token of 15
  CHECK(dec("01") == tpe);                           // truncated
  CHECK(dec("0105") == tpe);                         // a length past the end
  CHECK(dec("1b0100") == transport_error::no_error); // reserved 31*N+27 skipped
  CHECK(dec("4040"
            "00") == transport_error::no_error); // an unknown parameter skipped
}

namespace {

transport_error decode_from(const std::vector<std::byte>& v, role sender,
                            transport_parameters& out) {
  return decode_transport_parameters(v, sender, out);
}

// A preferred_address value (18.2): IPv4 and port, IPv6 and port, an ID of `cid` bytes
// (its length byte says `said`), the reset token; `cut` bytes taken off the end.
std::vector<std::byte> preferred(std::size_t cid, std::size_t said, std::size_t cut = 0) {
  std::vector<std::byte> v(4 + 2 + 16 + 2, std::byte{7});
  v.push_back(static_cast<std::byte>(said));
  v.resize(v.size() + cid + 16, std::byte{3});
  v.resize(v.size() - cut);
  std::vector<std::byte> out = {std::byte{0x0d}, static_cast<std::byte>(v.size())};
  out.insert(out.end(), v.begin(), v.end());
  return out;
}

} // namespace

TEST_CASE("quic transport parameters: out-of-range values are TRANSPORT_PARAMETER_ERROR, each "
          "at its edge (18.2)") {
  const auto tpe = transport_error::transport_parameter_error;
  const auto ok = transport_error::no_error;
  transport_parameters t;
  const std::pair<const char*, transport_error> table[] = {
      {"030244af", tpe},             // max_udp_payload_size 1199
      {"030244b0", ok},              // 1200
      {"0a0114", ok},                // ack_delay_exponent 20
      {"0a0115", tpe},               // 21
      {"0b027fff", ok},              // max_ack_delay 2^14 - 1
      {"0b0480004000", tpe},         // 2^14
      {"0e0101", tpe},               // active_connection_id_limit 1
      {"0e0102", ok},                // 2
      {"0808d000000000000000", ok},  // initial_max_streams_bidi 2^60
      {"0808d000000000000001", tpe}, // 2^60 + 1
      {"0908d000000000000000", ok},  // initial_max_streams_uni 2^60
      {"0908d000000000000001", tpe}, // 2^60 + 1
  };
  for (const auto& [encoded, want] : table)
    CHECK(decode_from(hex(encoded), role::client, t) == want);
}

TEST_CASE("quic transport parameters: each server-only parameter from a client is "
          "TRANSPORT_PARAMETER_ERROR (18.2)") {
  const std::vector<std::byte> each[] = {
      hex("00080102030405060708"),                 // original_destination_connection_id
      hex("021000000000000000000000000000000000"), // stateless_reset_token
      preferred(8, 8),                             // preferred_address
      hex("1002ccdd"),                             // retry_source_connection_id
  };
  for (const auto& v : each) {
    transport_parameters t;
    CHECK(decode_from(v, role::server, t) == transport_error::no_error);
    CHECK(decode_from(v, role::client, t) == transport_error::transport_parameter_error);
  }
}

TEST_CASE("quic transport parameters: preferred_address parses; a zero-length ID or a value "
          "cut short is TRANSPORT_PARAMETER_ERROR (18.2)") {
  const auto tpe = transport_error::transport_parameter_error;
  transport_parameters t;
  REQUIRE(decode_from(preferred(8, 8), role::server, t) == transport_error::no_error);
  CHECK(t.has_preferred_address);
  CHECK(decode_from(preferred(20, 20), role::server, t) == transport_error::no_error);
  CHECK(decode_from(preferred(0, 0), role::server, t) == tpe);     // a zero-length ID
  CHECK(decode_from(preferred(21, 21), role::server, t) == tpe);   // past 20
  CHECK(decode_from(preferred(8, 9), role::server, t) == tpe);     // its length says one more
  CHECK(decode_from(preferred(8, 8, 1), role::server, t) == tpe);  // the token cut
  CHECK(decode_from(preferred(8, 8, 17), role::server, t) == tpe); // into the ID
  transport_parameters fresh;
  CHECK(decode_from(preferred(0, 0), role::server, fresh) == tpe);
  CHECK(!fresh.has_preferred_address);
}
