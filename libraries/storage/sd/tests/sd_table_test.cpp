// Cards as they are sold: with a partition table, and a FAT or an exFAT volume in it. A drive on
// the simulated card finds the volume, writes nothing outside its partition, and gets at the
// files when the card can no longer read a block.
#include "fixture.hpp"

#include <vtr/core/endian.hpp>
#include <vtr/exfat/drive.hpp>
#include <vtr/fat/drive.hpp>
#include <vtr/partition/build.hpp>
#include <vtr/sd/high_speed.hpp>

#include <algorithm>
#include <array>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

using namespace vtr;
using namespace vtr::sd::tests;

namespace {

using card = sd::card<sd::testing::sim_host, exec::executor>;
using fast_card = sd::high_speed_card<sd::testing::sim_host, exec::executor>;

template <class Card>
using fat_drive = fat::drive<Card>;
template <class Card>
using exfat_drive = exfat::drive<Card>;

constexpr std::uint32_t card_blocks = 8192, first = 2048, volume_blocks = 5000;
enum class table : std::uint8_t { mbr, gpt };

template <class Card>
std::span<std::byte> bytes_of(card_fixture<Card>& on) {
  return {on.sc.block(0).data(), std::size_t{card_blocks} * 512};
}

template <class Card, class T>
T wait(card_fixture<Card>& on, task<T> work) {
  std::optional<T> out;
  const auto store = [](task<T> from, std::optional<T>& into) -> task<void> {
    into.emplace(co_await std::move(from));
  };
  REQUIRE(on.run(store(std::move(work), out)));
  return std::move(*out);
}

// Some bytes everywhere, and a volume with a line in it that a table names. The volume is made on
// a card of its own, by the drive.
template <template <class> class Drive, class Card>
void fill(card_fixture<Card>& on, table how) {
  card_fixture<Card> blank({.blocks = volume_blocks}, false);
  {
    Drive<Card> drive(blank.card);
    REQUIRE(blank.run(drive.erase_and_format()));
    REQUIRE(blank.run(drive.append("/log.txt", "7:00,4\n")));
    REQUIRE(blank.run(drive.close()));
  }
  const auto to = bytes_of(on);
  std::ranges::fill(to, std::byte{0x5a});
  const std::span<const std::byte> volume(blank.sc.block(0).data(),
                                          std::size_t{volume_blocks} * 512);
  std::ranges::copy(volume, to.begin() + std::ptrdiff_t{first} * 512);
  if (how == table::mbr) {
    const partition::mbr_entry one[] = {{.type = 0x07, .first = first, .count = volume_blocks}};
    REQUIRE(partition::build_mbr(to.first(512), one, 7));
  } else {
    const partition::gpt_spec one[] = {{.type = partition::type_guid::basic_data,
                                        .unique = {},
                                        .first = first,
                                        .last = first + volume_blocks - 1}};
    REQUIRE(partition::build_gpt(to, 512, {}, one));
  }
}

template <class Card>
std::vector<std::byte> outside(card_fixture<Card>& on) {
  const auto all = bytes_of(on);
  std::vector<std::byte> rest(all.begin(), all.begin() + std::ptrdiff_t{first} * 512);
  rest.insert(rest.end(), all.begin() + std::ptrdiff_t{first + volume_blocks} * 512, all.end());
  return rest;
}

template <class Card, class Drive>
std::string line_in(card_fixture<Card>& on, Drive& drive) {
  std::array<char, 64> memory;
  const auto text = wait(on, drive.load("/log.txt", std::span<char>(memory)));
  return std::string(text.value_or("(none)"));
}

template <template <class> class Drive, class Card>
void takes_a_line() {
  for (const table how : {table::mbr, table::gpt}) {
    card_fixture<Card> on({.blocks = card_blocks}, false);
    fill<Drive>(on, how);
    const auto before = outside(on);
    for (const std::string_view line : {"8:00,5\n", "9:00,6\n"}) { // the second finds it again
      Drive<Card> drive(on.card);
      REQUIRE(on.run(drive.append("/log.txt", line)));
      REQUIRE(on.run(drive.close()));
    }
    Drive<Card> drive(on.card);
    CHECK(line_in(on, drive) == "7:00,4\n8:00,5\n9:00,6\n");
    CHECK(outside(on) == before);
  }
}

// `lost`: the block, from the volume's first one.
template <template <class> class Drive, class Card>
void gives_the_files(std::uint32_t lost, bool by_copies) {
  card_fixture<Card> on({.blocks = card_blocks}, false);
  fill<Drive>(on, table::mbr);
  const auto before = outside(on);
  on.sc.unreadable.insert(first + lost);
  {
    Drive<Card> drive(on.card);
    if (by_copies)
      REQUIRE(on.run(drive.open_from_copies()));
    CHECK(line_in(on, drive) == "7:00,4\n");
    CHECK(on.sc.unreadable.contains(first + lost)); // nobody asked for a repair
    REQUIRE(on.run(drive.close()));
  }
  if (by_copies) // and that is all: the volume's first block no repair writes
    return;
  Drive<Card> drive(on.card);
  REQUIRE(on.run(drive.repair()));
  CHECK(!on.sc.unreadable.contains(first + lost)); // the card has it anew where it was written
  REQUIRE(on.run(drive.append("/log.txt", "8:00,5\n")));
  CHECK(line_in(on, drive) == "7:00,4\n8:00,5\n");
  CHECK(outside(on) == before);
}

} // namespace

TEST_CASE("sd: a FAT volume in a partition takes a line, and nothing else is written") {
  takes_a_line<fat_drive, card>();
}
TEST_CASE("sd: an exFAT volume in a partition takes a line, and nothing else is written") {
  takes_a_line<exfat_drive, card>();
}
TEST_CASE("sd high speed: a volume in a partition takes a line, and nothing else is written") {
  takes_a_line<fat_drive, fast_card>();
  takes_a_line<exfat_drive, fast_card>();
}

TEST_CASE("sd: an exFAT card that cannot read the volume's first block gives its files") {
  gives_the_files<exfat_drive, card>(0, true);
  gives_the_files<exfat_drive, fast_card>(0, true);
}
TEST_CASE("sd: a FAT card that cannot read the first block of its table gives its files") {
  gives_the_files<fat_drive, card>(1, false);
  gives_the_files<fat_drive, fast_card>(1, false);
}
