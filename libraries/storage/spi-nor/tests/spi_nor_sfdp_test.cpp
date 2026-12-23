// spi_nor: the SFDP reader on what known parts say of themselves and on tables that are
// wrong, and the commands and pieces computed from a part.
#include <vtr/spi_nor/commands.hpp>
#include <vtr/spi_nor/sfdp.hpp>
#include <vtr/testing/testing.hpp>

#include <string_view>
#include <vector>

#include "known_parts.hpp"

using namespace vtr;
using namespace vtr::spi_nor;
using spi_nor::testing::known;
using spi_nor::testing::sfdp_facts;
using spi_nor::testing::sfdp_image;

namespace {

struct outcome_of_read {
  sfdp_status status{};
  part found;
  std::size_t reads = 0;
};

// Runs the reader over the area; past its end a part reads all ones.
outcome_of_read read(std::span<const std::byte> area) {
  sfdp_reader reader;
  outcome_of_read out;
  while (const auto want = reader.next()) {
    CHECK(want->bytes >= 4 && want->bytes <= sfdp_reader::most_at_once);
    CHECK(want->address + want->bytes <= 1u << 24);
    std::vector<std::byte> bytes(want->bytes, std::byte{0xff});
    for (std::size_t i = 0; i < bytes.size() && want->address + i < area.size(); ++i)
      bytes[i] = area[want->address + i];
    reader.feed(bytes);
    ++out.reads;
    REQUIRE(out.reads < 1000);
  }
  out.status = reader.status();
  if (out.status == sfdp_status::ready) {
    out.found = reader.description();
    CHECK(out.found.address == addressing::unknown || out.found.valid());
  }
  return out;
}
outcome_of_read read(const sfdp_facts& facts) { return read(sfdp_image(facts).bytes()); }

constexpr duration_range ms(std::int64_t typical, std::int64_t factor) {
  return {time::milliseconds(typical), time::milliseconds(typical * factor)};
}
constexpr duration_range us(std::int64_t typical, std::int64_t factor) {
  return {time::microseconds(typical), time::microseconds(typical * factor)};
}

// A small part with everything in its table.
constexpr sfdp_facts small{
    .bytes = 64 * 1024,
    .erases = {{{12, 0x20, {2, 1}, 0}, {15, 0x52, {9, 1}, 0}, {16, 0xd8, {18, 1}, 0}, {}}}};

// --- known parts -----------------------------------------------------------------------------

TEST_CASE("spi_nor: is25wp256's table gives its size, times and 4-byte opcodes") {
  const auto got = read(known("is25wp256").facts);
  REQUIRE(got.status == sfdp_status::ready);
  const part want{.bytes = 32 * 1024 * 1024,
                  .page = 256,
                  .address = addressing::four_opcodes, // named by no table: by convention
                  .has_four_mode = true,
                  .failures = failure_flags::none,
                  .page_takes = us(200, 6),
                  .erases = {{{4096, 0x20, 0x21, ms(48, 8)},
                              {32768, 0x52, 0x5c, ms(160, 8)},
                              {65536, 0xd8, 0xdc, ms(304, 8)},
                              {}}}};
  CHECK(got.found == want);
}

TEST_CASE("spi_nor: mt35xu01g's table names the flag status register, and types out of order") {
  const auto got = read(known("mt35xu01g").facts);
  REQUIRE(got.status == sfdp_status::ready);
  const part want{.bytes = 128 * 1024 * 1024,
                  .page = 256,
                  .address = addressing::four_opcodes,
                  .has_four_mode = true,
                  .failures = failure_flags::flag_status,
                  .page_takes = us(120, 24),
                  .erases = {{{4096, 0x20, 0x21, ms(48, 10)},
                              {32768, 0x52, 0x5c, ms(112, 10)},
                              {131072, 0xd8, 0xdc, ms(192, 10)},
                              {}}}};
  CHECK(got.found == want);
}

TEST_CASE("spi_nor: an erase type without a 4-byte opcode is left out where those are used") {
  const auto got = read(known("w25q512jv").facts);
  REQUIRE(got.status == sfdp_status::ready);
  CHECK(got.found.address == addressing::four_opcodes);
  CHECK(got.found.erases[0] == (erase_type{4096, 0x20, 0x21, ms(64, 14)}));
  CHECK(got.found.erases[1] == (erase_type{65536, 0xd8, 0xdc, ms(160, 14)}));
  CHECK_EQ(got.found.erases[2].bytes, 0u);
  CHECK(got.found.page_takes == us(704, 6));
}

TEST_CASE("spi_nor: a table of the first revision has no times and no way to four bytes") {
  for (const char* name : {"n25q256a", "mx25l25635f"}) {
    const auto got = read(known(name).facts);
    REQUIRE(got.status == sfdp_status::ready);
    CHECK_EQ(got.found.bytes, 32u * 1024 * 1024);
    CHECK_EQ(got.found.page, 256u);
    CHECK(got.found.page_takes == default_page_time);
    CHECK(got.found.erases[0].takes == default_erase_time);
    CHECK(got.found.address == addressing::unknown); // so a driver refuses it
    CHECK(!got.found.valid());
  }
}

TEST_CASE("spi_nor: a small part has three address bytes") {
  const auto got = read(known("w25q80bl").facts);
  REQUIRE(got.status == sfdp_status::ready);
  CHECK(got.found.address == addressing::three);
  CHECK(!got.found.has_four_mode);
  CHECK_EQ(got.found.bytes, 1024u * 1024);
  CHECK(got.found.page_takes == us(832, 4));
}

TEST_CASE("spi_nor: the ways to four address bytes, in order") {
  sfdp_facts facts = small;
  facts.bytes = 32 * 1024 * 1024;
  facts.enter_four = 0x01;
  CHECK(read(facts).found.address == addressing::four_mode);
  facts.enter_four = 0x02;
  CHECK(read(facts).found.address == addressing::four_mode_write_enabled);
  facts.enter_four = 0x03;
  CHECK(read(facts).found.address == addressing::four_mode);
  facts.enter_four = 0x21;
  CHECK(read(facts).found.address == addressing::four_opcodes);
  facts.enter_four = 0x40;
  CHECK(read(facts).found.address == addressing::four_only);
  facts.enter_four = 0x1c; // only registers this driver does not write
  CHECK(read(facts).found.address == addressing::unknown);
  facts.address_code = 2;
  CHECK(read(facts).found.address == addressing::four_only);
  facts.bytes = 16 * 1024 * 1024;
  CHECK(read(facts).found.address == addressing::four_only);
  facts.address_code = 1;
  CHECK(read(facts).found.address == addressing::three);
  CHECK(read(facts).found.has_four_mode);
}

TEST_CASE("spi_nor: a size given as a power of two") {
  sfdp_facts facts = small;
  facts.enter_four = 0x01;
  facts.density = 1u << 31 | 32; // 2^32 bits
  const auto got = read(facts);
  REQUIRE(got.status == sfdp_status::ready);
  CHECK_EQ(got.found.bytes, 512u * 1024 * 1024);
  facts.density = 1u << 31 | 35;
  CHECK_EQ(read(facts).found.bytes, std::uint64_t{1} << 32);
  facts.density = 1u << 31 | 36;
  CHECK(read(facts).status == sfdp_status::unsupported);
  facts.density = 1u << 31 | 2;
  CHECK(read(facts).status == sfdp_status::malformed);
  facts.density = 0xffffffff;
  CHECK(read(facts).status == sfdp_status::unsupported);
}

// --- tables that are wrong -------------------------------------------------------------------

TEST_CASE("spi_nor: no signature is no table, whatever a deaf bus reads") {
  const std::vector<std::byte> zeros(256), ones(256, std::byte{0xff});
  CHECK(read(zeros).status == sfdp_status::no_table);
  CHECK(read(ones).status == sfdp_status::no_table);
  CHECK_EQ(read(ones).reads, 1u);
}

TEST_CASE("spi_nor: a major revision other than 1 is refused") {
  sfdp_image image(small);
  image.bytes()[5] = std::byte{2};
  CHECK(read(image.bytes()).status == sfdp_status::unsupported);
}

TEST_CASE("spi_nor: the newest basic table is used, and the longest of those") {
  sfdp_facts other = small;
  sfdp_image image;
  image.header(1, 6);
  const auto add = [&](std::uint8_t minor, std::uint8_t dwords, std::uint64_t bytes) {
    other.bytes = bytes;
    image.add_table(0xff00, minor, sfdp_image::basic(other), dwords);
  };
  add(5, 16, 64 * 1024);
  add(6, 11, 128 * 1024);
  add(6, 16, 256 * 1024);
  add(6, 14, 512 * 1024);
  add(0, 16, 1024 * 1024);
  const auto got = read(image.bytes());
  REQUIRE(got.status == sfdp_status::ready);
  CHECK_EQ(got.found.bytes, 256u * 1024);
}

TEST_CASE("spi_nor: a basic table that is too short, of another major or absent is none") {
  for (int which = 0; which < 3; ++which) {
    sfdp_image image;
    image.header(1, 6);
    if (which == 0)
      image.add_table(0xff00, 6, sfdp_image::basic(small), 8);
    if (which == 1)
      image.add_table(0xff00, 6, sfdp_image::basic(small), 16, 2);
    if (which == 2)
      image.add_table(0x029d, 6, sfdp_image::basic(small), 16);
    CHECK(read(image.bytes()).status == sfdp_status::unsupported);
  }
}

TEST_CASE("spi_nor: a table that runs out of the 24-bit area is malformed") {
  for (const std::uint16_t id : std::initializer_list<std::uint16_t>{0xff00, 0xff84, 0xff81}) {
    sfdp_image image(small);
    image.add_header(id, 1, 7, 16, 0xffffc4); // four bytes too far
    CHECK(read(image.bytes()).status == sfdp_status::malformed);
  }
  sfdp_image image(small);
  image.add_header(0x029d, 1, 7, 16, 0xffffc4); // nobody reads it
  CHECK(read(image.bytes()).status == sfdp_status::ready);
}

TEST_CASE("spi_nor: erase types are powers of two from 256 bytes to 2 GiB") {
  sfdp_facts facts = small;
  for (const std::uint8_t exponent : std::initializer_list<std::uint8_t>{1, 7, 32, 64, 255}) {
    facts.erases[1].exponent = exponent;
    CHECK(read(facts).status == sfdp_status::malformed);
  }
  facts.erases[1].exponent = 31; // larger than the array: left out
  REQUIRE(read(facts).status == sfdp_status::ready);
  CHECK_EQ(read(facts).found.erases[1].bytes, 65536u);
  facts.erases = {};
  CHECK(read(facts).status == sfdp_status::unsupported);
}

TEST_CASE("spi_nor: a size that is no whole number of bytes, or of erase units") {
  sfdp_facts facts = small;
  facts.density = 64 * 1024 * 8 - 2;
  CHECK(read(facts).status == sfdp_status::malformed);
  facts.density = (64 * 1024 + 256) * 8 - 1;
  CHECK(read(facts).status == sfdp_status::unsupported);
  facts.density = 96 * 1024 * 8 - 1; // three times 32 KiB: 64 KiB does not cover it
  REQUIRE(read(facts).status == sfdp_status::ready);
  CHECK_EQ(read(facts).found.erases[1].bytes, 32768u);
  CHECK_EQ(read(facts).found.erases[2].bytes, 0u);
}

TEST_CASE("spi_nor: two erase types of one size are one") {
  sfdp_facts facts = small;
  facts.erases[3] = {12, 0xd7, {2, 1}, 0};
  const auto got = read(facts);
  REQUIRE(got.status == sfdp_status::ready);
  CHECK_EQ(got.found.erases[1].bytes, 32768u);
  CHECK_EQ(got.found.erases[2].bytes, 65536u);
  CHECK_EQ(got.found.erases[3].bytes, 0u);
}

// --- the sector map --------------------------------------------------------------------------

constexpr std::uint32_t map_of(std::uint32_t regions, bool last) {
  return (regions - 1) << 16 | 2u | (last ? 1u : 0u);
}
constexpr std::uint32_t region(std::uint32_t bytes, std::uint32_t types) {
  return (bytes / 256 - 1) << 8 | types;
}
outcome_of_read read_map(std::initializer_list<std::uint32_t> dwords, int claimed = -1) {
  sfdp_image image(small);
  image.add_table(
      0xff81, 0, std::vector<std::uint32_t>(dwords),
      static_cast<std::uint8_t>(claimed < 0 ? static_cast<int>(dwords.size()) : claimed));
  return read(image.bytes());
}

TEST_CASE("spi_nor: a sector map leaves the erase types that every region of every map has") {
  const auto one = read_map({map_of(2, true), region(4096, 0b0001), region(61440, 0b0111)});
  REQUIRE(one.status == sfdp_status::ready);
  CHECK_EQ(one.found.erases[0].bytes, 4096u);
  CHECK_EQ(one.found.erases[1].bytes, 0u);
  // Two maps, and the commands that tell which is in use.
  const auto two =
      read_map({0xff65'0000, 0x04, map_of(1, false), region(65536, 0b0111), 0xff65'0000, 0x02,
                map_of(2, true), region(32768, 0b0110), region(32768, 0b0011)});
  REQUIRE(two.status == sfdp_status::ready);
  CHECK_EQ(two.found.erases[0].bytes, 32768u);
  CHECK_EQ(two.found.erases[1].bytes, 0u);
}

TEST_CASE("spi_nor: a part with no erase size for all of it is refused") {
  CHECK(read_map({map_of(2, true), region(32768, 0b0001), region(32768, 0b0110)}).status ==
        sfdp_status::unsupported);
}

TEST_CASE("spi_nor: a sector map that does not add up or does not end is malformed") {
  CHECK(read_map({map_of(1, true), region(32768, 0b0111)}).status == sfdp_status::malformed);
  CHECK(read_map({map_of(1, false), region(65536, 0b0111)}).status == sfdp_status::malformed);
  CHECK(read_map({map_of(2, true), region(65536, 0b0111)}).status == sfdp_status::malformed);
  CHECK(read_map({map_of(256, true)}, 255).status == sfdp_status::malformed);
  CHECK(read_map({}).status == sfdp_status::malformed); // a table of no dwords
}

TEST_CASE("spi_nor: a sector map longer than one read is followed across reads") {
  std::vector<std::uint32_t> dwords{map_of(32, true)};
  dwords.insert(dwords.end(), 31, region(2048, 0b0011));
  dwords.push_back(region(2048, 0b0001));
  sfdp_image image(small);
  image.add_table(0xff81, 0, dwords, 33);
  const auto got = read(image.bytes());
  REQUIRE(got.status == sfdp_status::ready);
  CHECK_EQ(got.found.erases[0].bytes, 4096u);
  CHECK_EQ(got.found.erases[1].bytes, 0u);
}

// --- commands --------------------------------------------------------------------------------

std::vector<int> bytes_of(const command& c) {
  std::vector<int> out;
  for (const std::byte b : c.span())
    out.push_back(std::to_integer<int>(b));
  return out;
}

TEST_CASE("spi_nor: a command's bytes with three and with four address bytes") {
  part three = read(small).found;
  CHECK(bytes_of(read_command(three, 0x1234)) == std::vector<int>{0x0b, 0, 0x12, 0x34, 0});
  CHECK(bytes_of(program_command(three, 0x1234)) == std::vector<int>{0x02, 0, 0x12, 0x34});
  CHECK(bytes_of(erase_command(three, three.erases[2], 0x10000)) ==
        std::vector<int>{0xd8, 1, 0, 0});
  CHECK(bytes_of(sfdp_command(0xa1b2c3)) == std::vector<int>{0x5a, 0xa1, 0xb2, 0xc3, 0});
  part own = read(known("is25wp256").facts).found;
  CHECK(bytes_of(read_command(own, 0x1fff000)) == std::vector<int>{0x0c, 1, 0xff, 0xf0, 0, 0});
  CHECK(bytes_of(program_command(own, 0x1fff000)) == std::vector<int>{0x12, 1, 0xff, 0xf0, 0});
  CHECK(bytes_of(erase_command(own, own.erases[0], 0x1fff000)) ==
        std::vector<int>{0x21, 1, 0xff, 0xf0, 0});
  own.address = addressing::four_mode;
  CHECK(bytes_of(read_command(own, 0x1fff000)) == std::vector<int>{0x0b, 1, 0xff, 0xf0, 0, 0});
  CHECK(bytes_of(erase_command(own, own.erases[0], 0x1fff000)) ==
        std::vector<int>{0x20, 1, 0xff, 0xf0, 0});
}

TEST_CASE("spi_nor: a program's piece ends at its page and at the driver's window") {
  const part chip = read(small).found;
  CHECK_EQ(program_piece(chip, 0, 1000, 1024), 256u);
  CHECK_EQ(program_piece(chip, 255, 1000, 1024), 1u);
  CHECK_EQ(program_piece(chip, 100, 7, 1024), 7u);
  CHECK_EQ(program_piece(chip, 100, 1000, 64), 28u);
  CHECK_EQ(program_piece(chip, 128, 1000, 64), 64u);
}

TEST_CASE("spi_nor: an erase takes the largest unit that is aligned and fits") {
  const part chip = read(small).found;
  CHECK_EQ(erase_piece(chip, 0, 65536).bytes, 65536u);
  CHECK_EQ(erase_piece(chip, 0, 61440).bytes, 32768u);
  CHECK_EQ(erase_piece(chip, 4096, 61440).bytes, 4096u);
  CHECK_EQ(erase_piece(chip, 32768, 32768).bytes, 32768u);
  CHECK_EQ(erase_piece(chip, 32768, 28672).bytes, 4096u);
}

TEST_CASE("spi_nor: what a status byte means depends on the part's flags") {
  part chip = read(small).found;
  CHECK(is_ready(chip, 0x00) && is_ready(chip, 0x02));
  CHECK(!is_ready(chip, 0x03) && !is_ready(chip, 0xff));
  CHECK(outcome_of(chip, 0x02, 0x60) == outcome::done);
  chip.failures = failure_flags::status_30h;
  CHECK(outcome_of(chip, 0x02, 0x22) == outcome::failed);
  CHECK(outcome_of(chip, 0x02, 0x42) == outcome::failed);
  CHECK(outcome_of(chip, 0x02, 0x00) == outcome::done);
  chip.failures = failure_flags::flag_status;
  CHECK(is_ready(chip, 0x80));
  CHECK(!is_ready(chip, 0x00) && !is_ready(chip, 0xff));
  CHECK(outcome_of(chip, 0x02, 0x80) == outcome::done);
  CHECK(outcome_of(chip, 0x02, 0x90) == outcome::failed);
  CHECK(outcome_of(chip, 0x02, 0xa0) == outcome::failed);
  CHECK(outcome_of(chip, 0x02, 0x92) == outcome::refused);
}

TEST_CASE("spi_nor: a part that contradicts itself is not valid") {
  const part good = read(small).found;
  CHECK(good.valid());
  const auto with = [&](auto change) {
    part changed = good;
    change(changed);
    return changed.valid();
  };
  CHECK(!part{}.valid());
  CHECK(!with([](part& p) { p.bytes = 0; }));
  CHECK(!with([](part& p) { p.bytes += 256; }));
  CHECK(!with([](part& p) { p.bytes = 32u << 20; })); // past three address bytes
  CHECK(!with([](part& p) { p.page = 100; }));
  CHECK(!with([](part& p) { p.page_takes.most = {}; }));
  CHECK(!with([](part& p) { p.erases[1].bytes = 12288; }));
  CHECK(!with([](part& p) { p.erases[1].takes = {}; }));
  CHECK(!with([](part& p) { p.erases[1] = {}; })); // a gap before the third
  CHECK(!with([](part& p) { std::swap(p.erases[0], p.erases[1]); }));
  CHECK(!with([](part& p) { p.address = addressing::four_opcodes; }));
}

} // namespace
