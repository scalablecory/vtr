// The GPSDO HAT protocol codec: CRC-32C against published vectors, the frame encoder and
// the incremental decoder (byte by byte, random chunks, noise, every corrupted byte,
// boundary lengths), every payload type's round trip and every decoder rejection, and the
// text sentences against checksums computed by an independent implementation.
#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

#include <vtr/hatproto/config.hpp>
#include <vtr/hatproto/crc32c.hpp>
#include <vtr/hatproto/frame.hpp>
#include <vtr/hatproto/payloads.hpp>
#include <vtr/hatproto/text.hpp>
#include <vtr/testing/error_texts.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr::hatproto;

TEST_CASE("each error of the codec and each refusal of the board has a text") {
  CHECK_EQ(vtr::testing::error_text_fault(error::no_room, error::bad_checksum), "");
  CHECK_EQ(vtr::testing::error_text_fault(fault::bad_crc, fault::update_failed), "");
}

namespace {

using bytes_t = std::vector<std::byte>;

std::span<const std::byte> as_bytes(std::string_view s) {
  return std::as_bytes(std::span(s.data(), s.size()));
}

bytes_t of(std::initializer_list<int> v) {
  bytes_t b;
  for (int x : v)
    b.push_back(static_cast<std::byte>(x));
  return b;
}

struct rng {
  std::uint64_t s;
  std::uint64_t next() {
    s += 0x9E3779B97F4A7C15ull;
    std::uint64_t z = s;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
  }
  std::size_t below(std::size_t n) { return static_cast<std::size_t>(next() % n); }
};

bytes_t frame_of(frame_type t, std::uint16_t seq, std::span<const std::byte> payload) {
  bytes_t out(max_frame);
  const auto n = encode_frame(out, t, seq, payload);
  REQUIRE(n.has_value());
  out.resize(*n);
  return out;
}

// A frame with arbitrary header fields and a correct CRC (for versions and lengths the
// encoder refuses to write).
bytes_t raw_frame(std::uint8_t version, std::uint8_t type, std::uint16_t len_field,
                  std::size_t payload_size) {
  bytes_t f = of({0x56, 0x54, version, type, 0x01, 0x00, len_field & 0xff, len_field >> 8});
  for (std::size_t i = 0; i < payload_size; ++i)
    f.push_back(static_cast<std::byte>(i * 7 + 1));
  const std::uint32_t c = crc32c(std::span<const std::byte>(f).subspan(2));
  for (int i = 0; i < 4; ++i)
    f.push_back(static_cast<std::byte>(c >> (8 * i)));
  return f;
}

struct seen {
  frame_type type;
  std::uint16_t seq;
  bytes_t payload;
};

// Feeds `stream` in chunks whose sizes `chunk` chooses; collects every frame.
template <class Chunk>
std::vector<seen> drain(frame_decoder& d, std::span<const std::byte> stream, Chunk chunk) {
  std::vector<seen> out;
  std::size_t pos = 0;
  while (pos < stream.size()) {
    const std::size_t n = std::min(chunk(), stream.size() - pos);
    std::span<const std::byte> in = stream.subspan(pos, n);
    while (auto f = d.next(in))
      out.push_back({f->type, f->seq, bytes_t(f->payload.begin(), f->payload.end())});
    CHECK(in.empty());
    pos += n;
  }
  return out;
}

std::vector<seen> drain_all(frame_decoder& d, std::span<const std::byte> stream) {
  return drain(d, stream, [&] { return stream.size() + 1; });
}

void append(bytes_t& a, std::span<const std::byte> b) { a.insert(a.end(), b.begin(), b.end()); }

void append_zeros(bytes_t& a, std::size_t n) { a.insert(a.end(), n, std::byte{0}); }

// Encodes `m`, decodes it, encodes the result: the two encodings must be the same bytes,
// and every proper prefix and the payload with one byte more must be refused.
template <class M>
bytes_t round_trip(const M& m, M& back) {
  std::array<std::byte, max_payload> buf{};
  const auto n = encode(buf, m);
  REQUIRE(n.has_value());
  const std::span<const std::byte> p(buf.data(), *n);
  REQUIRE(decode(p, back).has_value());
  std::array<std::byte, max_payload> again{};
  const auto n2 = encode(again, back);
  REQUIRE(n2.has_value());
  CHECK_EQ(*n2, *n);
  CHECK(std::memcmp(buf.data(), again.data(), *n) == 0);
  for (std::size_t k = 0; k < *n; ++k) {
    M t{};
    CHECK(!decode(p.first(k), t).has_value());
  }
  bytes_t longer(p.begin(), p.end());
  longer.push_back(std::byte{0});
  M t{};
  CHECK(!decode(longer, t).has_value());
  // One byte short of room is refused.
  if (*n > 0) {
    std::array<std::byte, max_payload> small{};
    CHECK(encode(std::span(small).first(*n - 1), m).error() == error::no_room);
  }
  return bytes_t(p.begin(), p.end());
}

template <class M>
error decode_error(const bytes_t& p) {
  M m{};
  const auto r = decode(p, m);
  REQUIRE(!r.has_value());
  return r.error();
}

template <class M>
bytes_t payload_of(const M& m) {
  std::array<std::byte, max_payload> buf{};
  const auto n = encode(buf, m);
  REQUIRE(n.has_value());
  return bytes_t(buf.begin(), buf.begin() + static_cast<std::ptrdiff_t>(*n));
}

hello sample_hello() {
  hello h;
  h.board_revision = 3;
  h.firmware = {1, 2, 345};
  h.slot = 1;
  h.capabilities = capability::cross | capability::marker | (1u << 30);
  REQUIRE(h.set_receiver_firmware("LC29HDANR11A03S_RSA"));
  return h;
}

epoch sample_epoch(std::size_t members) {
  epoch e;
  e.tai_seconds = 1'797'000'037;
  e.mode = mode::lock;
  e.edges = edge::gnss | edge::ensemble;
  e.gnss_offset = -123456789;
  e.ocxo_offset = 42;
  e.ensemble_offset = std::numeric_limits<std::int64_t>::min();
  e.time_uncertainty = 0xFFFFFFFFFFFFFFFFull;
  e.member_count = static_cast<std::uint8_t>(members);
  for (std::size_t i = 0; i < members; ++i)
    e.members[i] = member{static_cast<std::uint8_t>(i),
                          (i % 2) == 0,
                          static_cast<std::int64_t>(i) * -1000 - 1,
                          i * 3 + 7,
                          std::numeric_limits<std::int64_t>::max() - static_cast<std::int64_t>(i),
                          i + 99,
                          i == 0 ? weight_one : static_cast<std::uint32_t>(i * 1000)};
  return e;
}

cross sample_cross(std::size_t markers) {
  cross x;
  x.tai_seconds = -5;
  x.flags = cross_flag::all;
  x.ensemble_pps = {0xFFFFFFFFFFFFFFFFull, 0x80000000u};
  x.gnss_pps = {12345, 1};
  x.pi_frequency = -987654321;
  x.pi_frequency_uncertainty = 5;
  x.marker_count = static_cast<std::uint8_t>(markers);
  for (std::size_t i = 0; i < markers; ++i)
    x.markers[i] = marker{static_cast<std::uint32_t>(i + 1),
                          i == 0 ? 0 : scaled_ns_per_second - static_cast<scaled_ns>(i),
                          {i * 100000, static_cast<std::uint32_t>(i * 0x1000000)}};
  return x;
}

stability_table sample_table(std::size_t points) {
  stability_table t;
  t.member = member_id::ocxo;
  t.statistic = statistic::tdev;
  t.point_count = static_cast<std::uint8_t>(points);
  for (std::size_t i = 0; i < points; ++i)
    t.points[i] = {(i + 1) * 1'000'000'000ull, 1e-12 / static_cast<double>(i + 1),
                   0.5e-12 / static_cast<double>(i + 1), 2e-12 / static_cast<double>(i + 1)};
  return t;
}

} // namespace

// ---- CRC-32C ----

constexpr std::array<std::byte, 9> check_input = [] {
  std::array<std::byte, 9> a{};
  for (std::size_t i = 0; i < 9; ++i)
    a[i] = static_cast<std::byte>('1' + i);
  return a;
}();
static_assert(crc32c(check_input) == 0xE3069283u);
static_assert(crc32c_final(crc32c_update_bytewise(crc32c_init, check_input)) == 0xE3069283u);

TEST_CASE("crc32c: the check value of 123456789 is 0xE3069283") {
  CHECK_EQ(crc32c(as_bytes("123456789")), 0xE3069283u);
  CHECK_EQ(crc32c_final(crc32c_update_bytewise(crc32c_init, as_bytes("123456789"))), 0xE3069283u);
  CHECK_EQ(crc32c({}), 0u);
}

TEST_CASE("crc32c: the RFC 3720 B.4 vectors") {
  bytes_t zeros(32, std::byte{0}), ones(32, std::byte{0xff}), inc(32), dec(32);
  for (int i = 0; i < 32; ++i) {
    inc[i] = static_cast<std::byte>(i);
    dec[i] = static_cast<std::byte>(31 - i);
  }
  CHECK_EQ(crc32c(zeros), 0x8A9136AAu);
  CHECK_EQ(crc32c(ones), 0x62A8AB43u);
  CHECK_EQ(crc32c(inc), 0x46DD794Eu);
  CHECK_EQ(crc32c(dec), 0x113FDB5Cu);
  // The iSCSI read command PDU of B.4.
  const bytes_t pdu = of({0x01, 0xc0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,    0, 0, 0, 0,
                          0x14, 0,    0, 0, 0, 0, 4, 0, 0, 0, 0, 0x14, 0, 0, 0, 0x18,
                          0x28, 0,    0, 0, 0, 0, 0, 0, 2, 0, 0, 0,    0, 0, 0, 0});
  CHECK_EQ(crc32c(pdu), 0xD9963A56u);
}

TEST_CASE("crc32c: slice-by-8 agrees with byte at a time at every length and alignment") {
  rng r{1};
  bytes_t data(300);
  for (auto& b : data)
    b = static_cast<std::byte>(r.next());
  for (std::size_t off = 0; off < 8; ++off)
    for (std::size_t len = 0; len + off <= data.size(); ++len) {
      const auto s = std::span<const std::byte>(data).subspan(off, len);
      CHECK_EQ(crc32c_update(crc32c_init, s), crc32c_update_bytewise(crc32c_init, s));
    }
}

TEST_CASE("crc32c: an update in pieces equals one pass") {
  const auto s = as_bytes("The quick brown fox jumps over the lazy dog, twice over.");
  for (std::size_t cut = 0; cut <= s.size(); ++cut) {
    const std::uint32_t a = crc32c_update(crc32c_init, s.first(cut));
    CHECK_EQ(crc32c_final(crc32c_update(a, s.subspan(cut))), crc32c(s));
  }
}

// ---- frame encoder ----

TEST_CASE("frame: encode writes sync, version, type, sequence, length, payload and CRC") {
  const bytes_t p = of({0x31});
  const bytes_t f = frame_of(frame_type::ack, 0x1234, p);
  // The CRC is from an independent bitwise CRC-32C of 01 7e 34 12 01 00 31.
  CHECK(f == of({0x56, 0x54, 0x01, 0x7e, 0x34, 0x12, 0x01, 0x00, 0x31, 0x12, 0x14, 0xbb, 0xd4}));
}

TEST_CASE("frame: encode takes payloads of 0 and 1024 bytes and refuses 1025") {
  bytes_t big(max_payload + 1, std::byte{0xaa});
  bytes_t out(max_frame + 1);
  CHECK_EQ(*encode_frame(out, frame_type::hello, 1, {}), header_size + crc_size);
  CHECK_EQ(*encode_frame(out, frame_type::hello, 1, std::span(big).first(max_payload)), max_frame);
  CHECK(encode_frame(out, frame_type::hello, 1, big).error() == error::too_long);
  CHECK(seal_frame(out, frame_type::hello, 1, max_payload + 1).error() == error::too_long);
}

TEST_CASE("frame: encode refuses a buffer one byte short") {
  const bytes_t p(10, std::byte{1});
  bytes_t out(header_size + p.size() + crc_size - 1);
  CHECK(encode_frame(out, frame_type::hello, 1, p).error() == error::no_room);
  out.push_back(std::byte{});
  CHECK(encode_frame(out, frame_type::hello, 1, p).has_value());
}

TEST_CASE("frame: encode moves a payload that already lies in the output") {
  bytes_t out(64);
  for (std::size_t i = 0; i < 20; ++i)
    out[i] = static_cast<std::byte>(i + 1);
  const bytes_t want = frame_of(frame_type::epoch, 9, std::span(out).first(20));
  CHECK(encode_frame(out, frame_type::epoch, 9, std::span(out).first(20)).has_value());
  CHECK(std::memcmp(out.data(), want.data(), want.size()) == 0);
}

// ---- frame decoder ----

TEST_CASE("frame decoder: a frame whole and byte by byte") {
  const bytes_t p = of({1, 2, 3, 4, 5});
  const bytes_t f = frame_of(frame_type::cross, 77, p);
  for (std::size_t chunk : {f.size(), std::size_t{1}}) {
    frame_decoder d;
    const auto got = drain(d, f, [&] { return chunk; });
    REQUIRE(got.size() == 1);
    CHECK(got[0].type == frame_type::cross);
    CHECK_EQ(got[0].seq, 77);
    CHECK(got[0].payload == p);
    CHECK_EQ(d.counters().frames, 1u);
    CHECK_EQ(d.buffered(), 0u);
  }
}

TEST_CASE("frame decoder: many frames in random chunks with idle bytes and noise between") {
  for (std::uint64_t seed = 1; seed <= 20; ++seed) {
    rng r{seed};
    bytes_t stream;
    std::vector<seen> sent;
    for (int i = 0; i < 40; ++i) {
      // Idle bytes, and sometimes random noise (which may hold false syncs).
      append_zeros(stream, r.below(20));
      if (r.below(3) == 0)
        for (std::size_t k = r.below(64); k > 0; --k)
          stream.push_back(static_cast<std::byte>(r.next()));
      const std::size_t len = r.below(8) == 0 ? max_payload : r.below(200);
      bytes_t p(len);
      for (auto& b : p)
        b = static_cast<std::byte>(r.next());
      const auto type = static_cast<frame_type>(r.next());
      const auto seq = static_cast<std::uint16_t>(r.next());
      append(stream, frame_of(type, seq, p));
      sent.push_back({type, seq, p});
    }
    // Enough idle bytes to finish a false frame begun in the last noise.
    append_zeros(stream, max_frame);
    frame_decoder d;
    const auto got = drain(d, stream, [&] { return 1 + r.below(300); });
    REQUIRE(got.size() == sent.size());
    for (std::size_t i = 0; i < got.size(); ++i) {
      CHECK(got[i].type == sent[i].type);
      CHECK_EQ(got[i].seq, sent[i].seq);
      CHECK(got[i].payload == sent[i].payload);
    }
    CHECK_EQ(d.counters().frames, sent.size());
    CHECK_EQ(d.buffered(), 0u);
  }
}

TEST_CASE("frame decoder: every corrupted byte drops that frame only, and is counted") {
  const bytes_t a = frame_of(frame_type::epoch, 1, of({10, 11, 12, 13, 14, 15, 16, 17}));
  const bytes_t b = frame_of(frame_type::cross, 2, of({20, 21, 22}));
  for (std::size_t pos = 0; pos < a.size(); ++pos)
    for (int bit = 0; bit < 8; ++bit) {
      bytes_t stream = a;
      stream[pos] ^= static_cast<std::byte>(1 << bit);
      append(stream, b);
      append_zeros(stream, max_frame);
      frame_decoder d;
      const auto got = drain_all(d, stream);
      REQUIRE(got.size() == 1);
      CHECK(got[0].type == frame_type::cross);
      CHECK_EQ(got[0].seq, 2);
      const auto& c = d.counters();
      // The length's high byte 0x04 and up makes over 1024; every other change past the
      // version is caught by the CRC.
      const bool too_long = pos == 7 && bit >= 2;
      if (pos >= 2)
        CHECK_EQ(c.bad_version + c.bad_length + c.bad_crc, 1u);
      if (pos == 2)
        CHECK_EQ(c.bad_version, 1u);
      CHECK_EQ(c.bad_length, too_long ? 1u : 0u);
      if (pos >= 3 && !too_long)
        CHECK_EQ(c.bad_crc, 1u);
    }
}

TEST_CASE("frame decoder: a length of 1024 decodes and 1025 is dropped as bad_length") {
  bytes_t stream = raw_frame(1, 0x10, 1025, 0);
  append(stream, raw_frame(1, 0x10, 1024, 1024));
  append(stream, raw_frame(1, 0x11, 0, 0));
  frame_decoder d;
  const auto got = drain_all(d, stream);
  REQUIRE(got.size() == 2);
  CHECK_EQ(got[0].payload.size(), max_payload);
  CHECK_EQ(got[1].payload.size(), 0u);
  CHECK_EQ(d.counters().bad_length, 1u);
  // 0xFFFF, the largest the field holds, too.
  frame_decoder e;
  bytes_t s2 = raw_frame(1, 0x10, 0xFFFF, 0);
  append(s2, raw_frame(1, 0x11, 3, 3));
  CHECK_EQ(drain_all(e, s2).size(), 1u);
  CHECK_EQ(e.counters().bad_length, 1u);
}

TEST_CASE("frame decoder: another version is dropped and counted, its CRC notwithstanding") {
  bytes_t stream = raw_frame(2, 0x01, 4, 4);
  append(stream, raw_frame(0, 0x01, 4, 4));
  append(stream, raw_frame(1, 0x01, 4, 4));
  frame_decoder d;
  CHECK_EQ(drain_all(d, stream).size(), 1u);
  CHECK_EQ(d.counters().bad_version, 2u);
}

TEST_CASE("frame decoder: a bad CRC is dropped and counted") {
  bytes_t f = frame_of(frame_type::hello, 5, of({1, 2, 3}));
  f.back() ^= std::byte{0x80};
  bytes_t stream = f;
  append(stream, frame_of(frame_type::hello, 6, of({1, 2, 3})));
  frame_decoder d;
  const auto got = drain_all(d, stream);
  REQUIRE(got.size() == 1);
  CHECK_EQ(got[0].seq, 6);
  CHECK_EQ(d.counters().bad_crc, 1u);
}

TEST_CASE("frame decoder: idle bytes are skipped and counted as noise") {
  bytes_t stream;
  append_zeros(stream, 100);
  append(stream, frame_of(frame_type::ack, 1, of({0x20})));
  append_zeros(stream, 50);
  frame_decoder d;
  CHECK_EQ(drain(d, stream, [] { return std::size_t{7}; }).size(), 1u);
  CHECK_EQ(d.counters().noise_bytes, 150u);
  CHECK_EQ(d.counters().bad_crc + d.counters().bad_length + d.counters().bad_version, 0u);
}

TEST_CASE("frame decoder: a frame behind a false sync in noise is still found") {
  // Noise that looks like a header claiming 1024 bytes swallows the real frame; its CRC
  // fails once the bytes arrive, and the bytes after the false sync are searched again.
  bytes_t stream = of({0x56, 0x54, 0x01, 0x10, 0x00, 0x00, 0x00, 0x04});
  append(stream, frame_of(frame_type::receiver, 3, of({9, 9})));
  frame_decoder d;
  CHECK(drain_all(d, stream).empty()); // held: the false frame is not complete yet
  CHECK(d.buffered() > 0);
  bytes_t idle;
  append_zeros(idle, max_frame);
  const auto got = drain_all(d, idle);
  REQUIRE(got.size() == 1);
  CHECK_EQ(got[0].seq, 3);
  CHECK_EQ(d.counters().bad_crc, 1u);
}

TEST_CASE("frame decoder: a false sync right before a sync (0x56 0x56 0x54) loses nothing") {
  bytes_t stream = of({0x56, 0x56});
  append(stream, frame_of(frame_type::ack, 4, of({1})));
  bytes_t s2 = of({0x56, 0x54, 0x56});
  append(s2, frame_of(frame_type::ack, 5, of({1})));
  frame_decoder d;
  CHECK_EQ(drain(d, stream, [] { return std::size_t{1}; }).size(), 1u);
  CHECK_EQ(drain(d, s2, [] { return std::size_t{1}; }).size(), 1u);
  CHECK_EQ(d.counters().frames, 2u);
}

TEST_CASE("frame decoder: two frames in one chunk come out of successive calls") {
  bytes_t stream = frame_of(frame_type::ack, 1, of({1}));
  append(stream, frame_of(frame_type::ack, 2, of({1})));
  frame_decoder d;
  std::span<const std::byte> in(stream);
  const auto f1 = d.next(in);
  REQUIRE(f1.has_value());
  CHECK_EQ(f1->seq, 1);
  const auto f2 = d.next(in);
  REQUIRE(f2.has_value());
  CHECK_EQ(f2->seq, 2);
  CHECK(in.empty());
  CHECK(!d.next(in).has_value());
}

TEST_CASE("frame decoder: an unknown type is passed up with its type") {
  frame_decoder d;
  const auto got = drain_all(d, frame_of(static_cast<frame_type>(0x55), 8, {}));
  REQUIRE(got.size() == 1);
  CHECK_EQ(static_cast<int>(got[0].type), 0x55);
  CHECK(!known_type(got[0].type));
  CHECK(known_type(frame_type::gnss_bridge));
}

TEST_CASE("frame decoder: reset forgets a partial frame") {
  const bytes_t f = frame_of(frame_type::ack, 1, of({1}));
  frame_decoder d;
  CHECK(drain_all(d, std::span(f).first(6)).empty());
  CHECK_EQ(d.buffered(), 6u);
  d.reset();
  CHECK_EQ(d.buffered(), 0u);
  CHECK_EQ(drain_all(d, f).size(), 1u);
}

// ---- payloads: round trips ----

TEST_CASE("payload: hello round trip") {
  hello back;
  const auto p = round_trip(sample_hello(), back);
  CHECK_EQ(p.size(), 14u + 19u);
  CHECK_EQ(back.board_revision, 3);
  CHECK(back.firmware == (version_triple{1, 2, 345}));
  CHECK_EQ(back.slot, 1);
  CHECK_EQ(back.capabilities, capability::cross | capability::marker | (1u << 30));
  CHECK_EQ(back.receiver_firmware(), std::string_view("LC29HDANR11A03S_RSA"));
  hello empty;
  round_trip(empty, back);
  CHECK(back.receiver_firmware().empty());
}

TEST_CASE("payload: epoch round trip with no members and with eight") {
  for (std::size_t n : {std::size_t{0}, std::size_t{1}, epoch::max_members}) {
    const epoch e = sample_epoch(n);
    epoch back;
    const auto p = round_trip(e, back);
    CHECK_EQ(p.size(), epoch::fixed_size + n * epoch::member_size);
    CHECK_EQ(back.tai_seconds, e.tai_seconds);
    CHECK(back.mode == mode::lock);
    CHECK_EQ(back.edges, e.edges);
    CHECK_EQ(back.gnss_offset, e.gnss_offset);
    CHECK_EQ(back.ocxo_offset, e.ocxo_offset);
    CHECK_EQ(back.ensemble_offset, e.ensemble_offset);
    CHECK(back.time_uncertainty == e.time_uncertainty);
    CHECK_EQ(back.member_count, n);
    for (std::size_t i = 0; i < n; ++i)
      CHECK(back.members[i] == e.members[i]);
  }
}

TEST_CASE("payload: cross round trip with no markers and with eight") {
  for (std::size_t n : {std::size_t{0}, cross::max_markers}) {
    const cross x = sample_cross(n);
    cross back;
    const auto p = round_trip(x, back);
    CHECK_EQ(p.size(), cross::fixed_size + n * cross::marker_size);
    CHECK_EQ(back.tai_seconds, -5);
    CHECK_EQ(back.flags, cross_flag::all);
    CHECK(back.ensemble_pps == x.ensemble_pps);
    CHECK(back.gnss_pps == x.gnss_pps);
    CHECK_EQ(back.pi_frequency, x.pi_frequency);
    CHECK(back.pi_frequency_uncertainty == x.pi_frequency_uncertainty);
    CHECK_EQ(back.marker_count, n);
    for (std::size_t i = 0; i < n; ++i)
      CHECK(back.markers[i] == x.markers[i]);
  }
}

TEST_CASE("payload: stability request and table round trips, up to 31 points") {
  stability_request rq{member_id::pi_clock, statistic::totdev}, rb;
  CHECK_EQ(round_trip(rq, rb).size(), 2u);
  CHECK_EQ(rb.member, member_id::pi_clock);
  CHECK(rb.statistic == statistic::totdev);
  for (std::size_t n : {std::size_t{0}, std::size_t{1}, stability_table::max_points}) {
    const stability_table t = sample_table(n);
    stability_table back;
    const auto p = round_trip(t, back);
    CHECK_EQ(p.size(), stability_table::fixed_size + n * stability_table::point_size);
    CHECK(back.statistic == statistic::tdev);
    CHECK_EQ(back.point_count, n);
    for (std::size_t i = 0; i < n; ++i)
      CHECK(back.points[i] == t.points[i]);
  }
  // The largest table still fits a frame.
  CHECK(stability_table::fixed_size + stability_table::max_points * stability_table::point_size <=
        max_payload);
}

TEST_CASE("payload: receiver round trip") {
  receiver v;
  v.tai_seconds = 1'800'000'000;
  v.has_quantization = true;
  v.quantization = -3 * scaled_ns_per_ns;
  v.survey = survey_state::fixed;
  v.survey_seconds = 86400;
  v.survey_accuracy_mm = 1500;
  v.alarms = receiver_alarm::jamming | (1u << 31);
  receiver back;
  CHECK_EQ(round_trip(v, back).size(), receiver::size);
  CHECK(back.has_quantization);
  CHECK_EQ(back.quantization, v.quantization);
  CHECK(back.survey == survey_state::fixed);
  CHECK_EQ(back.survey_seconds, 86400u);
  CHECK_EQ(back.survey_accuracy_mm, 1500u);
  CHECK_EQ(back.alarms, v.alarms);
}

TEST_CASE("payload: firmware update payloads round trip") {
  fw_begin b;
  b.image_size = 123456;
  for (std::size_t i = 0; i < 32; ++i)
    b.sha256[i] = static_cast<std::byte>(i * 9);
  b.version = {2, 0, 1};
  fw_begin bb;
  CHECK_EQ(round_trip(b, bb).size(), fw_begin::size);
  CHECK(bb.sha256 == b.sha256);
  CHECK(bb.version == b.version);
  CHECK_EQ(bb.image_size, 123456u);

  bytes_t data(fw_chunk::max_data);
  for (std::size_t i = 0; i < data.size(); ++i)
    data[i] = static_cast<std::byte>(i);
  for (std::size_t n : {std::size_t{1}, fw_chunk::max_data}) {
    fw_chunk c{0x10000, std::span(data).first(n)}, cb;
    const auto p = round_trip(c, cb);
    CHECK_EQ(p.size(), fw_chunk::fixed_size + n);
    CHECK_EQ(cb.offset, 0x10000u);
    // cb.data borrowed round_trip's buffer, now gone: decode from p, which lives here.
    REQUIRE(decode(p, cb).has_value());
    CHECK(cb.data.data() == p.data() + fw_chunk::fixed_size);
    CHECK(std::ranges::equal(cb.data, c.data));
  }
  // A full chunk makes a full frame.
  CHECK_EQ(fw_chunk::fixed_size + fw_chunk::max_data, max_payload);

  fw_commit cm;
  CHECK(round_trip(cm, cm).empty());
  fw_status_request sr;
  CHECK(round_trip(sr, sr).empty());
  fw_status s{fw_state::failed, 99999, fw_result::bad_hash}, sb;
  CHECK_EQ(round_trip(s, sb).size(), fw_status::size);
  CHECK(sb.state == fw_state::failed);
  CHECK_EQ(sb.received, 99999u);
  CHECK(sb.result == fw_result::bad_hash);
}

TEST_CASE("payload: gnss_bridge, ack and error round trips") {
  for (bool enter : {false, true})
    for (bool boot : {false, true}) {
      gnss_bridge g{enter, boot}, gb;
      CHECK_EQ(round_trip(g, gb).size(), 2u);
      CHECK_EQ(gb.enter, enter);
      CHECK_EQ(gb.boot_download, boot);
    }
  ack a{frame_type::config}, ab;
  CHECK_EQ(round_trip(a, ab).size(), 1u);
  CHECK(ab.request == frame_type::config);
  error_reply e{fault::update_failed, frame_type::fw_commit}, eb;
  CHECK_EQ(round_trip(e, eb).size(), 2u);
  CHECK(eb.fault == fault::update_failed);
  CHECK(eb.request == frame_type::fw_commit);
}

TEST_CASE("payload: a message through encode_frame and the decoder") {
  bytes_t out(max_frame);
  const auto n = encode_frame(out, 0xBEEF, sample_epoch(3));
  REQUIRE(n.has_value());
  frame_decoder d;
  const auto got = drain_all(d, std::span(out).first(*n));
  REQUIRE(got.size() == 1);
  CHECK(got[0].type == frame_type::epoch);
  CHECK_EQ(got[0].seq, 0xBEEF);
  epoch e;
  REQUIRE(decode(got[0].payload, e).has_value());
  CHECK_EQ(e.member_count, 3);
  CHECK(encode_frame(std::span(out).first(*n - 1), 1, sample_epoch(3)).error() == error::no_room);
  CHECK(encode_frame(std::span(out).first(11), 1, ack{}).error() == error::no_room);
}

// ---- payloads: rejections ----

TEST_CASE("decode hello: refuses a count over 48, a count past the end, bad text, bad slot") {
  bytes_t p = payload_of(sample_hello());
  bytes_t q = p;
  q[13] = std::byte{49};
  q.resize(14 + 49, std::byte{'a'});
  CHECK(decode_error<hello>(q) == error::bad_count);
  q = p;
  q[13] = std::byte{20}; // one more than the bytes that follow
  CHECK(decode_error<hello>(q) == error::bad_count);
  q = p;
  q[13] = std::byte{18}; // one fewer: a byte trails
  CHECK(decode_error<hello>(q) == error::bad_count);
  q = p;
  q[14] = std::byte{0x0a};
  CHECK(decode_error<hello>(q) == error::bad_value);
  q = p;
  q[8] = std::byte{2};
  CHECK(decode_error<hello>(q) == error::bad_value);
  hello h = sample_hello();
  CHECK(!h.set_receiver_firmware(
      std::string_view("0123456789012345678901234567890123456789012345678")));
  h.receiver_fw[0] = '\x7f';
  std::array<std::byte, 128> buf{};
  CHECK(encode(buf, h).error() == error::bad_value);
}

TEST_CASE("decode epoch: refuses bad counts, mode, edges, member flags and weight") {
  const bytes_t p = payload_of(sample_epoch(2));
  bytes_t q = p;
  q[42] = std::byte{9};
  q.resize(epoch::fixed_size + 9 * epoch::member_size);
  CHECK(decode_error<epoch>(q) == error::bad_count);
  q = p;
  q[42] = std::byte{3};
  CHECK(decode_error<epoch>(q) == error::bad_count);
  q = p;
  q[42] = std::byte{1};
  CHECK(decode_error<epoch>(q) == error::bad_count);
  q = p;
  q[8] = std::byte{5};
  CHECK(decode_error<epoch>(q) == error::bad_value);
  q = p;
  q[9] = std::byte{8};
  CHECK(decode_error<epoch>(q) == error::bad_value);
  q = p;
  q[epoch::fixed_size + 1] = std::byte{2};
  CHECK(decode_error<epoch>(q) == error::bad_value);
  q = p;
  vtr::store_le32(q.data() + epoch::fixed_size + 34, weight_one + 1);
  CHECK(decode_error<epoch>(q) == error::bad_value);
  epoch e = sample_epoch(2);
  e.member_count = 9;
  std::array<std::byte, max_payload> buf{};
  CHECK(encode(buf, e).error() == error::bad_count);
}

TEST_CASE("decode cross: refuses bad counts, flags and marker offsets outside the second") {
  const bytes_t p = payload_of(sample_cross(2));
  bytes_t q = p;
  q[49] = std::byte{9};
  q.resize(cross::fixed_size + 9 * cross::marker_size);
  CHECK(decode_error<cross>(q) == error::bad_count);
  q = p;
  q[49] = std::byte{3};
  CHECK(decode_error<cross>(q) == error::bad_count);
  q = p;
  q[8] = std::byte{8};
  CHECK(decode_error<cross>(q) == error::bad_value);
  q = p;
  vtr::store_le64(q.data() + cross::fixed_size + 4, static_cast<std::uint64_t>(-1));
  CHECK(decode_error<cross>(q) == error::bad_value);
  q = p;
  vtr::store_le64(q.data() + cross::fixed_size + 4, scaled_ns_per_second);
  CHECK(decode_error<cross>(q) == error::bad_value);
}

TEST_CASE("decode stability: refuses bad statistic, counts, non-finite and disordered values") {
  CHECK(decode_error<stability_request>(of({1, 5})) == error::bad_value);
  const bytes_t p = payload_of(sample_table(3));
  bytes_t q = p;
  q[2] = std::byte{32};
  q.resize(stability_table::fixed_size + 32 * stability_table::point_size);
  CHECK(decode_error<stability_table>(q) == error::bad_count);
  q = p;
  q[2] = std::byte{4};
  CHECK(decode_error<stability_table>(q) == error::bad_count);
  q = p;
  q[1] = std::byte{5};
  CHECK(decode_error<stability_table>(q) == error::bad_value);
  auto with = [&](std::size_t field, double v) {
    bytes_t r = p;
    vtr::store_le64(r.data() + 3 + 32 + field, std::bit_cast<std::uint64_t>(v));
    return r;
  };
  CHECK(decode_error<stability_table>(with(8, std::numeric_limits<double>::quiet_NaN())) ==
        error::bad_value);
  CHECK(decode_error<stability_table>(with(16, std::numeric_limits<double>::infinity())) ==
        error::bad_value);
  CHECK(decode_error<stability_table>(with(24, -std::numeric_limits<double>::infinity())) ==
        error::bad_value);
  CHECK(decode_error<stability_table>(with(16, 1.0)) == error::bad_value); // lower > value
  CHECK(decode_error<stability_table>(with(24, 0.0)) == error::bad_value); // upper < value
  CHECK(decode_error<stability_table>(with(16, -1e-30)) == error::bad_value);
  bytes_t r = p;
  vtr::store_le64(r.data() + 3 + 32, 1'000'000'000); // tau equal to the one before
  CHECK(decode_error<stability_table>(r) == error::bad_value);
  r = p;
  vtr::store_le64(r.data() + 3, 0); // tau zero
  CHECK(decode_error<stability_table>(r) == error::bad_value);
}

TEST_CASE("decode receiver, fw_status, gnss_bridge, error: refuse values out of range") {
  receiver v;
  bytes_t p = payload_of(v);
  bytes_t q = p;
  q[17] = std::byte{4};
  CHECK(decode_error<receiver>(q) == error::bad_value);
  q = p;
  q[8] = std::byte{2};
  CHECK(decode_error<receiver>(q) == error::bad_value);
  CHECK(decode_error<fw_status>(of({5, 0, 0, 0, 0, 0})) == error::bad_value);
  CHECK(decode_error<fw_status>(of({0, 0, 0, 0, 0, 5})) == error::bad_value);
  CHECK(decode_error<gnss_bridge>(of({2, 0})) == error::bad_value);
  CHECK(decode_error<gnss_bridge>(of({0, 2})) == error::bad_value);
  CHECK(decode_error<error_reply>(of({0, 0x20})) == error::bad_value);
  CHECK(decode_error<error_reply>(of({6, 0x20})) == error::bad_value);
  CHECK(decode_error<fw_commit>(of({0})) == error::trailing);
  CHECK(decode_error<fw_status_request>(of({0})) == error::trailing);
  CHECK(decode_error<ack>(bytes_t{}) == error::truncated);
  CHECK(decode_error<ack>(of({1, 2})) == error::trailing);
}

TEST_CASE("decode fw_begin and fw_chunk: refuse an empty image and chunk counts out of range") {
  fw_begin b;
  b.image_size = 1;
  bytes_t p = payload_of(b);
  vtr::store_le32(p.data(), 0);
  CHECK(decode_error<fw_begin>(p) == error::bad_value);
  CHECK(decode_error<fw_chunk>(of({0, 0, 0, 0, 0, 0})) == error::bad_count); // no data
  CHECK(decode_error<fw_chunk>(of({0, 0, 0, 0, 2, 0, 1})) == error::bad_count);
  CHECK(decode_error<fw_chunk>(of({0, 0, 0, 0, 1, 0, 1, 2})) == error::bad_count);
  bytes_t big = of({0, 0, 0, 0, 0xfb, 0x03}); // 1019
  big.resize(6 + 1019);
  CHECK(decode_error<fw_chunk>(big) == error::bad_count);
  CHECK(decode_error<fw_chunk>(of({0, 0, 0})) == error::truncated);
  std::array<std::byte, max_payload> buf{};
  CHECK(encode(buf, fw_chunk{}).error() == error::bad_count);
  CHECK(encode(buf, fw_begin{}).error() == error::bad_value);
}

// ---- config ----

TEST_CASE("config: values written and applied round trip, unknown keys skipped") {
  config_values v;
  v.present =
      config_values::bit(config_key::uart_baud) | config_values::bit(config_key::outputs) |
      config_values::bit(config_key::cable_delay) | config_values::bit(config_key::survey_mode) |
      config_values::bit(config_key::fixed_position) | config_values::bit(config_key::pi_clock_hz);
  v.uart_baud = 921600;
  v.outputs = output::pvtrt | output::ensemble_10mhz;
  v.cable_delay = -25 * scaled_ns_per_ns;
  v.survey_mode = survey_mode::fixed;
  v.fixed_position[0] = 4'000'000'000;
  v.fixed_position[1] = -1;
  v.fixed_position[2] = 5'000'000'000;
  v.pi_clock_hz = 100000;
  std::array<std::byte, max_payload> buf{};
  config_writer w(buf, config_op::set);
  REQUIRE(write(w, v).has_value());
  const std::byte future[] = {std::byte{1}, std::byte{2}};
  REQUIRE(w.add(0x7001, future).has_value()); // a key a newer peer knows
  const auto n = w.finish();
  REQUIRE(n.has_value());
  config_frame f;
  REQUIRE(decode(std::span<const std::byte>(buf.data(), *n), f).has_value());
  CHECK(f.op() == config_op::set);
  CHECK_EQ(f.count(), 7u);
  config_values got;
  const auto st = apply(f, got);
  REQUIRE(st.has_value());
  CHECK_EQ(st->applied, 6u);
  CHECK_EQ(st->unknown, 1u);
  CHECK_EQ(got.present, v.present);
  CHECK_EQ(got.uart_baud, 921600u);
  CHECK_EQ(got.outputs, v.outputs);
  CHECK_EQ(got.cable_delay, v.cable_delay);
  CHECK(got.survey_mode == survey_mode::fixed);
  CHECK_EQ(got.fixed_position[0], v.fixed_position[0]);
  CHECK_EQ(got.fixed_position[1], -1);
  CHECK_EQ(got.fixed_position[2], v.fixed_position[2]);
  CHECK_EQ(got.pi_clock_hz, 100000u);
  // The entries in order, the unknown one last.
  auto c = f.entries();
  config_entry e;
  std::uint16_t last = 0;
  std::size_t k = 0;
  while (c.next(e)) {
    last = e.key;
    ++k;
  }
  CHECK_EQ(k, 7u);
  CHECK_EQ(last, 0x7001);
  CHECK_EQ(e.value.size(), 2u);
}

TEST_CASE("config: get lists keys, save has none, and both are refused by apply") {
  std::array<std::byte, 64> buf{};
  config_writer g(buf, config_op::get);
  REQUIRE(g.add_key(config_key::uart_baud).has_value());
  const std::byte one[] = {std::byte{1}};
  CHECK(g.add(config_key::outputs, one).error() == error::bad_value);
  const auto n = g.finish();
  REQUIRE(n.has_value());
  CHECK_EQ(*n, 5u);
  config_frame f;
  REQUIRE(decode(std::span<const std::byte>(buf.data(), *n), f).has_value());
  config_values v;
  CHECK(apply(f, v).error() == error::bad_value);
  config_writer s(buf, config_op::save);
  CHECK(s.add_key(1).error() == error::bad_count);
  CHECK_EQ(*s.finish(), 2u);
  REQUIRE(decode(std::span<const std::byte>(buf.data(), 2), f).has_value());
  CHECK(f.op() == config_op::save);
}

TEST_CASE("decode config: refuses bad op, counts past the end, values past the end, trailing") {
  CHECK(decode_error<config_frame>(of({4, 0})) == error::bad_value);
  CHECK(decode_error<config_frame>(of({1})) == error::truncated);
  CHECK(decode_error<config_frame>(of({1, 1})) == error::bad_count);
  CHECK(decode_error<config_frame>(of({1, 1, 1, 0})) == error::bad_count);
  CHECK(decode_error<config_frame>(of({1, 2, 1, 0, 0})) == error::bad_count);
  CHECK(decode_error<config_frame>(of({1, 1, 1, 0, 4, 0, 0, 0})) == error::truncated);
  CHECK(decode_error<config_frame>(of({1, 1, 1, 0, 0, 9})) == error::trailing);
  CHECK(decode_error<config_frame>(of({1, 0, 9})) == error::trailing);
  CHECK(decode_error<config_frame>(of({0, 1, 1, 0, 1, 7})) == error::bad_value); // get w/ value
  CHECK(decode_error<config_frame>(of({3, 1, 1, 0, 0})) == error::bad_count);    // save w/ key
  config_frame f;
  CHECK(decode(of({1, 0}), f).has_value());
  CHECK(decode(of({2, 2, 9, 9, 0, 1, 0, 0}), f).has_value());
}

TEST_CASE("config apply: a known key of the wrong size or range changes nothing") {
  config_values v;
  v.uart_baud = 230400;
  auto refused = [&](std::uint16_t key, const bytes_t& value) {
    std::array<std::byte, 64> buf{};
    config_writer w(buf, config_op::set);
    const std::byte ok[] = {std::byte{0}, std::byte{0x10}, std::byte{0x0e}, std::byte{0}};
    REQUIRE(w.add(config_key::uart_baud, ok).has_value()); // 921600, valid
    REQUIRE(w.add(key, value).has_value());
    config_frame f;
    REQUIRE(decode(std::span<const std::byte>(buf.data(), *w.finish()), f).has_value());
    return apply(f, v).error() == error::bad_value;
  };
  CHECK(refused(config_key::uart_baud, of({0, 0x96, 0, 0}))); // 38400
  CHECK(refused(config_key::uart_baud, of({0, 0x10, 0x0e}))); // three bytes
  CHECK(refused(config_key::outputs, of({0x20, 0, 0, 0})));   // undefined bit
  CHECK(refused(config_key::survey_mode, of({3})));
  CHECK(refused(config_key::cable_delay, of({1, 2, 3, 4, 5, 6, 7}))); // seven bytes
  CHECK(refused(config_key::fixed_position, bytes_t(23)));
  CHECK(refused(config_key::pi_clock_hz, bytes_t{}));
  CHECK_EQ(v.uart_baud, 230400u);
  CHECK_EQ(v.present, 0u);
  config_values bad;
  bad.present = config_values::bit(config_key::uart_baud);
  bad.uart_baud = 9600;
  std::array<std::byte, 64> buf{};
  config_writer w(buf, config_op::values);
  CHECK(write(w, bad).error() == error::bad_value);
}

TEST_CASE("config writer: 255 entries at most, values up to 255 bytes, within the payload") {
  std::array<std::byte, 2048> buf{};
  config_writer w(buf, config_op::set);
  for (int i = 0; i < 255; ++i)
    REQUIRE(w.add(static_cast<std::uint16_t>(0x100 + i), {}).has_value());
  CHECK(w.add(0x400, {}).error() == error::bad_count);
  CHECK_EQ(*w.finish(), 2u + 255u * 3u);
  config_frame f;
  REQUIRE(decode(std::span<const std::byte>(buf.data(), *w.finish()), f).has_value());
  CHECK_EQ(f.count(), 255u);

  const bytes_t big(256, std::byte{1});
  config_writer v(buf, config_op::set);
  CHECK(v.add(1, big).error() == error::too_long);
  REQUIRE(v.add(0x100, std::span(big).first(255)).has_value());
  REQUIRE(v.add(0x101, std::span(big).first(255)).has_value());
  REQUIRE(v.add(0x102, std::span(big).first(255)).has_value());
  // 2 + 3 * 258 = 776; another 258 would pass 1024.
  CHECK(v.add(0x103, std::span(big).first(255)).error() == error::no_room);
  REQUIRE(v.add(0x103, std::span(big).first(245)).has_value()); // exactly 1024
  CHECK_EQ(*v.finish(), max_payload);

  std::array<std::byte, 6> small{};
  config_writer s(small, config_op::set);
  CHECK(s.add(1, of({1, 2})).error() == error::no_room);
  config_writer none{std::span(small).first(1), config_op::set};
  CHECK(none.finish().error() == error::no_room);
}

// ---- text ----

namespace {
std::string_view text(const std::array<char, 128>& buf, size_result n) {
  REQUIRE(n.has_value());
  return {buf.data(), *n};
}
} // namespace

TEST_CASE("text: $PVTRT fields and checksum") {
  pvtrt t;
  t.time = {2026, 12, 12, 14, 46, 18};
  t.mode = mode::lock;
  t.gnss_offset = -(1234 * scaled_ns_per_ns + 32768);
  t.ocxo_offset = 0;
  t.uncertainty = 7 * 65536 + 6554;
  std::array<char, 128> buf{};
  // Checksum from an independent implementation.
  CHECK_EQ(text(buf, format_sentence(buf, t)),
           std::string_view("$PVTRT,144618,12,12,2026,L,-1234.500,0.000,,7.100*08\r\n"));
}

TEST_CASE("text: ns fields round half away from zero and never print -0.000") {
  std::array<char, 128> buf{};
  pvtrt t;
  t.time = {2026, 1, 2, 3, 4, 5};
  t.gnss_offset = -1;        // -0.0000153 ns
  t.ocxo_offset = 4096;      // 0.0625 ns exactly: half a thousandth up
  t.ensemble_offset = -4096; // and down
  auto s = text(buf, format_sentence(buf, t));
  CHECK(s.find(",0.000,0.063,-0.063,") != std::string_view::npos);
  t.gnss_offset = -33; // -0.000504 ns
  t.ocxo_offset = 32;  // 0.000488 ns
  t.ensemble_offset = 32768;
  s = text(buf, format_sentence(buf, t));
  CHECK(s.find(",-0.001,0.000,0.500,") != std::string_view::npos);
}

TEST_CASE("text: ns fields at 10^7 ns and beyond are empty, and the longest $PVTRT is 82") {
  std::array<char, 128> buf{};
  pvtrt t;
  t.time = {2099, 12, 31, 23, 59, 60};
  t.mode = mode::recovery;
  // The largest that rounds to 9999999.999 ns; one more rounds to 10^7.
  const scaled_ns max_text = 655'359'999'967;
  t.gnss_offset = -max_text;
  t.ocxo_offset = -max_text;
  t.ensemble_offset = -max_text;
  t.uncertainty = static_cast<std::uint64_t>(max_text);
  const auto s = text(buf, format_sentence(buf, t));
  CHECK_EQ(s.size(), max_sentence);
  CHECK(s.find("-9999999.999,-9999999.999,-9999999.999,9999999.999*") != std::string_view::npos);
  t.gnss_offset = -(max_text + 1);
  t.ocxo_offset = std::numeric_limits<std::int64_t>::min();
  t.ensemble_offset = std::numeric_limits<std::int64_t>::max();
  t.uncertainty = std::numeric_limits<std::uint64_t>::max();
  CHECK(text(buf, format_sentence(buf, t)).find(",R,,,,*") != std::string_view::npos);
}

TEST_CASE("text: $PVTRT refuses an invalid time or mode, and a short buffer") {
  std::array<char, 128> buf{};
  pvtrt t;
  t.time = {2026, 13, 1, 0, 0, 0};
  CHECK(format_sentence(buf, t).error() == error::bad_value);
  t.time = {2026, 1, 1, 24, 0, 0};
  CHECK(format_sentence(buf, t).error() == error::bad_value);
  t.time = {2026, 1, 1, 0, 0, 61};
  CHECK(format_sentence(buf, t).error() == error::bad_value);
  t.time = {2026, 1, 0, 0, 0, 0};
  CHECK(format_sentence(buf, t).error() == error::bad_value);
  t.time = {2026, 1, 1, 0, 0, 0};
  t.mode = static_cast<mode>(5);
  CHECK(format_sentence(buf, t).error() == error::bad_value);
  t.mode = mode::acquire;
  const std::size_t n = *format_sentence(buf, t);
  CHECK(format_sentence(std::span(buf).first(n - 1), t).error() == error::no_room);
  CHECK(format_sentence(std::span(buf).first(n), t).has_value());
}

TEST_CASE("text: $PVTRS fields and checksum") {
  pvtrs s;
  s.mode = mode::holdover;
  s.fix = 3;
  s.satellites = 9;
  s.receiver_resets = 2;
  s.holdover_1h = 150 * 65536;
  s.ocxo_temperature_mc = -5250;
  s.coarse = 123;
  s.fine = 456789;
  s.alarms = 0x12;
  std::array<char, 128> buf{};
  CHECK_EQ(text(buf, format_sentence(buf, s)),
           std::string_view("$PVTRS,H,3,09,2,150.000,-5.250,123,456789,00000012*26\r\n"));
  s.holdover_1h.reset();
  s.ocxo_temperature_mc.reset();
  CHECK(text(buf, format_sentence(buf, s)).find(",2,,,123,") != std::string_view::npos);
  // The longest fits.
  s.fix = 3;
  s.satellites = 99;
  s.receiver_resets = 65535;
  s.holdover_1h = 655'359'999'967;
  s.ocxo_temperature_mc = -100000;
  s.coarse = s.fine = s.alarms = 0xFFFFFFFFu;
  CHECK(text(buf, format_sentence(buf, s)).size() <= max_sentence);
  s.fix = 0;
  CHECK(format_sentence(buf, s).error() == error::bad_value);
  s.fix = 4;
  CHECK(format_sentence(buf, s).error() == error::bad_value);
  s.fix = 1;
  s.satellites = 100;
  CHECK(format_sentence(buf, s).error() == error::bad_value);
  s.satellites = 0;
  s.ocxo_temperature_mc = 200001;
  CHECK(format_sentence(buf, s).error() == error::bad_value);
}

TEST_CASE("text: $PVTRX fields, checksum and the fraction's carry") {
  pvtrx x;
  x.time = {2016, 12, 31, 23, 59, 60};
  x.count = {123456789012ull, 0x80000000u};
  std::array<char, 128> buf{};
  CHECK_EQ(text(buf, format_sentence(buf, x)),
           std::string_view("$PVTRX,235960,123456789012,0.500000*66\r\n"));
  x.count = {41, 0xFFFFFFFFu}; // 0.99999999977 rounds to 1
  CHECK(text(buf, format_sentence(buf, x)).find(",42,0.000000*") != std::string_view::npos);
  x.count = {UINT64_MAX, 0xFFFFFFFFu};
  CHECK(text(buf, format_sentence(buf, x)).find(",18446744073709551615,0.999999*") !=
        std::string_view::npos);
  x.count = {0, 4295}; // 0.00000099999 rounds to 0.000001
  CHECK(text(buf, format_sentence(buf, x)).find(",0,0.000001*") != std::string_view::npos);
  x.time.second = 61;
  CHECK(format_sentence(buf, x).error() == error::bad_value);
}

TEST_CASE("text: $PVTRC formats and parses back, as command and as reply") {
  std::array<char, 128> buf{};
  const std::string_view args[] = {"230400"};
  const auto line = text(buf, format_command(buf, "BAUD", args));
  CHECK_EQ(line, std::string_view("$PVTRC,BAUD,230400*54\r\n"));
  const auto c = parse_command(line);
  REQUIRE(c.has_value());
  CHECK_EQ(c->name, std::string_view("BAUD"));
  CHECK_EQ(c->arg_count, 1);
  CHECK_EQ(c->args[0], std::string_view("230400"));
  const std::string_view ok[] = {"OK"};
  CHECK_EQ(text(buf, format_command(buf, "BAUD", ok)), std::string_view("$PVTRC,BAUD,OK*55\r\n"));
  // No CR LF, a lone LF, a lower-case checksum.
  CHECK(parse_command("$PVTRC,BAUD,230400*54").has_value());
  CHECK(parse_command("$PVTRC,BAUD,230400*54\n").has_value());
  const auto save = parse_command("$PVTRC,SAVE*6e");
  REQUIRE(save.has_value());
  CHECK_EQ(save->name, std::string_view("SAVE"));
  CHECK_EQ(save->arg_count, 0);
}

TEST_CASE("text: $PVTRC keeps empty arguments and takes eight at most") {
  std::array<char, 128> buf{};
  const std::string_view eight[] = {"", "A", "", "B C", "", "", "x", ""};
  const auto line = text(buf, format_command(buf, "OUTPUT", eight));
  const auto c = parse_command(line);
  REQUIRE(c.has_value());
  CHECK_EQ(c->arg_count, 8);
  for (std::size_t i = 0; i < 8; ++i)
    CHECK_EQ(c->args[i], eight[i]);
  const std::string_view nine[] = {"1", "2", "3", "4", "5", "6", "7", "8", "9"};
  CHECK(format_command(buf, "X", nine).error() == error::bad_count);
  // Nine arguments in a line with a good checksum.
  std::array<char, 128> b2{};
  const auto l8 = text(b2, format_command(b2, "X", std::span(nine).first(8)));
  std::string s(l8.substr(0, l8.size() - 5));
  s += ",9";
  unsigned sum = 0;
  for (char ch : std::string_view(s).substr(1))
    sum ^= static_cast<unsigned char>(ch);
  const char hex[] = "0123456789ABCDEF";
  s += '*';
  s += hex[sum >> 4];
  s += hex[sum & 15];
  CHECK(parse_command(s).error() == error::bad_count);
}

TEST_CASE("text: $PVTRC parse refuses bad checksum, syntax, names and long lines") {
  CHECK(parse_command("$PVTRC,BAUD,230400*55\r\n").error() == error::bad_checksum);
  CHECK(parse_command("$PVTRC,BAUD,230400*5\r\n").error() == error::bad_syntax);
  CHECK(parse_command("$PVTRC,BAUD,230400*5G\r\n").error() == error::bad_syntax);
  CHECK(parse_command("$PVTRC,BAUD,230400\r\n").error() == error::bad_syntax);
  CHECK(parse_command("$PVTRT,BAUD,230400*54\r\n").error() == error::bad_syntax);
  CHECK(parse_command("PVTRC,BAUD,230400*54").error() == error::bad_syntax);
  CHECK(parse_command("").error() == error::bad_syntax);
  // Checksums right, so the syntax is what is refused.
  CHECK(parse_command("$PVTRC,*6F").error() == error::bad_syntax);                  // empty name
  CHECK(parse_command("$PVTRC,baud*7D").error() == error::bad_syntax);              // lower case
  CHECK(parse_command("$PVTRC,ABCDEFGHIJKLMNOPQ*2E").error() == error::bad_syntax); // 17
  CHECK(parse_command("$PVTRC,BA$D*00").error() == error::bad_syntax);
  CHECK(parse_command("$PVTRC,A,b*c*00").error() == error::bad_syntax);
  CHECK(parse_command(std::string_view("$PVTRC,A,\0*00", 13)).error() == error::bad_syntax);
  // 80 characters before CR LF is the longest.
  std::array<char, 128> buf{};
  const std::string a68(68, 'a'), a69(69, 'a');
  const std::string_view l68[] = {a68}, l69[] = {a69};
  const auto line = text(buf, format_command(buf, "X", l68));
  CHECK_EQ(line.size(), max_sentence);
  CHECK(parse_command(line).has_value());
  CHECK(format_command(buf, "X", l69).error() == error::too_long);
  std::string longer(line.substr(0, line.size() - 2));
  longer.insert(9, "a");
  CHECK(parse_command(longer).error() == error::too_long);
  // Bad names and arguments are refused by the formatter too.
  CHECK(format_command(buf, "", {}).error() == error::bad_value);
  CHECK(format_command(buf, "baud", {}).error() == error::bad_value);
  const std::string_view star[] = {"a*b"};
  CHECK(format_command(buf, "X", star).error() == error::bad_value);
  const std::string_view crlf[] = {"a\r\n$GPRMC"};
  CHECK(format_command(buf, "X", crlf).error() == error::bad_value);
}
