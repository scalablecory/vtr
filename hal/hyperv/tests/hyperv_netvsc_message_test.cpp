// NVSP and RNDIS messages: the bytes written, and what the parsers take from exact-size copies.
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <utility>
#include <vector>
#include <vtr/hyperv/error.hpp>
#include <vtr/hyperv/netvsc_error.hpp>
#include <vtr/hyperv/netvsc_message.hpp>
#include <vtr/hyperv/netvsc_spread.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr::hyperv;

namespace {

using words = std::vector<std::uint32_t>;

words written(std::span<const std::byte> bytes) {
  words out(bytes.size() / 4);
  std::memcpy(out.data(), bytes.data(), out.size() * 4);
  return out;
}

// A copy of its exact size on the heap, for the sanitizers.
struct exact {
  explicit exact(const words& from, std::size_t bytes) : memory(new std::byte[bytes]), size(bytes) {
    std::memcpy(memory.get(), from.data(), std::min(bytes, from.size() * 4));
  }
  explicit exact(const words& from) : exact(from, from.size() * 4) {}
  std::span<const std::byte> span() const { return {memory.get(), size}; }
  std::unique_ptr<std::byte[]> memory;
  std::size_t size;
};

std::optional<rndis_frame> packet(const words& head, std::uint32_t bytes) {
  const exact copy(head);
  return parse_rndis_packet(copy.span(), bytes);
}
std::optional<rndis_control> control(const words& message, std::size_t bytes) {
  const exact copy(message, bytes);
  return parse_rndis_control(copy.span());
}

// A PACKET message of 100 bytes with per-packet information, and data after that.
words with_entries(const words& entries) {
  words out = {1, 100, 72, 20, 0, 0, 0, 36, static_cast<std::uint32_t>(entries.size() * 4), 0, 0};
  out.insert(out.end(), entries.begin(), entries.end());
  out.resize(25);
  return out;
}

} // namespace

TEST_CASE("what a host can spread over: the question, and the answers that are one") {
  std::array<std::byte, rndis_request_bytes> area;
  area.fill(std::byte{0xff});
  const std::size_t bytes = write_spread_question(area, 7);
  CHECK_EQ(bytes, 46u);
  // Type, length, id, object, the value's length and place, zero; then the head of the value.
  CHECK(written(std::span(area).first(44)) ==
        words({4, 46, 7, 0x00010203, 18, 20, 0, 0x00120288, 0, 0, 0}));
  CHECK(area[44] == std::byte{0} && area[45] == std::byte{0});

  const auto answer = [](words value, std::size_t size) {
    const exact copy(value, size);
    return parse_spread_capabilities(copy.span());
  };
  const auto can = answer({0x00120288, 0x301, 1, 64, 0x1234'0080}, 18);
  REQUIRE(can.has_value());
  CHECK_EQ(can->channels, 64u);
  CHECK_EQ(can->entries, 128u);
  CHECK(answer({0x00200288, 0x301, 1, 2, 16, 0, 0, 0}, 32).has_value()); // a longer one
  CHECK(!answer({0x00120288, 0x301, 1, 64, 128}, 17));
  CHECK(!answer({0x00120289, 0x301, 1, 64, 128}, 18));
  CHECK(!answer({0x00110288, 0x301, 1, 64, 128}, 18)); // which says that it is shorter
  CHECK(!answer({0x00120288}, 0));
}

TEST_CASE("a table for receiving is written with its key behind it") {
  spread_key key;
  for (std::size_t i = 0; i < key.size(); ++i)
    key[i] = static_cast<std::byte>(i + 1);
  std::array<std::byte, spread_request_bytes> area;
  for (const bool udp : {true, false}) {
    area.fill(std::byte{0xff});
    const std::array<std::uint16_t, 4> table = {0, 3, 1, 2};
    const std::size_t bytes = write_spread(area, 9, key, table, udp);
    CHECK_EQ(bytes, 28u + 40 + 16 + 40);
    const words message = written(std::span(area).first(bytes));
    CHECK(words(message.begin(), message.begin() + 21) ==
          words({5,          124, 9,
                 0x00010204, 96,  20,
                 0, // as every SET
                 0x00280289, 0,   udp ? 0xd701u : 0x1701u,
                 16,         40, // the table's bytes and place
                 40,         56,  0,
                 0,          0, // the key's
                 0,          3,   1,
                 2}));
    CHECK(std::ranges::equal(std::span(area).subspan(84, 40), key));
  }
  // The longest fills the place for it.
  const std::array<std::uint16_t, spread_entries_max> longest{};
  CHECK_EQ(write_spread(area, 9, key, longest, true), area.size());
}

TEST_CASE("each RNDIS message is written as specified, a query's offset apart") {
  std::array<std::byte, rndis_request_bytes> area;
  area.fill(std::byte{0xff});
  const auto said = [&](std::size_t bytes) { return written(std::span(area).first(bytes)); };
  CHECK(said(write_rndis_initialize(area, 7, 0x4000)) == words({2, 24, 7, 1, 0, 0x4000}));
  CHECK(said(write_rndis_halt(area, 8)) == words({3, 12, 8}));
  CHECK(said(write_rndis_query(area, 9, rndis_object::permanent_address)) ==
        words({4, 28, 9, 0x01010101, 0, 20, 0}));
  const std::uint32_t value = 13;
  CHECK(said(write_rndis_set(area, 10, rndis_object::packet_filter,
                             std::as_bytes(std::span(&value, 1)))) ==
        words({5, 32, 10, 0x0001010e, 4, 20, 0, 13}));
  CHECK(said(write_rndis_keepalive(area, 12)) == words({8, 12, 12}));
  CHECK(said(write_rndis_keepalive_complete(area, 11)) == words({0x80000008, 16, 11, 0}));
  area.fill(std::byte{0xff});
  CHECK(said(write_rndis_packet(area, 1514, std::nullopt)) ==
        words({1, 1558, 36, 1514, 0, 0, 0, 0, 0, 0, 0}));
  area.fill(std::byte{0xff});
  // Priority 5, the drop bit, VLAN 0x123.
  CHECK(said(write_rndis_packet(area, 60, std::uint16_t{0xb123})) ==
        words({1, 120, 52, 60, 0, 0, 0, 36, 16, 0, 0, 16, 6, 12, 0x123d}));
}

TEST_CASE("the offload settings are the ones each version's hosts take") {
  const offloads_off older(nvsp_version::v4), newer(nvsp_version::v5);
  CHECK_EQ(older.size, 22u);
  CHECK_EQ(newer.size, 28u);
  const auto number = [](const offloads_off& from, std::size_t at) {
    return std::to_integer<int>(from.bytes[at]);
  };
  CHECK_EQ(number(older, 0), 0x80);
  CHECK_EQ(number(older, 1), 2);
  CHECK_EQ(number(older, 2), 22);
  CHECK_EQ(number(newer, 1), 3);
  CHECK_EQ(number(newer, 2), 28);
  for (const std::size_t at : {4u, 5u, 6u, 7u, 8u, 9u, 11u, 12u})
    CHECK_EQ(number(older, at) + number(newer, at), 2);
  CHECK_EQ(number(newer, 10), 0);
  CHECK_EQ(number(older, 22) + number(older, 23), 0);
  CHECK_EQ(number(newer, 22) + number(newer, 23), 2);
}

TEST_CASE("a short NVSP message reads as zeros past its end, and a long one is cut") {
  const exact brief({108, 1});
  const nvsp_message got = read_nvsp(brief.span());
  CHECK(got.type() == nvsp_type::rndis_packet_complete);
  CHECK_EQ(got.words[1], 1u);
  CHECK_EQ(got.words[2], 0u);
  CHECK_EQ(read_nvsp({}).words[0], 0u);
  words many(20, 5);
  CHECK_EQ(read_nvsp(exact(many).span()).words[9], 5u);
}

TEST_CASE("a frame is found by its offsets, and only within its message") {
  const auto found = packet({1, 100, 36, 56, 0, 0, 0, 0, 0, 0, 0}, 44);
  CHECK(!found); // the message says 100, the caller knows of 44
  words whole = {1, 100, 36, 56, 0, 0, 0, 0, 0, 0, 0};
  whole.resize(25);
  const auto got = packet(whole, 100);
  REQUIRE(got.has_value());
  CHECK_EQ(got->offset, 44u);
  CHECK_EQ(got->bytes, 56u);
  CHECK(!got->tag);
  CHECK(!packet(whole, 99));
  CHECK(!packet(whole, 43));
  // Fewer bytes copied than there are to look at.
  CHECK(!packet({1, 100, 36, 56, 0, 0, 0, 0, 0, 0, 0}, 100));
  CHECK(!packet({1, 40, 28, 4, 0, 0, 0, 0, 0, 0}, 40));
  for (const std::size_t reserved : {9u, 10u}) {
    words odd = whole;
    odd[reserved] = 1;
    CHECK(!packet(odd, 100));
  }
  whole[0] = 7;
  CHECK(!packet(whole, 100));
}

TEST_CASE("the tag is found among other information, which ends where it makes no sense") {
  const auto tag_of = [](const words& entries) {
    const auto got = packet(with_entries(entries), 100);
    CHECK(got.has_value());
    return got && got->tag ? int{*got->tag} : -1;
  };
  CHECK_EQ(tag_of({16, 6, 12, 0x123d}), 0xb123);
  CHECK_EQ(tag_of({16, 0, 12, 9, 16, 6, 12, 0x50}), 5);
  CHECK_EQ(tag_of({20, 6, 16, 0, 0x50}), 5); // the value need not follow at once
  CHECK_EQ(tag_of({16, 0, 12, 9}), -1);
  CHECK_EQ(tag_of({16, 6 | 0x80000000, 12, 0x50}), -1); // the switch's own use of type 6
  CHECK_EQ(tag_of({0, 0, 12, 9, 16, 6, 12, 0x50}), -1); // would be read for ever
  CHECK_EQ(tag_of({8, 6, 4, 0x50}), -1);                // shorter than its own header
  CHECK_EQ(tag_of({20, 6, 12, 0x50}), -1);              // longer than all there is
  CHECK_EQ(tag_of({16, 6, 17, 0x50}), -1);
  CHECK_EQ(tag_of({16, 6, 13, 0x50}), -1); // three bytes are no value
  CHECK_EQ(tag_of({16, 6, 0xffffffff, 0x50}), -1);
  // 18 bytes long, with a sound entry right after them.
  CHECK_EQ(tag_of({18, 0, 12, 9, 16 << 16, 6 << 16, 12 << 16, 0x50 << 16, 0}), -1);
}

TEST_CASE("information must lie in what was copied of the message") {
  words long_message = {1, 1000, 500, 60, 0, 0, 0, 236, 12, 0, 0};
  long_message.resize(64);
  CHECK(packet(long_message, 1000).has_value());
  long_message[8] = 13;
  CHECK(!packet(long_message, 1000));
}

TEST_CASE("each of the adapter's errors has its errc and a text of its own") {
  const std::pair<netvsc_error, vtr::errc> all[] = {
      {netvsc_error::no_version, vtr::errc::unsupported},
      {netvsc_error::refused, vtr::errc::io_failure},
      {netvsc_error::bad_reply, vtr::errc::protocol_violation},
      {netvsc_error::halted, vtr::errc::io_failure},
  };
  std::set<std::string> texts = {describe(netvsc_error{}), describe(netvsc_error{5})};
  CHECK_EQ(texts.size(), 1u); // both unknown
  for (const auto& [code, expected] : all) {
    CHECK_EQ(to_errc(code), expected);
    CHECK(texts.insert(netvsc_errors.describe(static_cast<std::uint16_t>(code))).second);
    try {
      vtr::raise<vtr::io_failure>(code);
    } catch (const vtr::failure& failure) {
      CHECK(failure.is(code));
      CHECK(!failure.is(static_cast<error>(code))); // the bus's domain is another
      CHECK_EQ(std::string(failure.what()), std::string(describe(code)));
    }
  }
}

TEST_CASE("control messages are parsed from their exact bytes") {
  const words started = {0x80000002, 52, 3, 0, 1, 0, 1, 0, 8, 0x4000, 3, 0, 0};
  const auto init = control(started, 52);
  REQUIRE(init.has_value());
  CHECK_EQ(init->request_id, 3u);
  CHECK_EQ(init->max_transfer, 0x4000u);
  CHECK(!control(started, 51));
  CHECK(init->conforms);
  for (const std::size_t field : {4u, 5u, 7u, 8u, 11u, 12u}) {
    words odd = started;
    odd[field] = field == 8 ? 0 : odd[field] + 1;
    CHECK(!control(odd, 52)->conforms);
  }
  words flags = started;
  flags[6] = 0x10;
  CHECK(control(flags, 52)->conforms);

  const words answer = {0x80000004, 28, 4, 0, 4, 16, 1500};
  const exact answer_copy(answer); // which `value` refers to
  const auto query = parse_rndis_control(answer_copy.span());
  REQUIRE(query.has_value());
  CHECK_EQ(query->value.size(), 4u);
  CHECK_EQ(written(query->value)[0], 1500u);
  CHECK(!control(answer, 27));
  CHECK(!control(answer, 20));
  CHECK(!control({0x80000004, 28, 4, 0, 4, 15, 1500}, 28)); // over the header
  CHECK(!control({0x80000004, 28, 4, 0, 4, 17, 1500}, 28));
  CHECK(!control({0x80000004, 28, 4, 0, 4, 0xfffffffc, 1500}, 28));
  CHECK(!control({0x80000004, 28, 4, 0, 0xfffffff0, 16, 1500}, 28));
  CHECK(control({0x80000004, 24, 4, 0, 0, 0}, 24).has_value()); // no value needs no offset

  // A failure says no more than that.
  const auto refused = control({0x80000004, 16, 4, 0xc00000bb}, 16);
  REQUIRE(refused.has_value());
  CHECK_EQ(refused->status, rndis_not_supported);
  CHECK(refused->value.empty());

  CHECK_EQ(control({0x80000005, 16, 9, 0}, 16)->request_id, 9u);
  CHECK(!control({0x80000005, 16, 9}, 12));
  const auto alive = control({0x80000008, 16, 10, 5}, 16);
  REQUIRE(alive.has_value());
  CHECK_EQ(alive->request_id, 10u);
  CHECK_EQ(alive->status, 5u);
  CHECK(control({0x80000008, 16, 10, 0}, 16).has_value());
  CHECK(!control({0x80000008, 16, 10}, 12));
  CHECK_EQ(control({8, 12, 77}, 12)->request_id, 77u);
  CHECK(!control({8, 12}, 8));
  CHECK_EQ(control({7, 20, 0x4001000b, 0, 0}, 20)->status, rndis_media_connect);
  CHECK(!control({7, 20, 0x4001000b, 0}, 16));
  CHECK(control({3, 12}, 8)->type == rndis_type::halt);
  CHECK(!control({3}, 4));
}
