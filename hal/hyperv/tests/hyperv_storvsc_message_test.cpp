// Storage packets and the SCSI commands in them: what is written, byte by byte, and what is
// made of answers, true and false. Every answer is read from a copy of its exact size.
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>
#include <vtr/core/endian.hpp>
#include <vtr/hyperv/storvsc_error.hpp>
#include <vtr/hyperv/storvsc_message.hpp>
#include <vtr/testing/testing.hpp>

namespace hv = vtr::hyperv;

namespace {

std::vector<std::byte> bytes(std::initializer_list<unsigned> values) {
  std::vector<std::byte> out;
  for (const unsigned each : values)
    out.push_back(static_cast<std::byte>(each));
  return out;
}

// Calls `read` with the bytes at the end of an allocation of their size.
template <class Read>
auto exactly(std::span<const std::byte> from, Read&& read) {
  std::unique_ptr<std::byte[]> copy(new std::byte[from.size()]);
  if (!from.empty())
    std::memcpy(copy.get(), from.data(), from.size());
  return read(std::span<const std::byte>(copy.get(), from.size()));
}

// A command's answer.
std::vector<std::byte> completion(unsigned adapter, unsigned disk, std::uint32_t transferred,
                                  std::initializer_list<unsigned> sense = {},
                                  unsigned sense_length = 20) {
  std::vector<std::byte> out(64);
  vtr::store_le32(out.data(), 1);
  out[14] = static_cast<std::byte>(adapter);
  out[15] = static_cast<std::byte>(disk);
  out[21] = static_cast<std::byte>(sense_length);
  vtr::store_le32(&out[24], transferred);
  std::size_t at = 28;
  for (const unsigned each : sense)
    out[at++] = static_cast<std::byte>(each);
  return out;
}
int verdict(std::span<const std::byte> packet) {
  const auto result = exactly(packet, hv::parse_scsi_result);
  return result ? static_cast<int>(hv::judge(*result)) : -1;
}
int verdict_of_sense(unsigned key, unsigned code, unsigned qualifier = 0) {
  return verdict(
      completion(0x84, 2, 0, {0x70, 0, key, 0, 0, 0, 0, 10, 0, 0, 0, 0, code, qualifier}));
}
int number(hv::scsi_verdict verdict) { return static_cast<int>(verdict); }

} // namespace

TEST_CASE("a command's packet has every field where the host reads it") {
  const auto packet = hv::write_storage_command({.target = 1, .lun = 7},
                                                hv::scsi_write(0x01020304, 0x0506, 0x0a0c00, true));
  const auto want = bytes({3,    0,    0,    0,                   // execute
                           1,    0,    0,    0,                   // to be completed
                           0,    0,    0,    0,                   // status
                           0x34, 0,    0,    0, 0, 0, 1, 7,       // length, port, target, unit
                           10,   0x14, 0,    0,                   // lengths, a write
                           0,    0x0c, 0x0a, 0,                   // bytes to transfer
                           0x2a, 8,    1,    2, 3, 4, 0, 5, 6, 0, // WRITE(10), forced
                           0,    0,    0,    0, 0, 0, 0, 0, 0, 0, // room for sense data
                           0,    0,    0,    0,                   // queueing
                           0x88, 0,    0,    0,                   // a write, not synchronous
                           60,   0,    0,    0, 0, 0, 0, 0});     // seconds
  CHECK_EQ(want.size(), packet.size());
  CHECK(std::ranges::equal(packet, want));
}

TEST_CASE("a set-up step's packet asks for an answer and carries its number") {
  const auto packet = hv::write_storage_step(hv::storage_operation::query_version, 0x0602);
  auto want = std::vector<std::byte>(64);
  want[0] = std::byte{9};
  want[4] = std::byte{1};
  want[12] = std::byte{2};
  want[13] = std::byte{6};
  CHECK(std::ranges::equal(packet, want));
}

TEST_CASE("a transfer takes the long form only where the short one cannot say it") {
  const auto last_short = hv::scsi_read(0xffff'fff0, 16, 16 * 512);
  CHECK_EQ(int{last_short.length}, 10);
  CHECK_EQ(vtr::load_be32(&last_short.bytes[2]), 0xffff'fff0u);
  CHECK_EQ(int{vtr::load_be16(&last_short.bytes[7])}, 16);
  const auto far = hv::scsi_write(0x1'2345'6789, 1, 512, false);
  CHECK_EQ(int{far.length}, 16);
  CHECK(far.bytes[0] == std::byte{0x8a} && far.bytes[1] == std::byte{0});
  CHECK_EQ(vtr::load_be32(&far.bytes[2]), 1u);
  CHECK_EQ(vtr::load_be32(&far.bytes[6]), 0x2345'6789u);
  CHECK_EQ(vtr::load_be32(&far.bytes[10]), 1u);
  const auto many = hv::scsi_read(0, 0x10000, 0x10000 * 512);
  CHECK_EQ(int{many.length}, 16);
  CHECK(many.bytes[0] == std::byte{0x88});
  CHECK_EQ(vtr::load_be32(&many.bytes[10]), 0x10000u);
}

TEST_CASE("the questions ask for as much as they have room for") {
  CHECK_EQ(hv::scsi_inquiry().transfer_bytes, 36u);
  CHECK(hv::scsi_inquiry().bytes[4] == std::byte{36});
  CHECK_EQ(hv::scsi_read_capacity_10().transfer_bytes, 8u);
  const auto large = hv::scsi_read_capacity_16();
  CHECK(large.bytes[0] == std::byte{0x9e} && large.bytes[1] == std::byte{0x10});
  CHECK_EQ(vtr::load_be32(&large.bytes[10]), large.transfer_bytes);
  const auto caching = hv::scsi_mode_sense_caching();
  CHECK(caching.bytes[2] == std::byte{8});
  CHECK_EQ(std::to_integer<std::uint32_t>(caching.bytes[4]), caching.transfer_bytes);
  const auto units = hv::scsi_report_luns(2056);
  CHECK_EQ(vtr::load_be32(&units.bytes[6]), 2056u);
  for (const auto& each : {hv::scsi_inquiry(), hv::scsi_read_capacity_10(), large, caching})
    CHECK(each.transfer_bytes <= hv::scsi_answer_bytes);
}

TEST_CASE("an answer is one only if it is whole and says so") {
  auto packet = completion(1, 0, 512);
  CHECK(exactly(packet, hv::parse_scsi_result).has_value());
  CHECK(!exactly(std::span(packet).first(63), hv::parse_scsi_result));
  CHECK(!exactly(std::span(packet).first(63), hv::parse_storage_reply));
  CHECK(!exactly(std::span(packet).first(3), hv::parse_scsi_result));
  packet[0] = std::byte{3};
  CHECK(!exactly(packet, hv::parse_scsi_result));
  CHECK(!exactly(packet, hv::parse_storage_reply));
}

TEST_CASE("only what says success everywhere is a success") {
  using enum hv::scsi_verdict;
  CHECK_EQ(verdict(completion(1, 0, 512)), number(good));
  // Pending; success with a flag beside it; an error of the disk alone, and of the host alone.
  CHECK_EQ(verdict(completion(0, 0, 512)), number(failed));
  CHECK_EQ(verdict(completion(0x81, 0, 512)), number(failed));
  CHECK_EQ(verdict(completion(1, 2, 512)), number(failed));
  auto contradictory = completion(1, 0, 512);
  contradictory[8] = std::byte{1};
  CHECK_EQ(verdict(contradictory), number(failed));
}

TEST_CASE("the adapter's status says what became of a command without sense") {
  using enum hv::scsi_verdict;
  struct {
    unsigned adapter, disk;
    hv::scsi_verdict want;
  } const cases[] = {
      {0x04, 0x08, busy},   {0x04, 0x28, busy},   {0x05, 0, busy},   {0x09, 0, timed_out},
      {0x0b, 0, timed_out}, {0x08, 0, gone},      {0x0a, 0, gone},   {0x20, 2, gone},
      {0x60, 2, gone},      {0x04, 0, failed},    {0x02, 0, failed}, {0x12, 0, failed},
      {0x30, 0, failed},    {0x04, 0x18, failed},
  };
  for (const auto& each : cases)
    CHECK_EQ(verdict(completion(each.adapter, each.disk, 0)), number(each.want));
}

TEST_CASE("sense data says why, and whether the command may be sent again") {
  using enum hv::scsi_verdict;
  CHECK_EQ(verdict_of_sense(6, 0x29), number(reset));
  CHECK_EQ(verdict_of_sense(6, 0x2a, 9), number(changed));
  CHECK_EQ(verdict_of_sense(6, 0x3f, 0x0e), number(changed));
  CHECK_EQ(verdict_of_sense(6, 0x3f, 3), number(replaced));
  CHECK_EQ(verdict_of_sense(6, 0x28), number(replaced));
  CHECK_EQ(verdict_of_sense(6, 0x5a), number(attention));
  CHECK_EQ(verdict_of_sense(7, 0x27), number(read_only));
  CHECK_EQ(verdict_of_sense(5, 0x21), number(out_of_range));
  CHECK_EQ(verdict_of_sense(5, 0x20), number(refused));
  CHECK_EQ(verdict_of_sense(2, 0x04, 1), number(busy));
  CHECK_EQ(verdict_of_sense(2, 0x3a), number(gone));
  CHECK_EQ(verdict_of_sense(2, 0x05), number(failed));
  for (const unsigned key : {0u, 1u, 3u, 4u, 11u, 15u})
    CHECK_EQ(verdict_of_sense(key, 0x29), number(failed));
}

TEST_CASE("sense data is read in either format, and only when it is there") {
  using enum hv::scsi_verdict;
  // Descriptor format.
  CHECK_EQ(verdict(completion(0x84, 2, 0, {0x72, 6, 0x29, 0})), number(reset));
  // About an earlier command, in no known format, and not said to be valid.
  const auto fixed = [](unsigned adapter, unsigned format, unsigned length) {
    return verdict(
        completion(adapter, 2, 0, {format, 0, 6, 0, 0, 0, 0, 10, 0, 0, 0, 0, 0x29, 0}, length));
  };
  CHECK_EQ(fixed(0x84, 0x70, 20), number(reset));
  CHECK_EQ(fixed(0x84, 0x71, 20), number(failed));
  CHECK_EQ(fixed(0x84, 0x74, 20), number(failed));
  CHECK_EQ(fixed(0x04, 0x70, 20), number(failed));
  // Too short for its key; and a length past the packet's own, cut to what there is.
  CHECK_EQ(fixed(0x84, 0x70, 2), number(failed));
  CHECK_EQ(fixed(0x84, 0x70, 255), number(reset));
}

TEST_CASE("INQUIRY tells a disk from another device and from nothing") {
  const auto kind = [](unsigned first) { return *exactly(bytes({first}), hv::parse_inquiry); };
  CHECK(kind(0x00) == hv::scsi_device_kind::disk);
  CHECK(kind(0x05) == hv::scsi_device_kind::other);
  CHECK(kind(0x7f) == hv::scsi_device_kind::none);
  CHECK(kind(0x20) == hv::scsi_device_kind::none); // could be there, and is not
  CHECK(!exactly({}, hv::parse_inquiry));
}

TEST_CASE("a capacity is believed only if it can be true") {
  const auto small = [](std::initializer_list<unsigned> from) {
    return exactly(bytes(from), hv::parse_capacity_10);
  };
  CHECK_EQ(small({0, 0, 0, 0xff, 0, 0, 2, 0})->blocks, std::uint64_t{256});
  CHECK_EQ(small({0, 0, 0, 0xff, 0, 0, 0x10, 0})->block_bytes, 4096u);
  CHECK_EQ(small({0xff, 0xff, 0xff, 0xfe, 0, 0, 2, 0})->blocks, std::uint64_t{0xffff'ffff});
  CHECK_EQ(small({0xff, 0xff, 0xff, 0xff, 0, 0, 2, 0})->blocks, std::uint64_t{0});
  CHECK(!small({0, 0, 0, 0xff, 0, 0, 2, 8})); // 520 bytes
  CHECK(!small({0, 0, 0, 0xff, 0, 0, 1, 0})); // 256
  CHECK(!small({0, 0, 0, 0xff, 0, 0, 0, 0})); // none
  CHECK(!small({0, 0, 0, 0xff, 0, 0, 2}));
  const auto large = [](std::initializer_list<unsigned> from) {
    return exactly(bytes(from), hv::parse_capacity_16);
  };
  CHECK_EQ(large({0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 2, 0})->blocks, std::uint64_t{0x1'0000'0001});
  CHECK(!large({0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0, 0, 2, 0}));
  CHECK(!large({0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 2}));
}

TEST_CASE("what MODE SENSE leaves out is taken to be the unsafe way") {
  const auto read = [](std::initializer_list<unsigned> from) {
    return exactly(bytes(from), hv::parse_mode_sense);
  };
  const auto nothing = read({});
  CHECK(!nothing.read_only && !nothing.forced_writes && nothing.volatile_cache);
  const auto safe = read({6, 0, 0x90, 0, 8, 18, 0});
  CHECK(safe.read_only && safe.forced_writes && !safe.volatile_cache);
  CHECK(read({6, 0, 0, 0, 8, 18, 4}).volatile_cache);
  // Behind a block descriptor; cut short; another page; descriptors past the end.
  CHECK(!read({14, 0, 0, 8, 1, 1, 1, 1, 1, 1, 1, 1, 0x88, 18, 0}).volatile_cache);
  CHECK(read({6, 0, 0, 0, 8, 18}).volatile_cache);
  CHECK(read({6, 0, 0, 0, 0x1c, 18, 0}).volatile_cache);
  CHECK(read({6, 0, 0, 255, 8, 18, 0}).volatile_cache);
}

TEST_CASE("REPORT LUNS gives the units a packet can name, and counts the rest") {
  std::array<std::uint8_t, 2> units{};
  const auto read = [&units](std::span<const std::byte> from) {
    units = {};
    return exactly(from, [&units](std::span<const std::byte> answer) {
      return hv::parse_report_luns(answer, units);
    });
  };
  auto three = bytes({0, 0, 0, 24, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0,
                      0, 5, 0, 0,  0, 0, 0, 0, 0, 9, 0, 0, 0, 0, 0, 0});
  CHECK_EQ(*read(three), std::size_t{3});
  CHECK(units[0] == 1 && units[1] == 5);
  // More listed than came: those that did are there all the same.
  CHECK_EQ(*read(std::span(three).first(16)), std::size_t{3});
  CHECK(units[0] == 1 && units[1] == 0);
  // Above 255, and on a second level: left out.
  three[24] = std::byte{0x41};
  three[18] = std::byte{1};
  CHECK_EQ(*read(three), std::size_t{1});
  CHECK_EQ(*read(bytes({0, 0, 0, 0, 0, 0, 0, 0})), std::size_t{0});
  CHECK(!read(bytes({0, 0, 0, 4, 0, 0, 0, 0})));
  CHECK(!read(bytes({0, 0, 0, 0, 0, 0, 0})));
}

TEST_CASE("the controller's codes have a text and a common code each") {
  using enum hv::storvsc_error;
  for (const auto code :
       {no_version, refused, bad_reply, no_disk, not_a_disk, not_ready, command_failed})
    CHECK(std::string(hv::describe(code)) != "StorVSC: unknown error");
  CHECK(hv::to_errc(no_version) == vtr::errc::unsupported);
  CHECK(hv::to_errc(not_a_disk) == vtr::errc::unsupported);
  CHECK(hv::to_errc(bad_reply) == vtr::errc::protocol_violation);
  CHECK(hv::to_errc(no_disk) == vtr::errc::not_connected);
  CHECK(hv::to_errc(refused) == vtr::errc::io_failure);
}
