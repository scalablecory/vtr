// What the second boot region must never do. exFAT keeps one, and a first region that cannot be
// read may have its bytes there. The disk can have become another system's since, or be another
// card than a moment ago: to read from the copy is a help, to write because of it can cost every
// file. Each case says what must be on the disk afterwards, whatever the volume answered on the
// way. The same for FAT: libraries/storage/fat/tests/fat_copies_test.cpp.
#include "harness.hpp"

#include <vector>

namespace {
using namespace vtr;
using namespace vtr::exfat::testing;
using block::block_health;

std::vector<std::byte> film() { return pattern(7, 100 * 512); }

std::vector<std::byte> card_with(std::string_view name, std::span<const std::byte> bytes,
                                 std::uint32_t serial) {
  disk d(small_blocks, false);
  REQUIRE(format(d, {.serial = serial}));
  fs<> f(d);
  REQUIRE(f.mount());
  REQUIRE(f.put(name, bytes));
  REQUIRE(f.unmount());
  return d.media;
}

// Everything that a program does with a card that it finds damaged.
void use(disk& d) {
  fs<> f(d);
  if (!f.mount())
    return;
  if (f.vol.needs_repair())
    (void)f.repair();
  (void)f.put("/new.txt", pattern(9, 700));
  (void)f.unmount();
}

} // namespace

// The disk was partitioned anew: sector 0 has another system's table, and its files begin at
// 1 MiB. The old volume's second region is still there, before them. Then sector 0 is lost.
TEST_CASE("exfat copies: a second region does not take back a disk that is another system's") {
  auto card = card_with("/film.bin", film(), 7);
  std::fill_n(card.begin(), 512, std::byte{0});
  card[446 + 4] = std::byte{0x83};
  store_le32(card.data() + 446 + 8, 2048);
  store_le32(card.data() + 446 + 12, small_blocks - 2048);
  card[510] = std::byte{0x55};
  card[511] = std::byte{0xaa};
  std::fill(card.begin() + 2048 * 512, card.end(), std::byte{0x5a});
  for (const bool for_good : {false, true}) {
    disk d(card, false);
    std::vector<block_health> health(small_blocks, block_health::sound);
    if (for_good)
      d.dev.fail_reads(0, 1);
    else
      d.dev.torn_blocks_fail(health);
    health[0] = block_health::unreadable;
    use(d);
    CHECK(d.media == card);
  }
}

// Somebody asks for the first region to be written from the second one, on a disk that does not
// hold what the second one speaks of. The map of free space tells, which says of every file here
// that its clusters are in use.
TEST_CASE("exfat copies: a repair that is told to use the second region looks at the disk first") {
  const auto card = card_with("/film.bin", film(), 7);
  const auto on = exfat::parse_boot_sector(card, 512, small_blocks).value();
  std::vector<std::byte> empty; // a card without a file: the volume's own clusters are in use
  {
    disk d(small_blocks, false);
    REQUIRE(format(d, {.serial = 7}));
    empty = d.media;
  }
  enum class in_use : std::uint8_t { all, no_file, nothing };
  struct damage {
    in_use map;
    bool mounts, mends;
  };
  for (const damage& one : {damage{in_use::all, true, true}, damage{in_use::no_file, true, false},
                            damage{in_use::nothing, false, false}}) {
    auto now = card;
    const auto map = static_cast<std::ptrdiff_t>(on.heap_offset) * 512;
    if (one.map == in_use::no_file)
      std::copy_n(empty.begin() + map, 512, now.begin() + map);
    if (one.map == in_use::nothing)
      std::fill_n(now.begin() + map, 512, std::byte{0});
    disk d(now, false);
    std::vector<block_health> health(small_blocks, block_health::sound);
    d.dev.torn_blocks_fail(health);
    health[0] = block_health::unreadable;
    fs<> f(d);
    for (const bool read_only : {true, false}) // `io`: the backup speaks of no volume here
      CHECK(f.mount({.read_only = read_only}).error() ==
            (one.mounts ? exfat::error::reads_copy : exfat::error::io));
    const auto by_copies = f.mount_from_copies();
    CHECK_EQ(by_copies.has_value(), one.mounts);
    if (!by_copies) {
      CHECK(by_copies.error() == exfat::error::io);
      CHECK(d.media == now);
      continue;
    }
    CHECK(f.vol.reads_copy());
    CHECK(same(f.get("/film.bin"), film()));
    CHECK(f.put("/new.txt", film()).error() == exfat::error::read_only);
    CHECK(f.repair().error() == exfat::error::read_only);
    REQUIRE(f.unmount());
    const auto mended = f.repair_from_copies();
    CHECK_EQ(mended.has_value(), one.mends);
    CHECK_EQ(f.vol.mounted(), one.mends);
    if (mended) {
      CHECK_EQ(mended->bad_boot_regions, 1u);
      REQUIRE(f.unmount());
    } else {
      CHECK(mended.error() == exfat::error::reads_copy);
    }
    CHECK(d.media == now); // written again, sector 0 is what it was too
    CHECK_EQ(health[0] == block_health::sound, one.mends);
  }
}

// The card has a cluster that no file has, as a cut leaves it, and its sector 0 stays bad.
TEST_CASE("exfat copies: a first region that stays bad when it is written leaves the rest alone") {
  auto card = card_with("/film.bin", film(), 7);
  const auto on = exfat::parse_boot_sector(card, 512, small_blocks).value();
  card[std::size_t{on.heap_offset} * 512 + 20] |= std::byte{0x80};
  disk d(card, false);
  d.dev.fail_reads(0, 1);
  fs<> f(d);
  REQUIRE(f.mount_from_copies());
  CHECK_EQ(f.check().lost_clusters, 1u);
  REQUIRE(f.unmount());
  const auto mended = f.repair_from_copies();
  REQUIRE(!mended);
  CHECK(mended.error() == exfat::error::io);
  CHECK(std::equal(d.media.begin() + 512, d.media.end(), card.begin() + 512));
}

// The first read of a mount fails, and the card reads all of it again a moment later.
TEST_CASE("exfat copies: a first region that failed once is not written over") {
  const auto card = card_with("/film.bin", film(), 7);
  disk d(card, false);
  fs<> f(d);
  d.dev.fail_next(1);
  CHECK(f.mount().error() == exfat::error::reads_copy);
  // Asked for by name neither: the first region can be read while it looks at the disk, and a new
  // mount takes it.
  std::vector<std::uint64_t> bits(
      exfat::repair_bitmap_words(exfat::parse_boot_sector(card, 512, small_blocks).value()));
  d.dev.fail_next(1);
  const auto mended =
      wait(d.dev, exfat::repair_from_copies(f.vol, d.dev, f.mem, f.room, std::span(bits)));
  REQUIRE(!mended);
  CHECK(mended.error() == exfat::error::reads_copy);
  CHECK(d.media == card);
  REQUIRE(f.mount()); // the next one finds nothing wrong
  CHECK(!f.vol.needs_repair());
  REQUIRE(f.unmount());
}

// The map of free space cannot be read, so the volume asks for a repair. Before that comes,
// somebody has put another card in, with the same trouble or with none.
TEST_CASE("exfat copies: a repair writes to no other card than the one that was mounted") {
  const auto first = card_with("/film.bin", film(), 7);
  const auto second = card_with("/holiday.jpg", pattern(77, 300 * 512), 8);
  const auto map = exfat::parse_boot_sector(first, 512, small_blocks)->heap_offset;
  for (const bool both : {false, true}) {
    disk d(first, false);
    d.dev.fail_reads(map, 1);
    fs<> f(d);
    REQUIRE(f.mount());
    REQUIRE(f.vol.needs_repair());
    std::ranges::copy(second, d.media.begin());
    if (!both)
      d.dev.fail_reads(0, 0);
    CHECK(!f.repair());
    CHECK(!f.put("/new.txt", pattern(9, 700)));
    (void)f.unmount();
    CHECK(d.media == second);
  }
}
