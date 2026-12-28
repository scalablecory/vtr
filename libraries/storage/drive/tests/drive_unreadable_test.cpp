// drive: a card with a sector that cannot be read, as a power cut leaves the one that was being
// written. What has a second copy on the card is read from there and written again; whose card it
// is stays the question that it was, and what may be another's is not touched.
#include "erase_kit.hpp"
#include "kit.hpp"

#include <vector>

using namespace drive_tests;

namespace {

constexpr std::string_view large = "/large.bin";
constexpr std::size_t blocks = 72'000; // FAT32 with clusters of one block, and room for it
constexpr std::size_t part_at = 2048;  // where a test's partition begins

// Bytes of which each piece is another one.
std::string long_text() {
  std::string text;
  while (text.size() < 100'000)
    text += "line " + std::to_string(text.size()) + "\n";
  return text;
}

// A card whose sectors a test can lose. The first write to one makes it sound again.
struct worn {
  explicit worn(std::vector<std::byte> bytes)
      : one(std::move(bytes)), health(one.dev.geometry().block_count) {
    one.dev.torn_blocks_fail(health);
  }
  void lose(std::size_t lba) { health[lba] = block::block_health::unreadable; }
  [[nodiscard]] bool is_lost(std::size_t lba) const {
    return health[lba] == block::block_health::unreadable;
  }
  card one;
  std::vector<block::block_health> health;
};

// The volume with this program's file and a large one, at `first` of a card without a table.
std::vector<std::byte> made(std::size_t first = 0, bool with_ours = true) {
  card blank(first + blocks);
  bare_volume v(blank, first, blocks);
  kit::system::format_options how{.sectors_per_cluster = 1, .label = "OTHER"};
#if !defined(DRIVE_TESTS_EXFAT)
  how.type = fat::format_options::type_choice::fat32; // the one FAT with a copy of sector 0
#endif
  REQUIRE(run(v.dev, kit::system::format(v.blocks, v.memory, how)).value->has_value());
  REQUIRE(v.mount());
  if (with_ours)
    v.put(ours, "1\n");
  v.put(large, long_text());
  REQUIRE(v.unmount());
  return v.bytes;
}
std::vector<std::byte> in_a_partition() {
  std::vector<std::byte> bytes = made(part_at);
  const pt::mbr_entry one[] = {{.type = 0x0c, .first = part_at, .count = blocks}};
  REQUIRE(pt::build_mbr(std::span(bytes).first(512), one, 7));
  return bytes;
}

template <class Slot>
struct user {
  explicit user(card& one, drive::options how = {.ours = ours}) : on(in, how) { in.put(one); }
  auto append(std::string_view path, std::string_view text) {
    return run(in, on.append(path, text));
  }
  std::string load(std::string_view path) {
    std::vector<char> memory(200'000);
    const auto got = run(in, on.load(path, std::span(memory)));
    return got.ok() ? text_of(*got.value) : got.text;
  }
  Slot in;
  kit::drive<Slot> on;
};

unsigned faults_of(card& one, std::size_t first = 0) {
  bare_volume v(one, first, first == 0 ? 0 : blocks);
  REQUIRE(v.mount(true));
  return v.faults();
}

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
  CHECK(r.load(ours) == "1\n");
  CHECK_EQ(r.in.changes(), 0u); // who only reads repairs nothing
  CHECK(card.is_lost(first));
  REQUIRE(r.append(ours, "2\n").ok());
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
  REQUIRE(run(r.in, r.on.repair()).ok());
  CHECK(!card.is_lost(bad));
  CHECK(r.load(large) == long_text() + "and one more\n");
  CHECK(r.load(ours) == "1\n" + std::string(3000, 'x'));
  CHECK_EQ(faults_of(card.one), 0u);
}

} // namespace

TEST_CASE("a card whose first sector is lost opens from the copy, and a write repairs it") {
  first_sector_is_lost<slot>(made(), 0);
  first_sector_is_lost<counting_slot>(made(), 0);
}

TEST_CASE("so does a partition whose first sector is lost") {
  first_sector_is_lost<slot>(in_a_partition(), part_at);
  first_sector_is_lost<counting_slot>(in_a_partition(), part_at);
}

TEST_CASE("a card that is held open to be read goes on without its first sector") {
  worn card(made());
  card.lose(0);
  user<counting_slot> r(card.one);
  REQUIRE(run(r.in, r.on.open({.read_only = true})).ok());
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

TEST_CASE("a stranger's card without its first sector is read, and not repaired unasked") {
  worn card(made(0, false));
  card.lose(0);
  user<slot> r(card.one);
  CHECK(r.load(large) == long_text());
  CHECK(r.append(ours, "1\n").is(drive_error::needs_repair));
  CHECK_EQ(r.in.changes(), 0u);
  REQUIRE(run(r.in, r.on.repair()).ok());
  CHECK(r.append(ours, "1\n").ok());
  CHECK_EQ(faults_of(card.one), 0u);
}

// A card that had one volume on all of it, and was divided later: the old copy still stands before
// the first partition, and the table that says so is the sector that is lost.
TEST_CASE("an old copy does not speak for a card that has partitions now") {
  for (const std::size_t first : {std::size_t{2048}, std::size_t{8192}}) {
    std::vector<std::byte> bytes = made();
    const std::vector<std::byte> of_now = made(first);
    bytes.resize(of_now.size());
    std::copy(of_now.begin() + static_cast<std::ptrdiff_t>(first * 512), of_now.end(),
              bytes.begin() + static_cast<std::ptrdiff_t>(first * 512));
    worn card(bytes);
    card.lose(0);
    user<slot> r(card.one);
    CHECK(r.append(ours, "2\n").code == errc::io_failure);
    CHECK(r.load(ours) == "I/O failure");
    CHECK_EQ(r.in.changes(), 0u);
  }
}

TEST_CASE("a card with a GPT whose first sector is lost is not taken for one volume") {
  std::vector<std::byte> bytes = made();
  std::ranges::copy(std::as_bytes(std::span("EFI PART", 8)), bytes.begin() + 512);
  worn card(bytes);
  card.lose(0);
  user<slot> r(card.one);
  CHECK(r.append(ours, "2\n").code == errc::io_failure);
  CHECK_EQ(r.in.changes(), 0u);
}

TEST_CASE("without a sound copy a lost first sector is the device's failure") {
  worn card(made());
  card.lose(0);
  card.lose(kit::is_exfat ? 12 : 6);
  user<slot> r(card.one);
  CHECK(r.append(ours, "2\n").code == errc::io_failure);
  CHECK_EQ(r.in.changes(), 0u);
}

#if defined(DRIVE_TESTS_EXFAT)
// A FAT32 that was written over an exFAT can leave that one's copy in block 12.
TEST_CASE("an old exFAT's copy does not speak for the FAT32 that is there now") {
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
  for (unsigned at = 1;; ++at) {
    worn mine(made());
    card theirs(made());
    const auto before = theirs.bytes();
    user<counting_slot> r(mine.one);
    REQUIRE(run(r.in, r.on.open()).ok());
    mine.lose(bad);
    r.in.next = &theirs;
    r.in.swap_at = at;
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
