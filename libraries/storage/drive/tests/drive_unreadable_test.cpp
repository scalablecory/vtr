// drive: a card with a sector that cannot be read, as a power cut leaves the one that was being
// written. What has a second copy on the card is read from there; it is written again when the
// drive can be sure of the copy, and else when a person says so.
#include "worn_kit.hpp"

#include <algorithm>
#include <string_view>
#include <vector>

using namespace drive_tests;

namespace {

// The sectors of the volume that say which clusters the large file has: FAT's table, and exFAT's
// map of what is taken.
std::size_t table_sector() {
  card one(made());
  bare_volume v(one);
  REQUIRE(v.mount(true));
#if defined(DRIVE_TESTS_EXFAT)
  return static_cast<std::size_t>(v.vol.geometry().cluster_sector(2));
#else
  return v.vol.geometry().reserved + 1; // of clusters 128 to 255
#endif
}

template <class Slot>
void first_sector_is_lost(std::vector<std::byte> bytes, std::size_t first) {
  worn card(std::move(bytes));
  card.lose(first);
  user<Slot> r(card.one);
  CHECK(run(r.in, r.on.holds(ours)).is(drive_error::first_block_lost));
  CHECK(r.on.reads_copy());
  CHECK(r.append(ours, "2\n").is(drive_error::first_block_lost));
  CHECK(run(r.in, r.on.repair()).is(drive_error::first_block_lost));
  REQUIRE(run(r.in, r.on.open_from_copies()).ok());
  CHECK(r.load(ours) == "1\n");
  CHECK(r.append(ours, "2\n").is(kit::error::read_only));
  CHECK(r.on.reads_copy());
  REQUIRE(run(r.in, r.on.close()).ok());
  CHECK_EQ(r.in.changes(), 0u);
  CHECK(card.is_lost(first));
  REQUIRE(run(r.in, r.on.repair_from_copies()).ok());
  CHECK(!r.on.is_open());
  REQUIRE(r.append(ours, "2\n").ok());
  CHECK(!r.on.reads_copy());
  CHECK(!card.is_lost(first));
  CHECK(r.load(ours) == "1\n2\n");
  CHECK(r.load(large) == long_text());
  CHECK_EQ(faults_of(card.one, first), 0u);
}

// The sectors that the card can do without, since their bytes stand in a second place or can be
// made anew.
std::vector<std::size_t> spare_sectors() {
  card one(made());
  bare_volume v(one);
  REQUIRE(v.mount(true));
  const auto& on = v.vol.geometry();
#if defined(DRIVE_TESTS_EXFAT)
  return {0, 3, 11, table_sector(), static_cast<std::size_t>(on.cluster_sector(2)) + 1};
#else
  const std::size_t first = on.reserved, second = first + on.fat_sectors;
  return {0, on.fsinfo_sector, first, first + 1, first + 7, second, second + 1, second + 7};
#endif
}

template <class Slot>
void goes_bad_in_use(std::size_t bad) {
  worn card(made());
  user<Slot> r(card.one);
  REQUIRE(run(r.in, r.on.open()).ok());
  card.lose(bad);
  REQUIRE(r.append(large, "and one more\n").ok());
  REQUIRE(r.append(ours, std::string(3000, 'x')).ok());
  REQUIRE(run(r.in, r.on.close()).ok());
  const bool by_name = kit::is_exfat ? bad < 12 : bad == 0;
  REQUIRE(run(r.in, by_name ? r.on.repair_from_copies() : r.on.repair()).ok());
  CHECK(!card.is_lost(bad));
  CHECK(r.load(large) == long_text() + "and one more\n");
  CHECK(r.load(ours) == "1\n" + std::string(3000, 'x'));
  CHECK_EQ(faults_of(card.one), 0u);
}

} // namespace

TEST_CASE("a card whose first sector is lost is read and repaired, each only by that name") {
  first_sector_is_lost<slot>(made(), 0);
  first_sector_is_lost<counting_slot>(made(), 0);
}

TEST_CASE("so does a partition whose first sector is lost") {
  first_sector_is_lost<slot>(in_a_partition(), part_at);
  first_sector_is_lost<counting_slot>(in_a_partition(), part_at);
}

TEST_CASE("a card that is held open to be read by its copies goes on without its first sector") {
  worn card(made());
  card.lose(0);
  user<counting_slot> r(card.one);
  CHECK(run(r.in, r.on.open({.read_only = true})).is(drive_error::first_block_lost));
  REQUIRE(run(r.in, r.on.open_from_copies()).ok());
  for (int i = 0; i < 3; ++i)
    CHECK(r.load(ours) == "1\n");
  CHECK(r.on.is_open());
  CHECK_EQ(r.in.changes(), 0u);
}

TEST_CASE("a sector that is lost while the drive is open, and has a copy, costs nobody a byte") {
  for (const std::size_t bad : spare_sectors()) {
    goes_bad_in_use<slot>(bad);
    goes_bad_in_use<counting_slot>(bad);
  }
}

// The way back to a card that takes changes leads through the repair, also while the drive is open.
TEST_CASE("a drive that is open by its copies is mended, and stays open for writing") {
  worn card(made(0, false));
  card.lose(0);
  user<counting_slot> r(card.one);
  CHECK(run(r.in, r.on.open()).is(drive_error::first_block_lost));
  REQUIRE(run(r.in, r.on.open_from_copies()).ok());
  CHECK(r.on.is_open());
  CHECK(r.on.reads_copy());
  CHECK(r.on.only_reads());
  CHECK(r.load(large) == long_text());
  CHECK(r.append(ours, "1\n").is(kit::error::read_only));
  CHECK_EQ(r.in.changes(), 0u);
  REQUIRE(run(r.in, r.on.repair_from_copies()).ok());
  CHECK(r.on.is_open());
  CHECK(!r.on.only_reads());
  CHECK(!r.on.reads_copy());
  CHECK(r.append(ours, "1\n").ok());
  REQUIRE(run(r.in, r.on.close()).ok());
  CHECK_EQ(faults_of(card.one), 0u);
}

// The next card is no matter of the person who has asked for the copies of this one.
TEST_CASE("a drive that is open by its copies opens the next card without them") {
  worn card(made()), other(made(0, true, 2));
  card.lose(0);
  other.lose(0);
  user<counting_slot> r(card.one);
  REQUIRE(run(r.in, r.on.open_from_copies()).ok());
  r.in.swap_unnoticed(other.one);
  ++r.in.finds;
  CHECK(run(r.in, r.on.holds(ours)).is(drive_error::first_block_lost));
  CHECK_EQ(r.in.changes(), 0u);
}

// open_from_copies() closes a drive that is open for writing, and then nothing is written.
TEST_CASE("a drive that is open for writing goes over to be read by its copies, and back") {
  card one(made());
  user<slot> r(one);
  REQUIRE(run(r.in, r.on.open()).ok());
  REQUIRE(r.append(ours, "2\n").ok());
  REQUIRE(run(r.in, r.on.open_from_copies()).ok());
  const unsigned before = r.in.changes();
  CHECK(r.load(ours) == "1\n2\n");
  CHECK(!r.on.reads_copy());
  CHECK(r.append(ours, "3\n").is(kit::error::read_only));
  CHECK_EQ(r.in.changes(), before);
  CHECK_EQ(faults_of(one), 0u);
  REQUIRE(run(r.in, r.on.open()).ok());
  CHECK(r.append(ours, "3\n").ok());
}

TEST_CASE("a drive that is open to be read refuses each repair") {
  worn card(made());
  user<slot> r(card.one);
  REQUIRE(run(r.in, r.on.open({.read_only = true})).ok());
  CHECK(run(r.in, r.on.repair()).is(kit::error::read_only));
  CHECK(run(r.in, r.on.repair_from_copies()).is(kit::error::read_only));
  CHECK(r.append(ours, "2\n").is(kit::error::read_only));
  CHECK_EQ(r.in.changes(), 0u);
}

// A bad contact, not a lost sector: no volume is opened by the copy of its first one.
TEST_CASE("one read that fails at a mount is made again, and no copy is asked") {
  const std::vector<std::byte> bytes = made();
  for (unsigned at = 1; at < 12; ++at) {
    card one(bytes);
    user<slot> r(one);
    r.in.fail_at = at;
    const bool was_open = run(r.in, r.on.open({.read_only = true})).ok();
    CHECK(was_open);
    CHECK(!r.on.reads_copy());
    r.in.fail_at = 0;
    CHECK(r.append(ours, "2\n").is(kit::error::read_only));
    r.in.fail_at = at;
    r.in.fail_count = 1;
    REQUIRE(run(r.in, r.on.open()).ok());
    r.in.fail_at = 0;
    CHECK(r.append(ours, "2\n").ok());
    CHECK(!r.on.reads_copy());
  }
}

#if defined(DRIVE_TESTS_EXFAT)
// A sector of the root directory is lost. exFAT needs all of it to go on, so nothing is opened but
// by who saves the files: that one gets the others, and hears that there may be more.
TEST_CASE("the files beside a lost sector of the root directory are read by its copies") {
  std::vector<std::byte> bytes;
  std::size_t lost = 0;
  const auto name = [](int i) { return "/one name of many " + std::to_string(i); };
  {
    card one(made());
    user<slot> r(one);
    for (int i = 0; i < 9; ++i)
      REQUIRE(r.append(name(i), "x\n").ok());
    REQUIRE(run(r.in, r.on.close()).ok());
    bytes = one.bytes();
  }
  const std::u16string_view part = u"y 5"; // a name entry holds 15 letters of 16 bits
  std::vector<std::byte> wanted;
  for (const char16_t letter : part) {
    wanted.push_back(static_cast<std::byte>(letter & 0xff));
    wanted.push_back(static_cast<std::byte>(letter >> 8));
  }
  const auto at = std::ranges::search(bytes, wanted).begin();
  REQUIRE(at != bytes.end());
  lost = static_cast<std::size_t>(at - bytes.begin()) / 512;
  worn card(bytes);
  card.lose(lost);
  user<counting_slot> r(card.one);
  CHECK(!r.append(ours, "2\n").ok());
  CHECK(!run(r.in, r.on.repair()).ok());
  CHECK(!run(r.in, r.on.open({.read_only = true})).ok());
  REQUIRE(run(r.in, r.on.open_from_copies()).ok());
  const auto shown = run(r.in, r.on.list("/"));
  REQUIRE(shown.ok());
  CHECK(!shown.value->is_whole());
  CHECK(shown.value->size() >= 4);
  CHECK(shown.value->size() < 11);
  std::size_t loaded = 0;
  for (int i = 0; i < 9; ++i) // one that fails does not close the drive
    loaded += r.load(name(i)) == "x\n";
  loaded += r.load(ours) == "1\n";
  loaded += r.load(large) == long_text();
  CHECK_EQ(loaded, shown.value->size());
  CHECK(!run(r.in, r.on.holds("/never there")).ok()); // "no" would be a guess
  CHECK(r.on.is_open());
  CHECK_EQ(r.in.changes(), 0u);
  // The next card is another one: it is not read by its copies, nor as if it were this one.
  worn other(made(0, true, 2));
  other.lose(0);
  r.in.swap_unnoticed(other.one);
  ++r.in.finds;
  CHECK(run(r.in, r.on.holds(ours)).is(drive_error::first_block_lost));
}
#endif

#if !defined(DRIVE_TESTS_EXFAT)
// The second table says where the file goes on, and may be old: nothing on the card tells.
TEST_CASE("a file that only the second table knows is given to who asks for it by that name") {
  worn card(made());
  user<slot> r(card.one);
  REQUIRE(run(r.in, r.on.make_directory("/more")).ok()); // right behind the large file
  for (int i = 0; i < 8; ++i) // so many names that the directory has a second cluster
    REQUIRE(r.append("/more/one name of many " + std::to_string(i), "x").ok());
  const auto before = r.in.changes();
  card.lose(table_sector());
  CHECK(r.load(large).contains("open_from_copies()"));
  CHECK(r.on.reads_copy());
  const auto there = run(r.in, r.on.holds("/more/none")); // "no" would be a guess
  CHECK(there.is(drive_error::file_table_lost));
  CHECK(r.load(ours) == "1\n");
  CHECK(!r.on.reads_copy()); // no part of this one is there
  REQUIRE(run(r.in, r.on.open({.read_only = true})).ok());
  CHECK(r.load(large).contains("open_from_copies()"));
  REQUIRE(run(r.in, r.on.open_from_copies()).ok());
  CHECK(r.load(large) == long_text());
  CHECK(r.on.reads_copy());
  CHECK_EQ(r.in.changes(), before);
}
#endif

// A card that had one volume on all of it, and was divided later: the old copy still stands before
// the first partition, and the table that says so is the sector that is lost.
TEST_CASE("refused: an old copy that speaks for a card which has partitions now") {
  for (const std::size_t first : {std::size_t{2048}, std::size_t{8192}}) {
    std::vector<std::byte> bytes = made();
    const std::vector<std::byte> of_now = made(first);
    bytes.resize(of_now.size());
    std::copy(of_now.begin() + static_cast<std::ptrdiff_t>(first * 512), of_now.end(),
              bytes.begin() + static_cast<std::ptrdiff_t>(first * 512));
    worn card(bytes);
    card.lose(0);
    user<slot> r(card.one);
    CHECK(!r.append(ours, "2\n").ok());
    CHECK(!run(r.in, r.on.holds(ours)).ok());
    CHECK(!run(r.in, r.on.repair_from_copies()).ok());
    CHECK_EQ(r.in.changes(), 0u);
  }
}

TEST_CASE("refused: a card with a GPT whose first sector is lost, as one volume") {
  std::vector<std::byte> bytes = made();
  std::ranges::copy(std::as_bytes(std::span("EFI PART", 8)), bytes.begin() + 512);
  worn card(bytes);
  card.lose(0);
  user<slot> r(card.one);
  CHECK(r.append(ours, "2\n").code == errc::io_failure);
  CHECK_EQ(r.in.changes(), 0u);
}

TEST_CASE("refused: a lost first sector without a sound copy, as the device's failure") {
  worn card(made());
  card.lose(0);
  card.lose(kit::is_exfat ? 12 : 6);
  user<slot> r(card.one);
  CHECK(r.append(ours, "2\n").code == errc::io_failure);
  CHECK_EQ(r.in.changes(), 0u);
}

#if defined(DRIVE_TESTS_EXFAT)
// A FAT32 that was written over an exFAT can leave that one's copy in block 12.
TEST_CASE("refused: an old exFAT's copy that speaks for the FAT32 which is there now") {
  std::vector<std::byte> bytes = made();
  std::ranges::fill(std::span(bytes).first(12 * 512), std::byte{0});
  std::byte* const boot = bytes.data() + 6 * 512; // the start of FAT32's own copy
  boot[0] = std::byte{0xeb};
  boot[1] = std::byte{0x58};
  boot[2] = std::byte{0x90};
  boot[12] = std::byte{2};  // bytes in a sector: 512
  boot[13] = std::byte{1};  // sectors in a cluster
  boot[14] = std::byte{32}; // sectors before the FATs
  boot[16] = std::byte{2};  // FATs
  boot[21] = std::byte{0xf8};
  boot[34] = std::byte{1}; // 65,536 sectors
  boot[37] = std::byte{2}; // of which each FAT has 512
  std::ranges::copy(std::as_bytes(std::span("FAT32   ", 8)), boot + 82);
  boot[510] = std::byte{0x55};
  boot[511] = std::byte{0xaa};
  REQUIRE(pt::volume_in(std::span(bytes).subspan(6 * 512, 512)) == pt::contents::fat);
  worn card(bytes);
  card.lose(0);
  user<slot> r(card.one);
  CHECK(r.append(ours, "2\n").code == errc::io_failure);
  CHECK_EQ(r.in.changes(), 0u);
}
#endif

// The reader goes on by itself with another card, which answers in the place of the one that lost
// the sector: also while that one is repaired.
TEST_CASE("a repair that lost its card writes nothing to the one that is there now") {
  for (const std::size_t bad : spare_sectors()) {
    if (bad == 0) // the look before the repair reads it, and then the repair is of the next card
      continue;
    worn mine(made());
    card theirs(made());
    const auto before = theirs.bytes();
    user<counting_slot> r(mine.one);
    REQUIRE(run(r.in, r.on.open()).ok());
    r.in.next = &theirs;
    r.in.lost = bad;
    r.in.swaps_at_lost = true;
    r.in.swap_at = 1; // the read that fails, and each after it is of the other card
    const bool done = run(r.in, r.on.repair()).ok();
    if (r.in.swapped)
      CHECK(!done);
    CHECK(theirs.bytes() == before);
  }
}

// The same at the request after the one that failed, and at each later one.
TEST_CASE("after a read that failed nothing is written to a card that came into the place") {
  const std::size_t bad = table_sector();
  unsigned kept_off = 0;
  const std::vector<std::byte> before = made();
  for (unsigned at = 1;; at += at < 30 ? 1 : 113) { // FAT's repair is 3000 reads
    REQUIRE(at < 6000);
    worn mine(before);
    card theirs(before);
    user<swapping> r(mine.one);
    REQUIRE(run(r.in, r.on.open()).ok());
    mine.lose(bad);
    r.in.next = &theirs;
    r.in.lost = bad;
    r.in.at = at;
    const bool done = r.append(large, "and one more\n").ok();
    if (!r.in.swapped) {
      CHECK(done);
      CHECK(theirs.bytes() == before);
      CHECK(at > 3);
      CHECK(kept_off > 0 || kit::is_exfat); // exFAT has its map in memory, and asks no copy
      break;
    }
    // A call that has done nothing yet does all of it on the card that is there: README, "A card
    // that is exchanged on an open drive".
    kept_off += !done;
    if (!done) {
      CHECK(theirs.bytes() == before);
    } else {
      REQUIRE(run(r.in, r.on.close()).ok());
      CHECK(r.load(large) == long_text() + "and one more\n");
      CHECK_EQ(faults_of(theirs), 0u);
    }
  }
}
