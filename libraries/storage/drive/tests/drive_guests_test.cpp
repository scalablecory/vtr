// drive: cards that somebody else has written. A file that a camera protects, names that are no
// names here, a neighbor whose first block is damaged, and what a call leaves in memory for a card
// that goes to a PC next.
#include "kit.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>

using namespace drive_tests;
namespace pt = vtr::partition;
using drive_error = vtr::drive::error;

namespace {

constexpr std::string_view ours = "/log.csv";

struct rig {
  explicit rig(card& one, drive::options how = {.ours = ours}) : on(in, how) { in.put(one); }
  auto append(std::string_view path, std::string_view text) {
    return run(in, on.append(path, text));
  }
  slot in;
  test_drive on;
};

std::vector<std::byte> empty_card(std::size_t blocks = 4096) {
  card one(blocks);
  rig r(one);
  REQUIRE(run(r.in, r.on.erase_and_format()).ok());
  return one.bytes();
}

// Changes the entry of `name` in a card's bytes: its attribute that it can only be read, or its
// letters. A name has up to 13 letters, so that it has one part.
struct entry_of {
  entry_of(std::vector<std::byte>& card, std::string_view name) : bytes(&card) {
    const auto unit = [&](std::size_t p, std::size_t i) { return load_le16(&card[p + i]); };
    for (std::size_t p = 0; p + 96 <= card.size(); p += 32) {
      const bool begins =
          kit::is_exfat ? card[p] == std::byte{0x85} : card[p + 11] == std::byte{0x0f};
      bool same = begins;
      for (std::size_t i = 0; same && i < name.size(); ++i)
        same = unit(p, letter(i)) == static_cast<unsigned char>(name[i]);
      if (same) {
        at = p;
        return;
      }
    }
    REQUIRE(false);
  }
  static std::size_t letter(std::size_t i) {
    static constexpr std::size_t in_fat[] = {1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30};
    return kit::is_exfat ? 66 + 2 * i : in_fat[i];
  }
  void set_letter(std::size_t i, char16_t to) {
    store_le16(&(*bytes)[at + letter(i)], to);
    finish();
  }
  void protect() {
    (*bytes)[at + (kit::is_exfat ? 4 : 32 + 11)] |= std::byte{1};
    finish();
  }

private:
  void finish() {
#if defined(DRIVE_TESTS_EXFAT)
    store_le16(&(*bytes)[at + 2], exfat::set_checksum({&(*bytes)[at], 96}));
#endif
  }
  std::vector<std::byte>* bytes;
  std::size_t at = 0;
};

} // namespace

TEST_CASE("a file that is marked as read-only is not changed, replaced or removed") {
  auto bytes = empty_card();
  {
    card one(bytes);
    rig r(one);
    REQUIRE(r.append("/a photo.jpg", "a photo").ok());
    REQUIRE(run(r.in, r.on.make_directory("/a folder")).ok());
    bytes = one.bytes();
  }
  entry_of(bytes, "a photo.jpg").protect();
  entry_of(bytes, "a folder").protect(); // which PCs do for a folder with a picture of its own
  for (const bool open : {false, true}) {
    card one(bytes);
    rig r(one);
    if (open)
      REQUIRE(run(r.in, r.on.open()).ok());
    const auto more = r.append("/a photo.jpg", "!");
    CHECK(more.is(kit::error::read_only));
    CHECK(more.kind == thrown::state_conflict);
    CHECK(run(r.in, r.on.keep("/a photo.jpg", "other")).is(kit::error::read_only));
    CHECK(run(r.in, r.on.remove("/a photo.jpg")).is(kit::error::read_only));
    CHECK_EQ(loaded(one, "/a photo.jpg"), "a photo");
    CHECK_EQ(r.on.is_open(), open);
    CHECK(run(r.in, r.on.remove("/a folder")).ok());
  }
}

TEST_CASE("list() leaves out what is no name here, and is not whole then") {
  struct change {
    const char* name;
    std::size_t letter;
    char16_t to;
  };
  const change changes[] = {
      {"logs+may.txt", 4, u'/'}, {"+", 0, u'.'}, {".+", 1, u'.'}, {"a+zero", 1, u'\0'}};
  for (const change& one_change : changes) {
    if (!kit::is_exfat && one_change.to == 0)
      continue; // it ends a long name of FAT
    auto bytes = empty_card();
    {
      card one(bytes);
      rig r(one);
      REQUIRE(run(r.in, r.on.make_directory("/logs")).ok());
      REQUIRE(r.append("/logs/may.txt", "of ours").ok());
      REQUIRE(r.append(std::string("/") + one_change.name, "bait").ok());
      bytes = one.bytes();
    }
    entry_of(bytes, one_change.name).set_letter(one_change.letter, one_change.to);
    card one(bytes);
    rig r(one);
    const auto files = run(r.in, r.on.list("/"));
    REQUIRE(files.ok());
    CHECK(!files.value->is_whole());
    CHECK_EQ(files.value->size(), std::size_t{2});
    for (const drive::entry& file : *files.value)
      CHECK(file.name == "logs" || file.name == "log.csv");
  }
}

#if !defined(DRIVE_TESTS_EXFAT)
TEST_CASE("list() leaves out a short name with a slash in it") {
  auto bytes = empty_card();
  {
    card one(bytes);
    rig r(one);
    REQUIRE(r.append("/A-B.TXT", "bait").ok());
    bytes = one.bytes();
  }
  const auto found = std::ranges::search(bytes, std::as_bytes(std::span("A-B     TXT", 11)));
  REQUIRE(!found.empty());
  found[1] = std::byte{'/'};
  card one(bytes);
  rig r(one);
  const auto files = run(r.in, r.on.list("/"));
  REQUIRE(files.ok());
  CHECK(!files.value->is_whole());
  CHECK_EQ(files.value->size(), std::size_t{1});
}
#endif

TEST_CASE("a volume beside a damaged one is taken only with the program's file on it") {
  constexpr std::uint8_t type = kit::is_exfat ? 0x07 : 0x0c;
  // `other`: the type of the damaged neighbor.
  const auto divided = [&](std::uint8_t other, bool is_first, const char* file) {
    card whole(2048 + 2 * 4096);
    auto bytes = whole.bytes();
    card one(empty_card());
    rig r(one);
    REQUIRE(run(r.in, r.on.remove(ours)).ok());
    REQUIRE(r.append(file, "one\n").ok());
    const auto volume = one.bytes();
    const std::uint64_t sound = is_first ? 2048 + 4096 : 2048;
    const std::uint64_t damaged = is_first ? 2048 : 2048 + 4096;
    std::ranges::copy(volume, bytes.begin() + static_cast<std::ptrdiff_t>(sound * 512));
    // The neighbor is a volume whose first block is gone.
    std::copy(volume.begin() + 512, volume.end(),
              bytes.begin() + static_cast<std::ptrdiff_t>((damaged + 1) * 512));
    const pt::mbr_entry entries[] = {
        {.type = is_first ? other : type, .first = 2048, .count = 4096},
        {.type = is_first ? type : other, .first = 2048 + 4096, .count = 4096}};
    pt::build_mbr(std::span(bytes).first(512), entries, 7);
    return bytes;
  };
  for (const bool is_first : {false, true}) {
    static constexpr std::uint8_t others[] = {0x01, 0x04, 0x06, 0x07, 0x0b, 0x0c, 0x0e};
    for (const std::uint8_t other : others) {
      const auto theirs = divided(other, is_first, "/theirs.txt");
      card one(theirs);
      rig r(one);
      CHECK(r.append(ours, "1\n").is(drive_error::which_partition));
      CHECK(run(r.in, r.on.erase_and_format()).is(drive_error::which_partition));
      CHECK(run(r.in, r.on.open()).is(drive_error::which_partition));
      rig nameless(one, {});
      CHECK(nameless.append(ours, "1\n").is(drive_error::which_partition));
      CHECK(run(nameless.in, nameless.on.erase_and_format()).is(drive_error::which_partition));
      CHECK(one.bytes() == theirs);
    }
    card one(divided(type, is_first, "/log.csv"));
    rig r(one);
    CHECK(r.append(ours, "two\n").ok());
    CHECK_EQ(loaded(one, ours, {.ours = ours}), "one\ntwo\n");
    CHECK(run(r.in, r.on.erase_and_format()).ok());
    CHECK_EQ(loaded(one, ours, {.ours = ours}), "");
    // What another system has is no neighbor that could be meant.
    card linux_beside(divided(0x83, is_first, "/theirs.txt"));
    CHECK(rig(linux_beside).append(ours, "1\n").ok());
  }
}

// A disk with an MBR and a partition of 4096 blocks for each type, one behind another, all of them
// full of a byte that no volume begins with.
std::vector<std::byte> with_partitions(std::span<const std::uint8_t> types) {
  std::vector<std::byte> bytes((2048 + 3 * 4096) * 512, std::byte{0x5a});
  std::array<pt::mbr_entry, 3> entries{};
  for (std::size_t i = 0; i < types.size(); ++i)
    entries[i] = {
        .type = types[i], .first = static_cast<std::uint32_t>(2048 + i * 4096), .count = 4096};
  pt::build_mbr(std::span(bytes).first(512), std::span(entries).first(types.size()), 7);
  return bytes;
}

TEST_CASE("erase_and_format() takes the only partition for files, and leaves all else") {
  constexpr std::uint8_t mine = kit::is_exfat ? 0x07 : 0x0c, linux = 0x83;
  for (const bool is_first : {false, true}) {
    const std::uint8_t types[] = {is_first ? mine : linux, is_first ? linux : mine};
    const auto before = with_partitions(types); // as a cut in an erase leaves it
    card one(before);
    rig r(one);
    REQUIRE(run(r.in, r.on.erase_and_format()).ok());
    const auto after = one.bytes();
    const auto from = (2048 + (is_first ? 0 : 4096)) * 512, to = from + 4096 * 512;
    CHECK(std::equal(before.begin(), before.begin() + from, after.begin()));
    CHECK(std::equal(before.begin() + to, before.end(), after.begin() + to));
    CHECK(r.append(ours, "one\n").ok());
    CHECK_EQ(loaded(one, ours, {.ours = ours}), "one\n");
    // And cut again, in the first write of the next one.
    auto cut = one.bytes();
    std::fill_n(cut.begin() + from, 512, std::byte{0});
    card again(cut);
    rig s(again);
    REQUIRE(run(s.in, s.on.erase_and_format()).ok());
    CHECK(std::equal(before.begin(), before.begin() + from, again.bytes().begin()));
    CHECK_EQ(loaded(again, ours, {.ours = ours}), "");
  }
}

TEST_CASE("erase_and_format() erases nothing when it is not clear what is meant") {
  constexpr std::uint8_t mine = kit::is_exfat ? 0x07 : 0x0c;
  const struct {
    std::vector<std::uint8_t> types;
    drive_error want;
  } disks[] = {{{0x83}, drive_error::other_partitions},
               {{0x82, 0x83, 0xa5}, drive_error::other_partitions},
               {{mine, mine}, drive_error::which_partition},
               {{0x0b, 0x83, 0x07}, drive_error::which_partition}};
  for (const auto& [types, want] : disks) {
    const auto before = with_partitions(types);
    card one(before);
    rig r(one);
    const auto got = run(r.in, r.on.erase_and_format());
    CHECK(got.is(want));
    CHECK(one.bytes() == before);
  }
}

TEST_CASE("on an open drive no call leaves anything in memory that is not on the card") {
  card one(empty_card(8192));
  rig r(one);
  REQUIRE(run(r.in, r.on.open()).ok());
  const std::string large(8192 * 512, 'x');
  const std::string_view path = "/settings of a long name.txt";
  unsigned calls = 0;
  const auto check = [&](bool ok, bool should) {
    ++calls;
    CHECK_EQ(ok, should);
    REQUIRE(r.on.is_open());
    r.in.writes = 0;
    REQUIRE(run(r.in, r.on.volume().sync()).value->has_value());
    CHECK_EQ(r.in.writes, 0u);
  };
  check(r.append("/a line of it.txt", "one").ok(), true);
  check(r.append("/a line of it.txt", "two").ok(), true);
  for (const char* text : {"20", "21", "22"})
    check(run(r.in, r.on.keep(path, text)).ok(), true);
  check(run(r.in, r.on.keep(path, large)).ok(), false);
  check(r.append(path, large).ok(), false);
  check(run(r.in, r.on.make_directory("/a directory/and one in it")).ok(), true);
  check(run(r.in, r.on.make_directory("/a line of it.txt/x")).ok(), false);
  check(run(r.in, r.on.keep("/a directory", "x")).ok(), false);
  check(run(r.in, r.on.remove("/a directory")).ok(), false);
  check(run(r.in, r.on.remove("/a line of it.txt")).ok(), true);
  check(run(r.in, r.on.remove("/a line of it.txt")).ok(), true);
  check(run(r.in, r.on.free_bytes()).ok(), true);
  check(run(r.in, r.on.list("/")).ok(), true);
  check(run(r.in, r.on.repair()).ok(), true);
  CHECK_EQ(calls, 16u);
  CHECK_EQ(loaded(one, path), "22");
}
