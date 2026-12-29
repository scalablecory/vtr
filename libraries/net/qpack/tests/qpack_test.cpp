// QPACK against RFC 9204's Appendix B, decoded and encoded byte for byte; the errors
// sections 2.2, 3.2, 4.3 and 4.4 name; blocked sections; the encoder's table policy; and
// a decoder output that is too small.
#include "../fuzz/qpack_fuzz_check.hpp"
#include "qpack_fixture.hpp"

#include <array>
#include <string>
#include <vector>
#include <vtr/testing/testing.hpp>

using namespace qpack_fixture;

namespace {

// The B.2 instructions: capacity 220 and two inserts with static name references.
constexpr std::string_view b2_instructions = "3fbd01 c00f 7777 772e 6578 616d 706c 652e 636f 6d"
                                             "c10c 2f73 616d 706c 652f 7061 7468";

bool refused(const std::expected<std::size_t, qp::error>& r, qp::error e) {
  return !r && r.error() == e;
}

bool refused(const std::expected<qp::decoded, qp::error>& r) {
  return !r && r.error() == qp::error::decompression_failed;
}

// find_static by looking at every entry.
qp::table_match searched(std::string_view name, std::string_view value) {
  qp::table_match m;
  for (std::uint64_t i = qp::static_count; i-- > 0;)
    if (vtr::field_coding::equal_lower(qp::static_table[i].name, name)) {
      m.name = i;
      if (qp::static_table[i].value == value)
        m.full = i;
    }
  return m;
}

} // namespace

TEST_CASE("qpack static table: a lookup finds the first entries that a walk over the table does") {
  std::vector<std::string> names{"", "x", std::string(33, 'a'), std::string(300, 'a')};
  std::vector<std::string> values{"no such value"};
  for (const qp::field_line& e : qp::static_table) {
    std::string upper(e.name), other(e.name);
    for (char& c : upper)
      c = c >= 'a' && c <= 'z' ? static_cast<char>(c - 32) : c;
    other.back() = '_';
    names.insert(names.end(), {std::string(e.name), upper, other, std::string(e.name) + "x"});
    values.emplace_back(e.value);
  }
  std::size_t full = 0, by_name = 0, neither = 0;
  for (const std::string& name : names)
    for (const std::string& value : values) {
      const qp::table_match found = qp::find_static(name, value), want = searched(name, value);
      if (found.full != want.full || found.name != want.name)
        CHECK_EQ(name + ": " + value, "");
      full += found.full != qp::table_match::none;
      by_name += found.full == qp::table_match::none && found.name != qp::table_match::none;
      neither += found.name == qp::table_match::none;
    }
  CHECK(full >= 2 * qp::static_count);
  CHECK(by_name > 1000u);
  CHECK(neither > 1000u);
}

TEST_CASE("qpack RFC 9204 B.1 to B.5: the decoder follows every instruction and section") {
  decoding d(220);
  // B.1: a literal with a static name reference, no dynamic table.
  auto s = d.section("0000 510b 2f69 6e64 6578 2e68 746d 6c");
  REQUIRE(s.has_value());
  CHECK_EQ(s->count, 1u);
  CHECK_EQ(s->required_insert_count, 0u);
  CHECK_EQ(d.line(0), std::string(":path: /index.html"));
  // B.2: capacity, two inserts with static name references, a section of post-base indices.
  auto n = d.instructions(b2_instructions);
  REQUIRE(n.has_value());
  CHECK_EQ(*n, unhex(b2_instructions).size());
  CHECK_EQ(d.table.size(), 106u);
  s = d.section("0381 10 11");
  REQUIRE(s.has_value());
  CHECK_EQ(s->required_insert_count, 2u);
  CHECK_EQ(s->count, 2u);
  CHECK_EQ(d.line(0), std::string(":authority: www.example.com"));
  CHECK_EQ(d.line(1), std::string(":path: /sample/path"));
  std::byte ack[qp::decoder::max_instruction_size];
  CHECK_EQ(hex({ack, d.dec.section_acknowledgment(ack, 4, s->required_insert_count)}),
           std::string("84"));
  CHECK_EQ(d.dec.insert_count_increment(ack), 0u); // the acknowledgment covered both
  // B.3: an insert with a literal name, acknowledged by an increment.
  REQUIRE(d.instructions("4a63 7573 746f 6d2d 6b65 790c 6375 7374 6f6d 2d76 616c 7565"));
  CHECK_EQ(d.table.size(), 160u);
  CHECK_EQ(hex({ack, d.dec.insert_count_increment(ack)}), std::string("01"));
  CHECK_EQ(d.dec.known_received_count(), 3u);
  // B.4: a Duplicate, a section with relative and static indices, a cancellation.
  REQUIRE(d.instructions("02"));
  CHECK_EQ(d.table.size(), 217u);
  s = d.section("0500 80 c1 81");
  REQUIRE(s.has_value());
  CHECK_EQ(s->count, 3u);
  CHECK_EQ(d.line(0), std::string(":authority: www.example.com"));
  CHECK_EQ(d.line(1), std::string(":path: /"));
  CHECK_EQ(d.line(2), std::string("custom-key: custom-value"));
  CHECK_EQ(hex({ack, qp::decoder::stream_cancellation(ack, 8)}), std::string("48"));
  // B.5: an insert naming a dynamic entry evicts the oldest.
  REQUIRE(d.instructions("810d 6375 7374 6f6d 2d76 616c 7565 32"));
  CHECK_EQ(d.table.size(), 215u);
  CHECK_EQ(d.table.first(), 1u);
  const qp::field_line last = d.table.get(4);
  CHECK_EQ(std::string(last.name) + "=" + std::string(last.value),
           std::string("custom-key=custom-value2"));
  // The evicted entry 0 is refused (2.2.3): Required Insert Count 5, Base 5, relative 4.
  CHECK(refused(d.section("0600 84")));
  CHECK_EQ(d.dec.stats().inserts, 5u);
}

TEST_CASE("qpack RFC 9204 B.1 and B.2: the encoder writes the examples' octets") {
  encoding e(220, 4);
  e.enc.set_huffman(false);
  e.enc.begin_section(0);
  e.add(":path", "/index.html");
  CHECK_EQ(e.end(), std::string("0000510b2f696e6465782e68746d6c"));
  std::byte cap[16];
  const std::size_t c = e.enc.configure(cap, 220, 100);
  CHECK_EQ(hex({cap, c}), std::string("3fbd01"));
  e.enc.set_max_insert(220);
  e.enc.begin_section(4);
  e.add(":authority", "www.example.com");
  e.add(":path", "/sample/path");
  CHECK_EQ(e.take_stream(),
           std::string("c00f7777772e6578616d706c652e636f6dc10c2f73616d706c652f70617468"));
  CHECK_EQ(e.end(), std::string("03811011"));
  CHECK_EQ(e.enc.unacknowledged(), 1u);
  REQUIRE(e.enc.on_decoder_stream(unhex("84")).has_value());
  CHECK_EQ(e.enc.unacknowledged(), 0u);
  CHECK_EQ(e.enc.known_received_count(), 2u);
  // Acknowledged now: the next section references entry 0 below its Base of 2 (Required
  // Insert Count 1, encoded 2; Delta Base 1; relative index 1).
  e.enc.begin_section(8);
  e.add(":authority", "www.example.com");
  CHECK_EQ(e.end(), std::string("020181"));
}

TEST_CASE("qpack decoder: prefixes, indices and literals that cannot be decoded are refused") {
  decoding d(220);                        // MaxEntries 6, so the encoded count's full range is 12
  CHECK(refused(d.section("0d00")));      // over the full range
  CHECK(refused(d.section("0800")));      // no total of inserts reconstructs it (4.5.1.1)
  CHECK(refused(d.section("00")));        // no Delta Base
  CHECK(refused(d.section("0081")));      // a negative Base (4.5.1.2)
  CHECK(refused(d.section("0000 ff24"))); // static index 99: past the table
  auto s = d.section("0000 ff23");        // index 98, the last
  REQUIRE(s.has_value());
  CHECK_EQ(d.line(0), std::string("x-frame-options: sameorigin"));
  CHECK(refused(d.section("0000 5181 ff"))); // a Huffman value padded with 8 bits
  CHECK(refused(d.section("0000 510b 2f"))); // a value cut short
  CHECK(refused(d.section("0000 80")));      // a dynamic reference with no table entry
  REQUIRE(d.instructions("3fbd01 4a63 7573 746f 6d2d 6b65 790c 6375 7374 6f6d 2d76 616c 7565"));
  s = d.section("0280 10"); // Required Insert Count 1, S=1, Delta Base 0: Base 0
  REQUIRE(s.has_value());
  CHECK_EQ(d.line(0), std::string("custom-key: custom-value"));
  CHECK(refused(d.section("0201 80"))); // absolute index 1 is not below the count
  REQUIRE(d.instructions("00"));        // a second entry (a Duplicate)
  CHECK(refused(d.section("0300 81"))); // a count above the largest reference (2.2.1)
  CHECK(refused(d.section("0281 10"))); // Delta Base 1 with S=1 makes the Base negative
  CHECK(refused(d.section("0281 11"))); // the same, where post-base 1 would wrap to entry 0
  // Literal names (001NH, a 3-bit length), with and without the N bit.
  s = d.section("0000 2261 6201 63 3261 6201 64");
  REQUIRE(s.has_value());
  CHECK_EQ(s->count, 2u);
  CHECK_EQ(d.line(0), std::string("ab: c"));
  CHECK_EQ(d.line(1), std::string("ab: d"));
  CHECK(refused(d.section("0000 2761 62"))); // a 3-bit length of 7 needs a continuation
}

TEST_CASE("qpack decoder: past the full range, or naming an evicted entry, is refused") {
  decoding d(64); // MaxEntries 2: the full range is 4, and the table holds one a: b
  REQUIRE(d.instructions("3f21 416101 62 416101 62 416101 62")); // three inserts; 0, 1 evicted
  CHECK_EQ(d.dec.insert_count(), 3u);
  // Encoded 5, one past the full range, would reconstruct to 4: blocked, were it accepted.
  CHECK(refused(d.section("0500")));
  auto s = d.section("0400 80"); // Required Insert Count 3, Base 3: relative 0 is entry 2
  REQUIRE(s.has_value());
  CHECK_EQ(d.line(0), std::string("a: b"));
  CHECK(refused(d.section("0400 80 82"))); // relative 2 is entry 0, evicted
}

TEST_CASE("qpack decoder: lowering the capacity evicts the oldest entries until the table fits") {
  // RFC 9204 3.2.2, 4.3.1. B.2's and B.3's inserts: 57, 49 and 54 octets, 160 in all.
  decoding d(220);
  REQUIRE(d.instructions(b2_instructions));
  REQUIRE(d.instructions("4a63 7573 746f 6d2d 6b65 790c 6375 7374 6f6d 2d76 616c 7565"));
  REQUIRE(d.table.size() == 160u);
  REQUIRE(d.instructions("3f81 01")); // capacity 160: all of it still fits
  CHECK_EQ(d.table.size(), 160u);
  CHECK_EQ(d.table.first(), 0u);
  REQUIRE(d.instructions("3f80 01")); // 159: the oldest goes
  CHECK_EQ(d.table.size(), 103u);
  CHECK_EQ(d.table.first(), 1u);
  CHECK(refused(d.section("0200 80"))); // Required Insert Count 1, entry 0: gone
  const auto s = d.section("0300 80");  // Required Insert Count 2, entry 1: still there
  REQUIRE(s.has_value());
  CHECK_EQ(d.line(0), std::string(":path: /sample/path"));
  REQUIRE(d.instructions("3f17")); // 54: the next oldest goes, the newest stays
  CHECK_EQ(d.table.size(), 54u);
  CHECK_EQ(d.table.first(), 2u);
  // Back to 160, and two a: b of 34 octets each: 122 in three entries.
  REQUIRE(d.instructions("3f81 01 416101 62 416101 62"));
  REQUIRE(d.table.size() == 122u);
  REQUIRE(d.instructions("3f03")); // 34: two go at once
  CHECK_EQ(d.table.size(), 34u);
  CHECK_EQ(d.table.first(), 4u);
  REQUIRE(d.instructions("20")); // 0: the table empties
  CHECK_EQ(d.table.size(), 0u);
  CHECK_EQ(d.table.first(), 5u);
  CHECK_EQ(d.dec.insert_count(), 5u); // the count stays: inserts, not entries
}

TEST_CASE("qpack decoder: a literal with a post-base name reference decodes") {
  // RFC 9204 4.5.5: 0000 N then a 3-bit post-base index, then the value. Base 0 (S=1).
  decoding d(220);
  REQUIRE(d.instructions(b2_instructions)); // entries 0 :authority and 1 :path
  auto s = d.section("0381 01 022f78");     // Required Insert Count 2: post-base 1
  REQUIRE(s.has_value());
  CHECK_EQ(s->count, 1u);
  CHECK_EQ(d.line(0), std::string(":path: /x"));
  s = d.section("0280 08 0161"); // Required Insert Count 1: post-base 0, the N bit set
  REQUIRE(s.has_value());
  CHECK_EQ(d.line(0), std::string(":authority: a"));
  CHECK(refused(d.section("0381 02 0161"))); // post-base 2: not inserted yet
  CHECK(refused(d.section("0381 00 0161"))); // entry 0 only: the count is one too many
}

TEST_CASE("qpack decoder: each literal form's never-indexed bit is reported, an indexed line's "
          "as false, and only where the caller gave room") {
  decoding d(220);
  REQUIRE(d.instructions(b2_instructions)); // entries 0 :authority and 1 :path
  std::array<bool, 8> never{};
  auto marked = [&](std::string_view hex, std::size_t room) {
    never.fill(true); // what the decoder must overwrite with false where it writes
    return d.dec.decode(unhex(hex), {.bytes = d.out_bytes,
                                     .fields = d.fields,
                                     .max_list_size = ~std::uint64_t{0},
                                     .never_indexed = std::span(never).first(room)});
  };
  // No dynamic table: 01NT with a static name (N, then not), 001NH (N, then not), 1T.
  auto got = marked("0000 71022f78 51022f78 31610162 21610162 c1", 8);
  REQUIRE(got.has_value());
  REQUIRE(got->count == 5u);
  CHECK_EQ(d.line(0), std::string(":path: /x"));
  CHECK_EQ(d.line(2), std::string("a: b"));
  CHECK(never[0]);
  CHECK(!never[1]);
  CHECK(never[2]);
  CHECK(!never[3]);
  CHECK(!never[4]); // indexed: there is no bit
  CHECK(never[5]);  // past the lines: untouched
  // 01N0 with a relative dynamic name (Base 2), N then not.
  got = marked("0300 60022f79 40022f79", 8);
  REQUIRE(got.has_value());
  REQUIRE(got->count == 2u);
  CHECK_EQ(d.line(0), std::string(":path: /y"));
  CHECK(never[0]);
  CHECK(!never[1]);
  // 0000N with a post-base name (Base 0), not then N.
  got = marked("0280 000161 080161", 8);
  REQUIRE(got.has_value());
  REQUIRE(got->count == 2u);
  CHECK_EQ(d.line(1), std::string(":authority: a"));
  CHECK(!never[0]);
  CHECK(never[1]);
  // Room for one: the second line is decoded, its bit not written.
  got = marked("0000 51022f78 51022f78", 1);
  REQUIRE(got.has_value());
  CHECK_EQ(got->count, 2u);
  CHECK(!never[0]);
  CHECK(never[1]);
  // None asked for: the default decodes as before.
  got = d.section("0000 71022f78");
  REQUIRE(got.has_value());
  CHECK_EQ(d.line(0), std::string(":path: /x"));
}

TEST_CASE("qpack table: an entry inserted lowercased holds its name in lowercase") {
  std::vector<char> bytes(128);
  std::vector<qp::dynamic_table::slot> slots(4);
  qp::dynamic_table t(bytes, slots);
  REQUIRE(t.set_capacity(128));
  REQUIRE(t.insert("X-Mixed", "Value", true));
  REQUIRE(t.insert("X-Kept", "Value"));
  CHECK_EQ(std::string(t.get(0).name), std::string("x-mixed"));
  CHECK_EQ(std::string(t.get(0).value), std::string("Value"));
  CHECK_EQ(std::string(t.get(1).name), std::string("X-Kept"));
}

TEST_CASE("qpack decoder: encoder instructions it cannot apply are encoder stream errors") {
  const auto bad = qp::error::encoder_stream_error;
  {
    decoding d(220);
    CHECK(refused(d.instructions("3fbe01"), bad)); // capacity 221, over the maximum
    CHECK(refused(d.instructions("00"), bad));     // Duplicate with an empty table
  }
  {
    decoding d(220);
    REQUIRE(d.instructions("3f21"));                  // capacity 64
    CHECK(refused(d.instructions("8001 61"), bad));   // a dynamic name that is not there
    CHECK(refused(d.instructions("ff24 0161"), bad)); // static name 99
    // A value longer than the capacity is refused before its octets arrive.
    CHECK(refused(d.instructions("4a63 7573 746f 6d2d 6b65 797f 8201"), bad));
  }
  {
    decoding d(220);
    REQUIRE(d.instructions("3f21")); // capacity 64: name 10 + value 30 + 32 is over it
    std::string over = "4a637573746f6d2d6b65791e";
    for (int i = 0; i < 30; ++i)
      over += "78";
    CHECK(refused(d.instructions(over), bad));
    CHECK_EQ(d.table.count(), 0u);
  }
  {
    decoding none(0); // no table: only a capacity of 0 is acceptable
    REQUIRE(none.instructions("20"));
    CHECK(refused(none.instructions("3f01"), bad));
  }
}

TEST_CASE("qpack decoder: a partial instruction is left unconsumed and applied when whole") {
  const auto all = unhex(b2_instructions);
  for (std::size_t cut = 1; cut < 20; ++cut) {
    decoding p(220);
    const auto first = p.instructions(std::span(all).first(cut));
    REQUIRE(first.has_value());
    CHECK(*first < cut || cut == 3); // only the whole capacity instruction is taken
    const auto rest = p.instructions(std::span(all).subspan(*first));
    REQUIRE(rest.has_value());
    CHECK_EQ(*first + *rest, all.size());
    CHECK_EQ(p.table.count(), 2u);
  }
}

TEST_CASE("qpack decoder: a section ahead of the table is blocked, then decodes") {
  decoding d(220);
  auto s = d.section("0381 10 11");
  REQUIRE(s.has_value());
  CHECK(s->blocked);
  CHECK_EQ(s->required_insert_count, 2u);
  CHECK_EQ(s->count, 0u);
  CHECK_EQ(d.dec.stats().blocked, 1u);
  REQUIRE(d.instructions(b2_instructions));
  s = d.section("0381 10 11");
  REQUIRE(s.has_value());
  CHECK(!s->blocked);
  CHECK_EQ(s->count, 2u);
}

TEST_CASE("qpack decoder: lines past the output are counted, not kept") {
  decoding small(0, 8);
  auto s = small.section("0000 510b 2f69 6e64 6578 2e68 746d 6c"); // an 11-octet value
  REQUIRE(s.has_value());
  CHECK(s->overflow);
  CHECK_EQ(s->count, 0u);
  CHECK_EQ(s->list_size, 5u + 11u + 32u);
  CHECK_EQ(small.dec.stats().overflows, 1u);
  decoding d(0);
  const auto two = unhex("0000 d1 c1"); // :method GET, :path /
  s = d.dec.decode(two, {d.out_bytes, d.fields, 50});
  REQUIRE(s.has_value());
  CHECK(s->overflow); // the second line takes the list past 50
  CHECK_EQ(s->count, 1u);
  CHECK_EQ(s->list_size, (7u + 3u + 32u) + (5u + 1u + 32u));
}

TEST_CASE("qpack encoder: decoder instructions it cannot apply are decoder stream errors") {
  const auto bad = qp::error::decoder_stream_error;
  encoding e(220, 4);
  std::byte cap[16];
  e.enc.configure(cap, 220, 100);
  CHECK(refused(e.enc.on_decoder_stream(unhex("84")), bad)); // no section on stream 4
  CHECK(refused(e.enc.on_decoder_stream(unhex("00")), bad)); // an increment of zero
  CHECK(refused(e.enc.on_decoder_stream(unhex("01")), bad)); // past the inserts sent
  e.enc.begin_section(4);
  e.add("custom-key", "custom-value");
  (void)e.end();
  CHECK_EQ(e.enc.unacknowledged(), 1u);
  REQUIRE(e.enc.on_decoder_stream(unhex("44")).has_value()); // Stream Cancellation
  CHECK_EQ(e.enc.unacknowledged(), 0u);
  CHECK_EQ(e.enc.known_received_count(), 0u);
  REQUIRE(e.enc.on_decoder_stream(unhex("01")).has_value()); // one insert known
  CHECK_EQ(e.enc.known_received_count(), 1u);
}

TEST_CASE("qpack encoder: never-indexed fields stay literal, and large ones are not inserted") {
  encoding e(256, 4);
  std::byte cap[16];
  e.enc.configure(cap, 256, 100); // inserts up to 64 octets
  e.enc.begin_section(0);
  e.add("authorization", "secret", qp::indexing::never);
  CHECK(e.take_stream().empty());
  CHECK_EQ(static_cast<unsigned>(e.lines[0]) & 0xf0u, 0x70u); // 01 N=1 T=1
  e.add("x-a", std::string(40, 'v'));                         // 75 octets: not inserted
  CHECK(e.take_stream().empty());
  e.add("x-a", "v"); // 36 octets: inserted and referenced
  CHECK(!e.take_stream().empty());
  CHECK_EQ(e.table.count(), 1u);
  (void)e.end();
  CHECK_EQ(e.enc.stats().inserts, 1u);
  CHECK_EQ(e.enc.stats().blocking, 1u);
}

TEST_CASE("qpack encoder: no unacknowledged reference without a blocked stream to spare") {
  encoding e(4096, 4);
  std::byte cap[16];
  e.enc.configure(cap, 4096, 0); // SETTINGS_QPACK_BLOCKED_STREAMS = 0
  e.enc.begin_section(0);
  e.add("custom-key", "custom-value");
  CHECK(!e.take_stream().empty()); // inserted for later sections
  const auto first = e.end_bytes();
  CHECK_EQ(hex(std::span(first).first(2)), std::string("0000")); // and not referenced
  REQUIRE(e.enc.on_decoder_stream(unhex("01")).has_value());     // acknowledged
  e.enc.begin_section(4);
  e.add("custom-key", "custom-value");
  CHECK_EQ(e.end(), std::string("020080")); // now referenced
}

TEST_CASE("qpack encoder: an entry an unacknowledged section references is never evicted") {
  encoding e(100, 4);
  std::byte cap[16];
  e.enc.configure(cap, 100, 100);
  e.enc.set_max_insert(100);
  const std::string value(27, 'v'); // 1 + 27 + 32 = 60: two do not fit in 100
  e.enc.begin_section(0);
  e.add("a", value);
  (void)e.end();
  CHECK(!e.take_stream().empty());
  CHECK_EQ(e.table.count(), 1u);
  e.enc.begin_section(4);
  e.add("b", value); // would evict "a", which section 0 pins
  CHECK(e.take_stream().empty());
  CHECK_EQ(e.table.count(), 1u);
  (void)e.end();
  REQUIRE(e.enc.on_decoder_stream(unhex("80")).has_value()); // section 0 acknowledged
  e.enc.begin_section(8);
  e.add("b", value);
  CHECK(!e.take_stream().empty());
  CHECK_EQ(e.table.first(), 1u); // "a" evicted now
  (void)e.end();
}

// RFC 9204 2.1.1: an acknowledged insertion does not free an entry that a section still
// unacknowledged references; the Known Received Count alone would allow the eviction.
TEST_CASE("qpack encoder: an acknowledged entry an unacknowledged section references is never "
          "evicted") {
  encoding e(100, 4);
  std::byte cap[16];
  e.enc.configure(cap, 100, 100);
  e.enc.set_max_insert(100);
  const std::string value(27, 'v'); // 1 + 27 + 32 = 60: two do not fit in 100
  e.enc.begin_section(0);
  e.add("a", value);
  (void)e.end();
  CHECK(!e.take_stream().empty());
  REQUIRE(e.enc.on_decoder_stream(unhex("01")).has_value()); // the insertion acknowledged
  REQUIRE(e.enc.known_received_count() == 1u);
  REQUIRE(e.enc.unacknowledged() == 1u); // section 0 is not
  e.enc.begin_section(4);
  e.add("b", value); // would evict "a", which section 0 pins
  CHECK(e.take_stream().empty());
  CHECK_EQ(e.table.count(), 1u);
  CHECK_EQ(e.table.first(), 0u);
  (void)e.end();
  REQUIRE(e.enc.on_decoder_stream(unhex("80")).has_value()); // section 0 acknowledged
  e.enc.begin_section(8);
  e.add("b", value);
  CHECK(!e.take_stream().empty());
  CHECK_EQ(e.table.first(), 1u); // "a" evicted now
  (void)e.end();
}

// RFC 9204 2.1.1: an entry is evictable only once its insertion is acknowledged, whether a
// section references it or not.
TEST_CASE("qpack encoder: an entry whose insertion is not acknowledged is never evicted") {
  encoding e(100, 4);
  std::byte cap[16];
  e.enc.configure(cap, 100, 0); // no blocked stream: inserts are never referenced at once
  e.enc.set_max_insert(100);
  const std::string value(27, 'v'); // 1 + 27 + 32 = 60: two do not fit in 100
  e.enc.begin_section(0);
  e.add("a", value);
  (void)e.end();
  CHECK(!e.take_stream().empty()); // inserted, not referenced, not acknowledged
  REQUIRE(e.table.count() == 1u);
  REQUIRE(e.enc.known_received_count() == 0u);
  e.enc.begin_section(4);
  e.add("b", value); // would evict "a", whose insertion the decoder has not acknowledged
  (void)e.end();
  CHECK_EQ(e.table.first(), 0u);
  CHECK(e.table.first() <= e.enc.known_received_count());
}

TEST_CASE("qpack encoder: with its section records full it writes static references only") {
  encoding e(4096, 1);
  std::byte cap[16];
  e.enc.configure(cap, 4096, 100);
  e.enc.begin_section(0);
  e.add("custom-key", "custom-value");
  (void)e.end();
  CHECK(!e.take_stream().empty());
  CHECK_EQ(e.enc.unacknowledged(), 1u);
  e.enc.begin_section(4);
  e.add("custom-key", "custom-value");
  CHECK(e.take_stream().empty());
  const auto section = e.end_bytes();
  CHECK_EQ(hex(std::span(section).first(2)), std::string("0000"));
  CHECK_EQ(e.enc.stats().static_only, 1u);
}

TEST_CASE("qpack fuzz oracle: the encoder and its mirror agree whatever the peer says") {
  qpack_fuzz::encoder_pair pair(256, 100);
  const qp::field_line lines[] = {{":status", "200"}, {"X-Mixed-Case", "kept"}, {"a", "b"}};
  for (std::uint64_t stream = 0; stream < 40; stream += 4) {
    CHECK(pair.round_trips(stream, lines));
    // A peer that acknowledges what it may not have: the encoder's state may run ahead,
    // and the pair must still agree.
    (void)pair.peer_says(unhex("01"));
  }
  CHECK(!pair.peer_says(unhex("00"))); // an increment of zero is an error
  const qp::field_line big[] = {{"x-big", std::string_view("0123456789abcdef0123456789")}};
  CHECK(pair.round_trips(100, big));
}
