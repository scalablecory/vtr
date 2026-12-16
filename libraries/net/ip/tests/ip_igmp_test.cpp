// ip_igmp_test: the IGMP codecs (vtr/ip/igmp.hpp, RFC 3376 4 and 7.1), the Router Alert
// option walk (ipv4.hpp's has_router_alert), and igmp_query_fuzz's oracle
// (fuzz/igmp_fuzz_check.hpp). Each parsed message is an exact-size heap buffer, so a read
// past its end is one past the allocation under ASan.
#include "../fuzz/igmp_fuzz_check.hpp"
#include <cstdint>
#include <initializer_list>
#include <vector>
#include <vtr/ip/igmp.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
namespace igmp = vtr::ip::igmp;

namespace {

// `octets` as a message whose checksum (bytes 2 and 3) is filled in.
std::vector<std::byte> message(std::initializer_list<std::uint8_t> octets) {
  std::vector<std::byte> msg;
  for (const auto octet : octets)
    msg.push_back(std::byte{octet});
  if (msg.size() >= 4) {
    msg[2] = msg[3] = std::byte{0};
    store_be16(msg.data() + 2, ip::checksum(msg));
  }
  return msg;
}

std::vector<std::byte> bytes(std::initializer_list<std::uint8_t> octets) {
  std::vector<std::byte> out;
  for (const auto octet : octets)
    out.push_back(std::byte{octet});
  return out;
}

} // namespace

TEST_CASE("igmp: Max Resp Code and QQIC are linear below 128 and exponential from it (RFC "
          "3376 4.1.1, 4.1.7)") {
  CHECK_EQ(igmp::decode_time_code(0), 0u);
  CHECK_EQ(igmp::decode_time_code(127), 127u);
  CHECK_EQ(igmp::decode_time_code(128), 0x10u << 3);                              // exp 0, mant 0
  CHECK_EQ(igmp::decode_time_code(0x8f), 0x1fu << 3);                             // exp 0, mant 15
  CHECK_EQ(igmp::decode_time_code(0x9a), 0x1au << 4);                             // exp 1, mant 10
  CHECK_EQ(igmp::decode_time_code(0xff), static_cast<std::uint32_t>(0x1f) << 10); // 31744
}

TEST_CASE("igmp: a query's version is its length and Max Resp Code (RFC 3376 7.1)") {
  const auto v1 = message({0x11, 0, 0, 0, 224, 0, 0, 9}); // a group, but v1: general
  const auto q1 = igmp::parse_query(v1);
  REQUIRE(q1.has_value());
  CHECK(q1->ver == igmp::version::v1);
  CHECK(q1->group.is_any());
  CHECK_EQ(q1->max_response_ds, 100u); // 7.2.1: 0 means 10 s

  const auto v2 = message({0x11, 200, 0, 0, 224, 0, 0, 251});
  const auto q2 = igmp::parse_query(v2);
  REQUIRE(q2.has_value());
  CHECK(q2->ver == igmp::version::v2);
  CHECK(q2->group == io::ipv4_address::from_octets(224, 0, 0, 251));
  CHECK_EQ(q2->max_response_ds, 200u); // linear, not exponential, in IGMPv2

  const auto v3 = message({0x11, 0x9a, 0, 0, 224, 0, 0, 251, 0x0b, 0x8f, 0, 2, //
                           10,   0,    0, 1, 10,  0, 0, 2,   0xee});
  const auto q3 = igmp::parse_query(v3);
  REQUIRE(q3.has_value());
  CHECK(q3->ver == igmp::version::v3);
  CHECK_EQ(q3->max_response_ds, 0x1au << 4);
  CHECK_EQ(q3->qrv, 3); // the low three bits; S (0x08) is not part of it
  CHECK_EQ(q3->qqi_s, 0x1fu << 3);
  REQUIRE(q3->source_count() == 2u);
  CHECK(q3->source(0) == io::ipv4_address::from_octets(10, 0, 0, 1));
  CHECK(q3->source(1) == io::ipv4_address::from_octets(10, 0, 0, 2));
  CHECK(igmp::fuzz::query_fault(v3, *q3) == nullptr); // the octet past them is ignored

  const auto general = message({0x11, 100, 0, 0, 0, 0, 0, 0, 2, 125, 0, 1, 10, 0, 0, 1});
  const auto qg = igmp::parse_query(general);
  REQUIRE(qg.has_value());
  CHECK(qg->group.is_any());
  CHECK_EQ(qg->source_count(), 0u); // a General Query's sources are ignored
}

TEST_CASE("igmp: a query is refused for a bad checksum, 9 to 11 octets, sources past the end, "
          "another type or a unicast group (RFC 3376 4.1.2, 4.1.8, 7.1)") {
  auto bad_sum = message({0x11, 100, 0, 0, 224, 0, 0, 251, 2, 125, 0, 0});
  REQUIRE(igmp::parse_query(bad_sum).has_value());
  bad_sum[9] = std::byte{126}; // QQIC changed after the checksum: valid but for it
  CHECK(!igmp::parse_query(bad_sum).has_value());
  for (std::size_t length = 9; length <= 11; ++length) {
    auto cut = message({0x11, 100, 0, 0, 224, 0, 0, 251, 2, 125, 0});
    cut.resize(length);
    cut[2] = cut[3] = std::byte{0};
    store_be16(cut.data() + 2, ip::checksum(cut));
    CHECK(!igmp::parse_query(cut).has_value());
  }
  CHECK(!igmp::parse_query(message({0x11, 0, 0, 0, 224, 0})).has_value());
  const auto past = message({0x11, 100, 0, 0, 224, 0, 0, 251, 2, 125, 0, 2, 10, 0, 0, 1});
  CHECK(!igmp::parse_query(past).has_value());
  CHECK(!igmp::parse_query(message({0x16, 0, 0, 0, 224, 0, 0, 251})).has_value());
  CHECK(!igmp::parse_query(message({0x11, 100, 0, 0, 10, 0, 0, 1})).has_value());
}

TEST_CASE("igmp: messages and reports are built with their checksums (RFC 3376 4.2)") {
  std::vector<std::byte> leave(igmp::size);
  igmp::write(leave, igmp::leave, io::ipv4_address::from_octets(224, 0, 0, 251));
  CHECK(leave == message({0x17, 0, 0, 0, 224, 0, 0, 251}));

  std::vector<std::byte> report(igmp::size + 2 * igmp::record_size + 4);
  std::size_t at = igmp::write_report_header(report, 2);
  CHECK_EQ(at, 8u);
  at += igmp::write_record(report.data() + at, igmp::change_to_exclude,
                           io::ipv4_address::from_octets(224, 0, 0, 251));
  const io::ipv4_address source[] = {io::ipv4_address::from_octets(10, 0, 0, 1)};
  at += igmp::write_record(report.data() + at, igmp::mode_is_include,
                           io::ipv4_address::from_octets(239, 1, 2, 3), source);
  REQUIRE(at == report.size());
  igmp::finish_report(report);
  CHECK(report == message({0x22, 0, 0, 0, 0,   0, 0, 2,   //
                           4,    0, 0, 0, 224, 0, 0, 251, //
                           1,    0, 0, 1, 239, 1, 2, 3,   10, 0, 0, 1}));
  CHECK_EQ(ip::checksum(report), 0);
  const auto first = report;
  igmp::finish_report(report); // a report finished again (a record changed) is still right
  CHECK(report == first);
}

TEST_CASE("igmp: Router Alert is found among other options, and not in a malformed area "
          "(RFC 2113)") {
  CHECK(ip::has_router_alert(bytes({148, 4, 0, 0})));
  CHECK(ip::has_router_alert(bytes({1, 1, 7, 3, 4, 148, 4, 0, 0})));
  CHECK(!ip::has_router_alert(bytes({})));
  CHECK(!ip::has_router_alert(bytes({0, 4, 0, 0, 148, 4, 0, 0}))); // after the end option
  CHECK(!ip::has_router_alert(bytes({148, 3, 0, 1})));             // a wrong length
  CHECK(!ip::has_router_alert(bytes({7, 9, 0, 148, 4, 0})));       // runs past the area
  CHECK(!ip::has_router_alert(bytes({7})));                        // no length octet
  CHECK(!ip::has_router_alert(bytes({7, 1, 148, 4, 0, 0})));       // a length below 2
}

TEST_CASE("igmp: the fuzz oracle refuses each fault a parser could make") {
  const auto v3 = message({0x11, 100, 0, 0, 224, 0, 0, 251, 2, 125, 0, 1, 10, 0, 0, 1});
  const auto good = igmp::parse_query(v3);
  REQUIRE(good.has_value());
  CHECK(igmp::fuzz::query_fault(v3, *good) == nullptr);

  auto q = *good;
  q.ver = igmp::version::v2;
  CHECK(igmp::fuzz::query_fault(v3, q) != nullptr);
  q = *good;
  q.group = io::ipv4_address::from_octets(10, 0, 0, 1);
  CHECK(igmp::fuzz::query_fault(v3, q) != nullptr);
  q = *good;
  q.sources = std::span<const std::byte>(v3).subspan(8, 4 + 4); // the last 4 are past
  CHECK(igmp::fuzz::query_fault(std::span<const std::byte>(v3).first(12), q) != nullptr);
  q = *good;
  q.sources = std::span<const std::byte>(v3).subspan(12, 3);
  CHECK(igmp::fuzz::query_fault(v3, q) != nullptr);
  q = *good;
  q.group = {};
  CHECK(igmp::fuzz::query_fault(v3, q) != nullptr); // sources on a General Query
  q = *good;
  q.ver = igmp::version::v2; // a version that agrees with 10 octets, which no version has
  q.sources = {};
  CHECK(igmp::fuzz::query_fault(std::span<const std::byte>(v3).first(10), q) != nullptr);

  const auto v1 = message({0x11, 0, 0, 0, 0, 0, 0, 0});
  auto q1 = *igmp::parse_query(v1);
  CHECK(igmp::fuzz::query_fault(v1, q1) == nullptr);
  q1.max_response_ds = 0;
  CHECK(igmp::fuzz::query_fault(v1, q1) != nullptr);
  q1 = *igmp::parse_query(v1);
  q1.group = io::ipv4_address::from_octets(224, 0, 0, 251);
  CHECK(igmp::fuzz::query_fault(v1, q1) != nullptr);
}
