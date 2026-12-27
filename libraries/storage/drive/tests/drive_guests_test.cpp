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
    REQUIRE(pt::build_mbr(std::span(bytes).first(512), entries, 7));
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
      // The next card has a volume alone, and no file of the program's yet: nothing is beside it.
      card next(empty_card());
      rig before(next);
      REQUIRE(run(before.in, before.on.remove(ours)).ok());
      r.in.put(next);
      CHECK(r.append(ours, "1\n").ok());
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
    // Nor is a sound volume of Windows, whose partition has a type for files.
    auto with_ntfs = divided(0x07, is_first, "/theirs.txt");
    std::byte* const first = &with_ntfs[(is_first ? 2048 : 2048 + 4096) * 512];
    std::memcpy(first, "\xeb\x52\x90NTFS    ", 11);
    first[510] = std::byte{0x55};
    first[511] = std::byte{0xaa};
    card ntfs_beside(with_ntfs);
    CHECK(rig(ntfs_beside).append(ours, "1\n").ok());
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
  REQUIRE(pt::build_mbr(std::span(bytes).first(512), std::span(entries).first(types.size()), 7));
  return bytes;
}

TEST_CASE("erase_and_format() takes the only partition for files, and leaves all else") {
  constexpr std::uint8_t mine = kit::is_exfat ? 0x07 : 0x0c, linux = 0x83;
  for (const int way : {0, 1, 2, 3}) {
    const bool is_first = way % 2 == 1, has_gpt = way > 1;
    const std::uint8_t types[] = {is_first ? mine : linux, is_first ? linux : mine};
    auto before = with_partitions(types);
    std::fill_n(before.begin() + (2048 + (is_first ? 0 : 4096)) * 512, 4096 * 512, std::byte{0});
    if (has_gpt) {
      const pt::guid files = pt::type_guid::basic_data, other{.bytes = {0xaf, 0x3d}};
      const pt::gpt_spec parts[] = {
          {.type = is_first ? files : other, .first = 2048, .last = 2048 + 4095},
          {.type = is_first ? other : files, .first = 2048 + 4096, .last = 2048 + 2 * 4096 - 1}};
      REQUIRE(pt::build_gpt(before, 512, {.bytes = {9}}, parts));
    }
    card one(before);
    rig r(one);
    REQUIRE(run(r.in, r.on.erase_and_format()).ok());
    const auto after = one.bytes();
    const auto from = (2048 + (is_first ? 0 : 4096)) * 512, to = from + 4096 * 512;
    CHECK(std::equal(before.begin(), before.begin() + from, after.begin()));
    CHECK(std::equal(before.begin() + to, before.end(), after.begin() + to));
    CHECK(r.append(ours, "one\n").ok());
    CHECK_EQ(loaded(one, ours, {.ours = ours}), "one\n");
    // And cut off, in one of the first writes of the next one.
    card again(one.bytes());
    {
      rig s(again);
      again.dev.cut_power_after_writes(3, {.seed = 1});
      CHECK(!run(s.in, s.on.erase_and_format()).ok());
      again.dev.power_on();
    }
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

using disk_bytes = std::vector<std::byte>;
constexpr std::size_t disk_blocks = 40000;

void put_at(disk_bytes& disk, std::size_t lba, const disk_bytes& block) {
  std::copy_n(block.begin(), 512, disk.begin() + static_cast<std::ptrdiff_t>(lba * 512));
}
// The first block of a volume without the mark at its end, or a table.
void lose_mark(disk_bytes& disk) { disk[510] = disk[511] = std::byte{0}; }
void put_table(disk_bytes& disk, std::uint8_t type) {
  const pt::mbr_entry entry{.type = type, .first = 2048, .count = 4096};
  REQUIRE(pt::build_mbr(std::span(disk).first(512), std::span(&entry, type != 0), 7));
}

TEST_CASE("erase_and_format() takes a disk without a table only when nothing speaks against it") {
  const disk_bytes volume = empty_card();
  disk_bytes ntfs(512);
  std::memcpy(ntfs.data(), "\xeb\x52\x90NTFS    ", 11);
  ntfs[510] = std::byte{0x55};
  ntfs[511] = std::byte{0xaa};
  const disk_bytes* const both[] = {&volume, &ntfs};
  struct trial {
    std::string what;
    disk_bytes disk;
    std::optional<drive_error> want; // none: it is erased
  };
  std::vector<trial> trials;
  const auto add = [&](std::string what, std::optional<drive_error> want, auto change) {
    disk_bytes disk(disk_blocks * 512);
    change(disk);
    trials.push_back({std::move(what), std::move(disk), want});
  };
  constexpr auto files = drive_error::may_hold_files;
  add("blank", {}, [](disk_bytes&) {});
  add("erased flash", {}, [](disk_bytes& d) { std::ranges::fill(d, std::byte{0xff}); });
  add("bytes behind a blank block", files,
      [](disk_bytes& d) { std::fill(d.begin() + 512, d.end(), std::byte{0x5a}); });
  add("a program and no partition", {}, [](disk_bytes& d) {
    put_table(d, 0);
    d[0] = std::byte{0xfa};
  });
  add("a program without the mark", files, [](disk_bytes& d) { d[0] = std::byte{0xfa}; });
  add("a table without the mark", files, [](disk_bytes& d) {
    put_table(d, 0x83);
    lose_mark(d);
  });
  add("an empty partition of the kind that has others in it", drive_error::other_partitions,
      [](disk_bytes& d) {
        disk_bytes none(512);
        put_table(none, 0);
        put_table(d, 0x05);
        put_at(d, 2048, none);
      });
  for (const std::size_t at : {63, 256, 2048, 8192, 16384, 32768})
    for (const disk_bytes* block : both) {
      const std::string place = " at " + std::to_string(at);
      add("a volume" + place, files, [&](disk_bytes& d) { put_at(d, at, *block); });
      add("a volume behind an empty table" + place, files, [&](disk_bytes& d) {
        put_table(d, 0);
        put_at(d, at, *block);
      });
    }
  // A volume begins in block 0: what is behind it is old. With nothing but its first block, that
  // block is the old one.
  for (const bool cut : {false, true}) {
    add("a volume on the whole disk", {}, [&](disk_bytes& d) {
      std::ranges::copy(volume, d.begin());
      put_at(d, 8192, volume);
      if (cut)
        lose_mark(d);
    });
    for (const disk_bytes* block : both)
      add("the first block of a volume", files, [&](disk_bytes& d) {
        put_at(d, 0, *block);
        put_at(d, 2048, volume);
        if (cut)
          lose_mark(d);
      });
  }
  for (const auto& [what, disk, want] : trials) {
    card one(disk);
    rig r(one);
    const auto got = run(r.in, r.on.erase_and_format());
    if (got.ok() != !want || (want && !got.is(*want)))
      std::printf("  %s: %s\n", what.c_str(), got.ok() ? "erased" : got.text.c_str());
    CHECK_EQ(got.ok(), !want);
    if (!want) {
      CHECK_EQ(loaded(one, ours), "");
      continue;
    }
    CHECK(got.is(*want));
    CHECK_EQ(r.in.changes(), 0u);
    CHECK(one.bytes() == disk);
    CHECK(run(r.in, r.on.erase_whole_disk()).ok());
    CHECK_EQ(loaded(one, ours), "");
  }
}

TEST_CASE("a format of a whole disk that a power cut broke off is done again without a question") {
  const disk_bytes volume = empty_card();
  const pt::guid name{.bytes = {9}};
  for (int start = 0; start < 6; ++start) {
    disk_bytes disk(disk_blocks * 512);
    if (start == 1) { // a program, and no partition
      put_table(disk, 0);
      disk[0] = std::byte{0xfa};
    } else if (start == 2) {
      REQUIRE(pt::build_gpt(disk, 512, name, {}));
    } else if (start == 3) { // on the whole disk, over an old partition
      std::ranges::copy(volume, disk.begin());
      put_at(disk, 8192, volume);
    } else if (start == 4) { // for erase_whole_disk()
      put_table(disk, 0x83);
      put_at(disk, 8192, volume);
    } else if (start == 5) {
      const pt::gpt_spec part{.type = pt::type_guid::efi_system, .first = 2048, .last = 6000};
      REQUIRE(pt::build_gpt(disk, 512, name, {&part, 1}));
    }
    unsigned again = 0, untouched = 0;
    for (unsigned at = 1;; ++at) {
      REQUIRE(at < 200); // else it never comes to its end
      card one(disk);
      {
        rig r(one);
        one.dev.cut_power_after_writes(at, {.seed = at, .torn_blocks = false});
        const auto first =
            start < 4 ? run(r.in, r.on.erase_and_format()) : run(r.in, r.on.erase_whole_disk());
        const bool done = first.ok() && one.dev.powered();
        one.dev.power_on();
        if (done)
          break;
      }
      // The mark that a format leaves first is beside the table, whose entries end at byte 510.
      const bool begun =
          !std::equal(disk.begin() + 446, disk.begin() + 512, one.media.begin() + 446);
      rig r(one);
      const auto next = run(r.in, r.on.erase_and_format());
      // With partitions it is refused until the table is gone.
      CHECK_EQ(next.ok(), start < 4 || begun);
      if (!next.ok()) {
        ++untouched;
        CHECK(next.is(drive_error::other_partitions));
        continue;
      }
      ++again;
      CHECK_EQ(loaded(one, ours), "");
      bare_volume v(one);
      REQUIRE(v.mount(true));
      CHECK_EQ(v.faults(), 0u);
    }
    CHECK(again > 5);
    CHECK(untouched <= 2);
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
