// The DNS codec (RFC 1035) as the mDNS responder uses it: names, labels, the header, a
// question and a record, read and written. Part of `mdns_test` (its second source), so
// the case names the compliance matrices cite keep their binary.
#include <cstdint>
#include <cstring>
#include <span>
#include <string>
#include <vector>
#include <vtr/core/endian.hpp>
#include <vtr/dns/message.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;

TEST_CASE("mdns: DNS codec handles compression and rejects pointer loops") {
  // "a.local" at 12, then a name "x" + pointer to 12.
  std::byte msg[64]{};
  dns::writer w(msg);
  w.write_header({0, 0, 2, 0, 0, 0});
  dns::name a;
  a.assign("a.local");
  w.write_question(a, 1, 1);
  const std::uint8_t tail[] = {1, 'x', 0xc0, 12, 0, 1, 0, 1};
  w.bytes(std::as_bytes(std::span(tail)));
  dns::reader r(std::span(msg, w.size()));
  r.read_header();
  dns::reader::question q1, q2;
  REQUIRE(r.read_question(q1));
  REQUIRE(r.read_question(q2));
  dns::name want;
  want.assign("x.a.local");
  CHECK(equal(q2.qname, want));
  // Self-referencing pointer.
  std::byte bad[20]{};
  store_be16(bad + 4, 1);
  bad[12] = std::byte{0xc0};
  bad[13] = std::byte{12};
  dns::reader rb(bad);
  rb.read_header();
  dns::reader::question q3;
  CHECK(!rb.read_question(q3));
}

namespace {
// A dotted name of `labels` labels of `len` octets each, then "x" to land on a length.
std::string dotted(int labels, std::size_t len, std::size_t last) {
  std::string s;
  for (int i = 0; i < labels; ++i)
    s += std::string(len, 'a') + ".";
  return s + std::string(last, 'x');
}
// A question message whose name is `n` in wire form (no compression).
std::size_t question_with(std::span<std::byte> msg, std::span<const std::uint8_t> n) {
  dns::writer w(msg);
  w.write_header({0, 0, 1, 0, 0, 0});
  w.bytes(std::as_bytes(n));
  w.u16(1);
  w.u16(1);
  return w.size();
}
} // namespace

TEST_CASE("mdns: DNS labels over 63 octets are refused, when read and when assigned (RFC 1035)") {
  dns::name n;
  CHECK(n.assign(dotted(0, 0, 63).c_str()));
  CHECK(!n.assign(dotted(0, 0, 64).c_str()));
  std::byte msg[128]{};
  for (std::uint8_t len : {std::uint8_t{63}, std::uint8_t{64}, std::uint8_t{0x80}}) {
    std::vector<std::uint8_t> wire(1 + 63 + 1, 'a');
    wire[0] = len; // 64 is label type 01, 0x80 type 10: both reserved
    wire.back() = 0;
    if (len != 63)
      wire.resize(1 + 64 + 1, 'a'), wire.back() = 0;
    dns::reader r(std::span(msg, question_with(msg, wire)));
    r.read_header();
    dns::reader::question q;
    CHECK_EQ(r.read_question(q), len == 63);
  }
}

TEST_CASE("mdns: DNS names over 255 octets are refused, when read and when assigned (RFC 1035)") {
  // Four 62-octet labels take 252 octets; a last label of 1 makes 255 with the root, 2 makes 256.
  dns::name n;
  REQUIRE(n.assign(dotted(4, 62, 1).c_str()));
  CHECK_EQ(n.size, 255u);
  CHECK(!n.assign(dotted(4, 62, 2).c_str()));
  std::byte msg[300]{};
  for (std::size_t last : {std::size_t{1}, std::size_t{2}}) {
    std::vector<std::uint8_t> wire;
    for (int i = 0; i < 4; ++i) {
      wire.push_back(62);
      wire.insert(wire.end(), 62, 'a');
    }
    wire.push_back(static_cast<std::uint8_t>(last));
    wire.insert(wire.end(), last, 'x');
    wire.push_back(0);
    dns::reader r(std::span(msg, question_with(msg, wire)));
    r.read_header();
    dns::reader::question q;
    CHECK_EQ(r.read_question(q), last == 1);
  }
}

TEST_CASE(
    "mdns: a DNS header round-trips its ID, every flag bit and four counts (RFC 1035 4.1.1)") {
  std::byte msg[12]{};
  dns::writer w(msg);
  const dns::header h{0xbeef, 0xffff, 1, 2, 3, 4}; // QR, OPCODE 15, AA, TC, RD, RA, Z, RCODE 15
  w.write_header(h);
  REQUIRE(w.ok());
  dns::reader r(msg);
  auto g = r.read_header();
  REQUIRE(g.has_value());
  CHECK_EQ(g->id, 0xbeef);
  CHECK_EQ(g->flags, 0xffff);
  CHECK(g->is_response());
  CHECK_EQ(g->opcode(), 15u);
  CHECK_EQ(g->qdcount, 1u);
  CHECK_EQ(g->ancount, 2u);
  CHECK_EQ(g->nscount, 3u);
  CHECK_EQ(g->arcount, 4u);
  dns::reader shortr(std::span(msg, 11));
  CHECK(!shortr.read_header().has_value());
}

TEST_CASE("mdns: a DNS question round-trips its name, type and class (RFC 1035 4.1.2)") {
  std::byte msg[64]{};
  dns::writer w(msg);
  w.write_header({0, 0, 1, 0, 0, 0});
  dns::name a;
  REQUIRE(a.assign("vtr.local"));
  w.write_question(a, 28, 0x8001);
  dns::reader r(std::span(msg, w.size()));
  r.read_header();
  dns::reader::question q;
  REQUIRE(r.read_question(q));
  CHECK(equal(q.qname, a));
  CHECK_EQ(q.type, 28u);
  CHECK_EQ(q.qclass, 0x8001u);
  dns::reader cut(std::span(msg, w.size() - 1)); // QCLASS cut short
  cut.read_header();
  CHECK(!cut.read_question(q));
}

TEST_CASE(
    "mdns: a DNS record round-trips; RDATA past the message fails the read (RFC 1035 4.1.3)") {
  std::byte msg[64]{};
  dns::writer w(msg);
  w.write_header({0, 0x8400, 0, 1, 0, 0});
  dns::name a;
  REQUIRE(a.assign("vtr.local"));
  const std::uint8_t ip[4] = {10, 0, 0, 2};
  w.write_record(a, 1, 0x8001, 120, std::as_bytes(std::span(ip)));
  dns::reader r(std::span(msg, w.size()));
  r.read_header();
  dns::reader::record rec;
  REQUIRE(r.read_record(rec));
  CHECK(equal(rec.rname, a));
  CHECK_EQ(rec.type, 1u);
  CHECK_EQ(rec.rclass, 0x8001u);
  CHECK_EQ(rec.ttl, 120u);
  REQUIRE(rec.rdata.size() == 4u);
  CHECK(std::memcmp(rec.rdata.data(), ip, 4) == 0);
  dns::reader cut(std::span(msg, w.size() - 1)); // RDLENGTH 4, three octets left
  cut.read_header();
  CHECK(!cut.read_record(rec));
  CHECK(!cut.ok());
}
