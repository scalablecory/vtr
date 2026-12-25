// kept: the bytes on the medium, as the README's "On the medium" has them. Media hold this
// format, so a change that fails here is not a new version of the test but a new format, with
// another last byte in both signatures. The checksums are zlib's.
#include "fixture.hpp"

#include <string_view>
#include <vtr/core/endian.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace kept_tests;

namespace {

struct settings {
  std::int32_t celsius = 20;
  std::uint32_t night_from = 22;
};

std::vector<std::byte> bytes_of(std::string_view hex) {
  std::vector<std::byte> out;
  const auto digit = [](char c) { return c <= '9' ? c - '0' : c - 'a' + 10; };
  for (std::size_t i = 0; i + 1 < hex.size(); i += 3)
    out.push_back(static_cast<std::byte>(digit(hex[i]) * 16 + digit(hex[i + 1])));
  return out;
}

// {19, 22}, saved as version 7 of "thermostat" with rank 3.
constexpr std::string_view copy_3 = "76 74 72 6b 65 70 74 02 a9 dd 48 ef 08 00 00 00 "
                                    "03 00 00 00 00 00 00 00 07 00 00 00 00 00 00 00 "
                                    "74 68 65 72 6d 6f 73 74 61 74 00 00 00 00 00 00 "
                                    "00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 "
                                    "13 00 00 00 16 00 00 00 ";
constexpr std::string_view mark_3 = "76 74 72 6d 61 72 6b 02 be 3c eb fe a9 dd 48 ef "
                                    "03 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 ";
constexpr std::string_view mark_5 = "76 74 72 6d 61 72 6b 02 5a 55 7a ad a9 dd 48 ef "
                                    "05 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 ";
constexpr std::string_view mark_7 = "76 74 72 6d 61 72 6b 02 39 70 da 2a a9 dd 48 ef "
                                    "07 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 ";
// The same with rank 6.
constexpr std::string_view copy_6 = "76 74 72 6b 65 70 74 02 22 81 89 84 08 00 00 00 "
                                    "06 00 00 00 00 00 00 00 07 00 00 00 00 00 00 00 "
                                    "74 68 65 72 6d 6f 73 74 61 74 00 00 00 00 00 00 "
                                    "00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 "
                                    "13 00 00 00 16 00 00 00 ";
// Claimed, rank 3, and its mark.
constexpr std::string_view claimed_3 = "76 74 72 6b 65 70 74 02 ef 6b df fe 00 00 00 00 "
                                       "03 00 00 00 00 00 00 00 07 00 00 00 01 00 00 00 "
                                       "74 68 65 72 6d 6f 73 74 61 74 00 00 00 00 00 00 "
                                       "00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 ";
constexpr std::string_view claimed_mark = "76 74 72 6d 61 72 6b 02 e3 7d 2a 8c ef 6b df fe "
                                          "03 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 ";

bool holds(std::span<const std::byte> medium, std::size_t at, std::string_view hex) {
  const std::vector<std::byte> wanted = bytes_of(hex);
  return std::ranges::equal(medium.subspan(at, wanted.size()), wanted);
}
bool filled(std::span<const std::byte> medium, std::size_t from, std::size_t to, std::byte with) {
  return std::ranges::all_of(medium.subspan(from, to - from),
                             [with](std::byte b) { return b == with; });
}

} // namespace

TEST_CASE("kept: the bytes in flash") {
  constexpr std::byte ones{0xff};
  chip c; // programmed by 16 bytes, so that a mark takes 32
  auto kept = c.place<settings>("thermostat", 7);
  REQUIRE(c.run(kept.save({.celsius = 19})).kind == thrown::none);
  const std::size_t one = chip::first, other = one + chip::area;
  CHECK(holds(c.bytes, one, copy_3));
  CHECK(filled(c.bytes, one + 72, one + 256, ones));
  CHECK(holds(c.bytes, one + 256, mark_3));
  CHECK(filled(c.bytes, one + 288, c.bytes.size(), ones));

  // After a start, the next save confirms this copy by two marks and writes the other one.
  auto again = c.place<settings>("thermostat", 7);
  REQUIRE(c.run(again.save({.celsius = 21})).kind == thrown::none);
  CHECK(holds(c.bytes, one + 256, mark_3));
  CHECK(filled(c.bytes, one + 288, one + 512, ones));
  CHECK(holds(c.bytes, one + 512, mark_5));
  CHECK(filled(c.bytes, one + 544, one + 768, ones));
  CHECK(holds(c.bytes, one + 768, mark_7));
  CHECK(filled(c.bytes, one + 800, other, ones));
  CHECK_EQ(load_le64(c.bytes.data() + other + 16), 10u);
  CHECK_EQ(load_le64(c.bytes.data() + other + 256 + 16), 10u);
}

TEST_CASE("kept: a smaller page moves the marks up, to whole program units") {
  // The unit, the page that is told, and where the first and the second mark are for it.
  for (const auto [unit, page, first, second] :
       {std::array{16u, 32u, 96u, 128u}, std::array{1u, 48u, 96u, 144u},
        std::array{64u, 32u, 128u, 192u}, std::array{16u, 1u, 96u, 128u}}) {
    chip c(unit, flash::cut_damage::own_range);
    const auto place = [&] {
      return kept::value<settings>(c.dev,
                                   {.name = "thermostat", .at = 1, .version = 7, .page = page});
    };
    auto kept = place();
    REQUIRE(c.run(kept.save({.celsius = 19})).kind == thrown::none);
    auto again = place();
    REQUIRE(c.run(again.save({.celsius = 21})).kind == thrown::none);
    CHECK(holds(c.bytes, chip::first, copy_3));
    CHECK(filled(c.bytes, chip::first + 72, chip::first + first, std::byte{0xff}));
    CHECK(holds(c.bytes, chip::first + first, mark_3));
    CHECK(holds(c.bytes, chip::first + second, mark_5));
  }
}

TEST_CASE("kept: the bytes on blocks") {
  disk d;
  std::ranges::fill(d.bytes, std::byte{0x77});
  auto kept = d.place<settings>("thermostat", 7);
  REQUIRE(d.run(kept.claim()).kind == thrown::none);
  const std::size_t one = disk::first, other = one + disk::area;
  CHECK(holds(d.bytes, one, claimed_3));
  CHECK(filled(d.bytes, one + 64, one + 512, std::byte{0}));
  CHECK(holds(d.bytes, one + disk::mark, claimed_mark));
  CHECK(filled(d.bytes, one + disk::mark + 32, one + disk::mark + 512, std::byte{0}));
  CHECK(filled(d.bytes, one + disk::mark + 512, other, std::byte{0x77}));
  // The second area is claimed too, with a higher rank: nothing that was there can come back.
  CHECK_EQ(load_le64(d.bytes.data() + other + 16), 6u);
  REQUIRE(d.run(kept.save({.celsius = 19})).kind == thrown::none);
  CHECK_EQ(load_le64(d.bytes.data() + one + 16), 9u);
  CHECK(filled(d.bytes, one + 72, one + 512, std::byte{0}));
  CHECK_EQ(load_le64(d.bytes.data() + one + disk::mark + 16), 9u);
  // No more than the value's blocks.
  CHECK(filled(d.bytes, one + 512, one + disk::mark, std::byte{0x77}));
}

TEST_CASE("kept: blocks of 4096 bytes have the same bytes in the same places") {
  loop events;
  std::vector<std::byte> bytes(8 * 4096, std::byte{0x77});
  block::memory_device<> dev(
      {.block_size = 4096,.volatile_cache = false}, bytes, {}, {});
  const auto run = [&](auto work) { return exec::run(events.ex, settle(std::move(work)), dev); };
  auto kept = kept::value<settings>(dev, {.at = 1, .name = "thermostat", .version = 7});
  REQUIRE(run(kept.claim()).kind == thrown::none);
  CHECK(holds(bytes, 4096, claimed_3));
  CHECK(holds(bytes, 2 * 4096, claimed_mark));
  CHECK_EQ(load_le64(bytes.data() + 3 * 4096 + 16), 6u);
  CHECK_EQ(load_le64(bytes.data() + 4 * 4096 + 16), 6u);
  CHECK(filled(bytes, 0, 4096, std::byte{0x77}));
  CHECK(filled(bytes, 5 * 4096, bytes.size(), std::byte{0x77}));
}

TEST_CASE("kept: the bytes of the format are read, on each medium") {
  chip c;
  c.put(0, bytes_of(copy_3));
  c.put(256, bytes_of(mark_3));
  auto in_flash = c.place<settings>("thermostat", 7);
  CHECK_EQ(c.run(in_flash.load_or({})).value.celsius, 19);
  disk d;
  d.put(0, bytes_of(copy_3));
  auto on_blocks = d.place<settings>("thermostat", 7);
  CHECK_EQ(d.run(on_blocks.load_or({})).value.celsius, 19);
  disk e;
  e.put(disk::area, bytes_of(claimed_3));
  auto claimed = e.place<settings>("thermostat", 7);
  const auto found = e.run(claimed.load());
  CHECK(found.kind == thrown::none);
  CHECK(!found.value.has_value());
}

TEST_CASE("kept: a place of the first format is another version's, and claim() takes it") {
  // The same as copy_3, as the first format had it.
  std::vector<std::byte> old = bytes_of(copy_3);
  old[7] = std::byte{1};
  store_le32(old.data() + 8, 0x691f0ae8);
  on_each_medium([&](auto& medium) {
    medium.put(0, old);
    auto kept = medium.template place<settings>("thermostat", 7);
    CHECK(medium.run(kept.load()).why == kept::error::other_version);
    CHECK(medium.run(kept.save({})).why == kept::error::other_version);
    CHECK_EQ(medium.changes(), 0u);
    CHECK(medium.run(kept.claim()).kind == thrown::none);
    CHECK(!medium.run(kept.load()).value.has_value());
  });
}

namespace {
// Whether a place on blocks that holds only these bytes, under our name, has a value in force.
// Each one that it refuses reads as a first save that did not end.
bool sound(std::vector<std::byte> copy) {
  copy.resize(4096); // a size that is wrong and in the area gets its checksum too
  put_right(copy);
  disk d;
  d.put(0, copy);
  auto kept = d.place<settings>("thermostat", 7);
  const auto found = d.run(kept.load());
  CHECK(found.kind == thrown::none);
  return found.value.has_value();
}
} // namespace

TEST_CASE("kept: a head whose checksum is right and whose fields make no sense is no copy") {
  const std::vector<std::byte> good = bytes_of(copy_3);
  CHECK(sound(good));
  auto bad = good;
  store_le64(bad.data() + 16, 0); // no rank
  CHECK(!sound(bad));
  store_le64(bad.data() + 16, std::uint64_t{1} << 62); // the highest one
  CHECK(sound(bad));
  store_le64(bad.data() + 16, (std::uint64_t{1} << 62) + 1);
  CHECK(!sound(bad));
  bad = good;
  store_le32(bad.data() + 28, 1); // empty, with a value
  CHECK(!sound(bad));
  store_le32(bad.data() + 28, 2); // no kind
  CHECK(!sound(bad));
  bad = good;
  store_le32(bad.data() + 12, 0); // a value without bytes
  CHECK(!sound(bad));
  for (const std::uint32_t size : {4096u - 63, 0x80000000u, 0xffffffffu, 0xffffffc0u}) {
    store_le32(bad.data() + 12, size); // past the area
    CHECK(!sound(bad));
  }
}

TEST_CASE("kept: a rank that nothing can follow is damage to a save, and claim() starts anew") {
  std::vector<std::byte> last = bytes_of(copy_3);
  store_le64(last.data() + 16, (std::uint64_t{1} << 62) - 6);
  CHECK(put_right(last));
  disk d;
  d.put(disk::area, last);
  auto kept = d.place<settings>("thermostat", 7);
  CHECK_EQ(d.run(kept.load_or({})).value.celsius, 19);
  const auto refused = d.run(kept.save({.celsius = 1}));
  CHECK(refused.kind == thrown::malformed_data);
  CHECK(refused.why == kept::error::damaged);
  CHECK_EQ(d.changes(), 0u);
  CHECK(d.run(kept.claim()).kind == thrown::none);
  CHECK(!d.run(kept.load()).value.has_value());
  CHECK(d.run(kept.save({.celsius = 1})).kind == thrown::none);
  CHECK_EQ(d.run(kept.load_or({})).value.celsius, 1);

  store_le64(last.data() + 16, (std::uint64_t{1} << 62) - 7); // one below it is saved over
  CHECK(put_right(last));
  disk e;
  e.put(disk::area, last);
  auto below = e.place<settings>("thermostat", 7);
  CHECK(e.run(below.save({.celsius = 1})).kind == thrown::none);
  CHECK_EQ(e.run(below.load_or({})).value.celsius, 1);
}

TEST_CASE("kept: in flash a copy without a mark of its own is no copy") {
  const auto loads = [](std::string_view copy, std::vector<std::byte> mark) {
    chip c;
    c.put(0, bytes_of(copy));
    if (!mark.empty())
      c.put(256, mark);
    auto kept = c.place<settings>("thermostat", 7);
    return c.run(kept.load()).value.has_value();
  };
  CHECK(loads(copy_3, bytes_of(mark_3)));
  CHECK(!loads(copy_3, {}));
  CHECK(!loads(copy_6, bytes_of(mark_3))); // another copy's
  for (const std::size_t at : {0u, 7u, 8u, 12u, 16u, 31u}) {
    auto mark = bytes_of(mark_3);
    mark[at] ^= std::byte{1};
    CHECK(!loads(copy_3, mark));
  }
  for (const std::uint64_t rank : {std::uint64_t{0}, (std::uint64_t{1} << 62) + 1}) {
    auto mark = bytes_of(mark_3);
    store_le64(mark.data() + 16, rank);
    store_le32(mark.data() + 8, crc32(std::span(mark).subspan(12)));
    CHECK(!loads(copy_3, mark));
  }
}
