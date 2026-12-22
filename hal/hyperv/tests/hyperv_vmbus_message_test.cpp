// The decoder of the host's channel messages. Every input is an exact-size heap copy, so
// that ASan sees a read past its end.
#include <cstdint>
#include <cstring>
#include <memory>
#include <optional>
#include <vector>
#include <vtr/hyperv/vmbus_message.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr::hyperv;
using type = channel_message_type;

namespace {

std::optional<host_message> decode(const std::vector<std::uint8_t>& bytes) {
  const std::unique_ptr<std::byte[]> exact(new std::byte[bytes.size()]);
  if (!bytes.empty())
    std::memcpy(exact.get(), bytes.data(), bytes.size());
  return decode_channel_message({exact.get(), bytes.size()});
}
std::vector<std::uint8_t> words(std::vector<std::uint32_t> values) {
  std::vector<std::uint8_t> out(4 * values.size());
  std::memcpy(out.data(), values.data(), out.size());
  return out;
}
std::optional<host_message> decode_words(type kind, std::vector<std::uint32_t> values) {
  values.insert(values.begin(), {static_cast<std::uint32_t>(kind), 0});
  return decode(words(values));
}

std::vector<std::uint8_t> an_offer(std::uint32_t relid) {
  std::vector<std::uint8_t> bytes(196);
  bytes[0] = 1;
  for (std::size_t i = 8; i < 184; ++i)
    bytes[i] = static_cast<std::uint8_t>(i);
  std::memcpy(bytes.data() + 184, &relid, 4);
  const std::uint32_t connection = 0x10022;
  std::memcpy(bytes.data() + 192, &connection, 4);
  return bytes;
}

} // namespace

TEST_CASE("a GUID's first three groups are little-endian on the wire") {
  constexpr guid balloon = parse_guid("525074dc-8985-46E2-8057-a307dc18a502");
  constexpr std::array<std::uint8_t, 16> wire = {0xdc, 0x74, 0x50, 0x52, 0x85, 0x89, 0xe2, 0x46,
                                                 0x80, 0x57, 0xa3, 0x07, 0xdc, 0x18, 0xa5, 0x02};
  CHECK(balloon.bytes == wire);
}

TEST_CASE("an offer gives its fields, and needs all of its 196 bytes") {
  auto bytes = an_offer(17);
  const auto got = decode(bytes);
  REQUIRE(got.has_value());
  CHECK(got->type == type::offer);
  CHECK_EQ(got->relid, 17u);
  CHECK_EQ(got->offer.relid, 17u);
  CHECK_EQ(got->offer.connection, 0x10022u);
  CHECK_EQ(unsigned{got->offer.type.bytes[0]}, 8u);
  CHECK_EQ(unsigned{got->offer.type.bytes[15]}, 23u);
  CHECK_EQ(unsigned{got->offer.instance.bytes[0]}, 24u);
  CHECK_EQ(unsigned{got->offer.flags}, 57u << 8 | 56u);
  CHECK_EQ(unsigned{got->offer.mmio_megabytes}, 59u << 8 | 58u);
  CHECK_EQ(std::to_integer<unsigned>(got->offer.user[0]), 60u);
  CHECK_EQ(std::to_integer<unsigned>(got->offer.user[119]), 179u);
  CHECK_EQ(unsigned{got->offer.subchannel}, 181u << 8 | 180u);
  bytes.pop_back();
  CHECK(!decode(bytes).has_value());
}

TEST_CASE("a channel id is 1 to 2047 in every message that has one") {
  CHECK(!decode(an_offer(0)).has_value());
  CHECK(decode(an_offer(2047)).has_value());
  CHECK(!decode(an_offer(2048)).has_value());
  for (const type kind : {type::rescind, type::open_result, type::gpadl_created}) {
    CHECK(!decode_words(kind, {0, 1, 0}).has_value());
    CHECK(decode_words(kind, {2047, 1, 0}).has_value());
    CHECK(!decode_words(kind, {2048, 1, 0}).has_value());
  }
}

TEST_CASE("the short messages give their numbers, and need all of them") {
  const auto rescind = decode_words(type::rescind, {5});
  REQUIRE(rescind.has_value());
  CHECK_EQ(rescind->relid, 5u);
  CHECK(!decode_words(type::rescind, {}).has_value());

  const auto opened = decode_words(type::open_result, {5, 6, 7});
  REQUIRE(opened.has_value());
  CHECK_EQ(opened->relid, 5u);
  CHECK_EQ(opened->open_id, 6u);
  CHECK_EQ(opened->status, 7u);
  CHECK(!decode_words(type::open_result, {5, 6}).has_value());

  const auto created = decode_words(type::gpadl_created, {5, 6, 7});
  REQUIRE(created.has_value());
  CHECK_EQ(created->relid, 5u);
  CHECK_EQ(created->gpadl, 6u);
  CHECK_EQ(created->status, 7u);
  CHECK(!decode_words(type::gpadl_created, {5, 6}).has_value());
  CHECK(!decode_words(type::gpadl_created, {5, 0, 0}).has_value()); // no GPADL is number 0

  const auto torndown = decode_words(type::gpadl_torndown, {6});
  REQUIRE(torndown.has_value());
  CHECK_EQ(torndown->gpadl, 6u);
  CHECK(!decode_words(type::gpadl_torndown, {0}).has_value());
  CHECK(!decode_words(type::gpadl_torndown, {}).has_value());

  CHECK(decode_words(type::offers_delivered, {}).has_value());
  CHECK(decode_words(type::unload_response, {}).has_value());
}

TEST_CASE("a version response may end after its first byte, its state or its connection") {
  std::vector<std::uint8_t> bytes = {15, 0, 0, 0, 0, 0, 0, 0};
  CHECK(!decode(bytes).has_value());
  bytes.push_back(1);
  auto got = decode(bytes);
  REQUIRE(got.has_value());
  CHECK(got->supported);
  CHECK_EQ(unsigned{got->contact_state}, 0u);
  CHECK(!got->connection.has_value());
  bytes.push_back(2);
  got = decode(bytes);
  REQUIRE(got.has_value());
  CHECK_EQ(unsigned{got->contact_state}, 2u);
  bytes.resize(15);
  got = decode(bytes);
  REQUIRE(got.has_value());
  CHECK(!got->connection.has_value()); // three of its four bytes
  bytes.push_back(1);
  got = decode(bytes);
  REQUIRE(got.has_value());
  REQUIRE(got->connection.has_value());
  CHECK_EQ(*got->connection, 0x01000000u);
  bytes[8] = 0;
  got = decode(bytes);
  REQUIRE(got.has_value());
  CHECK(!got->supported);
}

TEST_CASE("a message only a guest sends, an unknown one and a cut header are refused") {
  CHECK(!decode({}).has_value());
  CHECK(!decode({17, 0, 0, 0, 0, 0, 0}).has_value()); // seven bytes
  for (const std::uint32_t kind : {0u, 3u, 5u, 7u, 8u, 9u, 11u, 13u, 14u, 16u, 18u, 24u, 1u << 16})
    CHECK(!decode_words(static_cast<type>(kind), std::vector<std::uint32_t>(50, 1)).has_value());
}
