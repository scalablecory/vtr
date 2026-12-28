// any_drive: which of the two file systems each call goes to, on every arrangement of a disk; what
// a drive that is held open does when the next disk is of the other kind; which kind a new volume
// is. What the calls do on one volume is tested in `drive`.
#include "bay.hpp"

#include <algorithm>
#include <cstring>
#include <vector>
#include <vtr/testing/panics.hpp>

using namespace any_drive_tests;
using drive_error = vtr::drive::error;

namespace {

constexpr std::string_view ours = "/gate-7.csv";

struct rig : place {
  explicit rig(disk& one, drive::options how = {.ours = ours}) : on(in, how) { in.put(one); }
  any_drive<bay> on;
  auto append(std::string_view text) { return run(on.append(ours, text)); }
  std::string load() {
    std::array<char, 200> memory;
    const auto got = run(on.load(ours, std::span<char>(memory)));
    if (!got.ok())
      return got.text;
    return *got.value ? std::string(**got.value) : "(none)";
  }
  // One card more that changed() tells.
  void told() {
    outcome_of<bool> out;
    REQUIRE(start_detached(watch(on.changed({}), out)));
    go(600);
    REQUIRE(out.ok());
    CHECK(*out.value);
  }
};

// The volume with a write that was broken off: marked as in use.
template <class Drive>
disk broken_off(disk one) {
  place shop;
  shop.in.put(one);
  Drive on(shop.in);
  REQUIRE(shop.run(on.open()).ok());
  REQUIRE(shop.run(on.append("/film", "a part")).ok());
  on.forget();
  return one;
}

} // namespace

TEST_CASE("every call works on a FAT card and on an exFAT card, and says the same") {
  for (const bool is_exfat : {false, true}) {
    for (const bool open : {false, true}) {
      disk one = is_exfat ? exfat_disk() : fat_disk();
      rig r(one);
      if (open)
        REQUIRE(r.run(r.on.open()).ok());
      CHECK(r.append("one\n").ok());
      CHECK(r.append("two\n").ok());
      CHECK(r.load() == "one\ntwo\n");
      CHECK(r.run(r.on.keep("/set", "volume 7")).ok());
      std::array<char, 3> memory;
      const auto part = r.run(r.on.read("/set", 6, std::span<char>(memory)));
      REQUIRE(part.ok() && *part.value);
      CHECK(**part.value == " 7");
      std::array<std::byte, 20> bytes;
      const auto all = r.run(r.on.load("/set", std::span<std::byte>(bytes)));
      REQUIRE(all.ok() && *all.value);
      CHECK_EQ((*all.value)->size(), std::size_t{8});
      const auto some = r.run(r.on.read("/set", 0, std::span<std::byte>(bytes).first(4)));
      REQUIRE(some.ok() && *some.value);
      CHECK_EQ((*some.value)->size(), std::size_t{4});
      CHECK(r.run(r.on.make_directory("/logs/may")).ok());
      auto files = r.run(r.on.list("/"));
      REQUIRE(files.ok());
      std::vector<std::string> names;
      for (const drive::entry& file : *files.value)
        names.emplace_back(file.name);
      std::ranges::sort(names);
      CHECK(names == std::vector<std::string>{"gate-7.csv", "logs", "set"});
      CHECK(!r.run(r.on.list("/", {.at_most = 1})).value->is_whole());
      CHECK(r.run(r.on.holds("/set")).value == true);
      CHECK(r.run(r.on.remove("/set")).value == true);
      CHECK(r.run(r.on.remove("/set")).value == false);
      CHECK(r.run(r.on.holds("/set")).value == false);
      const auto free = r.run(r.on.free_bytes());
      REQUIRE(free.ok());
      CHECK(*free.value > 1'000'000);
      CHECK_EQ(r.on.is_open(), open);
      CHECK(r.run(r.on.close()).ok());
      CHECK(!r.on.is_open());
      CHECK((is_exfat ? on_exfat(one, ours) : on_fat(one, ours)) == "one\ntwo\n");
    }
  }
}

TEST_CASE("a volume in a partition is found as one on the whole disk is") {
  const disk fat = fat_disk(), exfat = exfat_disk();
  for (const bool is_exfat : {false, true}) {
    disk one = divided(std::array{is_exfat ? part{exfat_type, &exfat} : part{fat_type, &fat}});
    rig r(one);
    CHECK(r.append("a\n").ok());
    CHECK((is_exfat ? on_exfat(one, ours) : on_fat(one, ours)) == "a\n");
  }
}

TEST_CASE("of a FAT and an exFAT partition the one with the program's file is taken") {
  for (const bool exfat_has : {false, true}) {
    for (const bool fat_has : {false, true}) {
      const disk fat = fat_disk(fat_has ? ours : "/other.txt");
      const disk exfat = exfat_disk(exfat_has ? ours : "/other.txt");
      disk one = divided(std::array{part{fat_type, &fat}, part{exfat_type, &exfat}});
      const disk before = one;
      rig r(one);
      const auto wrote = r.append("new\n");
      const auto there = r.run(r.on.holds(ours));
      REQUIRE(there.ok());
      CHECK(*there.value == (exfat_has || fat_has));
      if (exfat_has == fat_has) {
        CHECK(wrote.is(drive_error::which_partition));
        CHECK(wrote.kind == thrown::invalid_argument);
        CHECK(r.run(r.on.erase_and_format()).is(drive_error::which_partition));
        CHECK(one == before);
        continue;
      }
      CHECK(wrote.ok());
      CHECK(on_fat(one, ours) == (fat_has ? "old\nnew\n" : "(none)"));
      CHECK(on_exfat(one, ours) == (exfat_has ? "old\nnew\n" : "(none)"));
    }
  }
}

TEST_CASE("without a name for its file a drive takes neither of a FAT and an exFAT partition") {
  const disk fat = fat_disk(), exfat = exfat_disk();
  disk one = divided(std::array{part{fat_type, &fat}, part{exfat_type, &exfat}});
  rig r(one, {});
  CHECK(r.append("x").is(drive_error::which_partition));
  CHECK_EQ(r.in.reads, 3u); // the table and two first blocks: neither is mounted
}

TEST_CASE("two volumes of one kind are refused, beside one of the other kind too") {
  const disk fat = fat_disk(ours), exfat = exfat_disk(ours);
  for (const bool is_exfat : {false, true}) {
    const part twice = is_exfat ? part{exfat_type, &exfat} : part{fat_type, &fat};
    disk one = divided(std::array{twice, twice});
    const disk before = one;
    rig r(one);
    CHECK(r.append("x").is(drive_error::which_partition));
    CHECK(r.run(r.on.erase_and_format()).is(drive_error::which_partition));
    CHECK(one == before);
  }
}

TEST_CASE("a disk with neither says what is on it, and stays as it is") {
  disk blank{.blocks = 4096}, films{.blocks = 4096};
  films.written[0].fill(std::byte{0x41});
  disk others = divided(std::array{part{0x83, nullptr}});
  struct {
    disk* one;
    drive_error said;
  } const cases[] = {{&blank, drive_error::nothing_known},
                     {&films, drive_error::other_contents},
                     {&others, drive_error::other_partitions}};
  for (const auto& [one, said] : cases) {
    const disk before = *one;
    rig r(*one);
    CHECK(r.append("x").is(said));
    CHECK(r.run(r.on.open()).is(said));
    CHECK(!r.on.is_open());
    CHECK(r.run(r.on.holds(ours)).value == false);
    CHECK(*one == before);
  }
}

TEST_CASE("without a disk a call says no_medium, and a device's failure passes through") {
  disk one = exfat_disk(ours);
  rig r(one);
  r.in.pull();
  CHECK(r.append("x").is(drive_error::no_medium));
  CHECK(r.run(r.on.holds(ours)).is(drive_error::no_medium));
  r.in.put(one);
  CHECK(r.append("x\n").ok());
  // At each request of the call, those that look at the disk among them. One that fails while the
  // table is read is made again, and one that fails after the bytes are safe is not said.
  unsigned said = 0;
  for (unsigned at = 1; at < 40; ++at) {
    r.in.fail_at = at;
    const auto wrote = r.append("y\n");
    r.in.fail_at = 0;
    said += !wrote.ok();
    if (!wrote.ok())
      CHECK(wrote.kind == thrown::io_failure);
    CHECK(!r.on.is_open());
    CHECK(r.append("z\n").ok());
  }
  CHECK(said != 0);
  CHECK(on_exfat(one, ours).starts_with("old\nx\n"));
}

TEST_CASE("the next card may be of the other kind, between two calls and on a held drive") {
  for (const bool begins_exfat : {false, true}) {
    for (const bool open : {false, true}) {
      disk fat = fat_disk(ours), exfat = exfat_disk(ours);
      disk &first = begins_exfat ? exfat : fat, &second = begins_exfat ? fat : exfat;
      rig r(first);
      r.told();
      if (open)
        REQUIRE(r.run(r.on.open()).ok());
      CHECK(r.append("a\n").ok());
      const disk left = first;
      r.in.put(second);
      r.told();
      CHECK(r.append("b\n").ok()); // no failure in between
      CHECK_EQ(r.on.is_open(), open);
      CHECK(r.load() == "old\nb\n");
      CHECK(first == left);
      r.in.put(first);
      r.told();
      CHECK(r.load() == "old\na\n");
      CHECK_EQ(r.on.is_open(), open);
    }
  }
}

TEST_CASE("a held drive that nobody told of the next card takes it with the next call") {
  disk fat = fat_disk(ours), exfat = exfat_disk(ours);
  rig r(fat);
  REQUIRE(r.run(r.on.open()).ok());
  r.in.put(exfat);
  CHECK(r.append("b\n").ok());
  CHECK(r.on.is_open());
  CHECK(on_exfat(exfat, ours) == "old\nb\n");
  CHECK(on_fat(fat, ours) == "old\n");
}

TEST_CASE("a held drive that only reads stays one on the next card") {
  disk fat = fat_disk(ours), exfat = exfat_disk(ours);
  rig r(fat);
  r.told();
  REQUIRE(r.run(r.on.open({.read_only = true})).ok());
  r.in.put(exfat);
  r.told();
  const disk before = exfat;
  CHECK(r.load() == "old\n");
  CHECK(r.append("x").is(vtr::exfat::error::read_only));
  CHECK(exfat == before);
  CHECK(r.run(r.on.open()).ok());
  CHECK(r.append("x").ok());
}

TEST_CASE("a held drive that only reads does not repair, on the next card either") {
  for (const bool next_is_exfat : {false, true}) {
    disk first = fat_disk(ours);
    disk next = next_is_exfat ? broken_off<vtr::exfat::drive<bay>>(exfat_disk(ours))
                              : broken_off<vtr::fat::drive<bay>>(fat_disk(ours));
    const disk before = next;
    rig r(first);
    r.told();
    REQUIRE(r.run(r.on.open({.read_only = true})).ok());
    CHECK(r.run(r.on.repair()).is(vtr::fat::error::read_only));
    r.in.put(next);
    r.told();
    CHECK(r.run(r.on.repair()).is(vtr::fat::error::read_only));
    CHECK(next == before);
    CHECK(r.run(r.on.close()).ok());
    CHECK(r.run(r.on.repair()).ok());
    CHECK(next != before);
  }
}

TEST_CASE("a held drive whose look at the next card fails is closed, and each call goes on") {
  disk fat = fat_disk(ours), exfat = exfat_disk(ours);
  unsigned failed = 0;
  for (unsigned at = 2;; ++at) { // the first request on another card always finds that it is new
    rig r(fat);
    r.told();
    REQUIRE(r.run(r.on.open()).ok());
    r.in.put(exfat);
    r.told();
    r.in.fail_at = at;
    const std::string got = r.load();
    if (r.in.fail_at != 0)
      break;
    CHECK(got == "old\n" || !r.on.is_open());
    failed += got != "old\n";
    CHECK(r.load() == "old\n"); // whether it is open or not
  }
  CHECK(failed != 0);
}

TEST_CASE("after the next card was told, close(), repair(), holds() and a new volume are for it") {
  enum class next { close, repair, holds, format };
  for (const next what : {next::close, next::repair, next::holds, next::format}) {
    for (const bool begins_exfat : {false, true}) {
      disk fat = fat_disk(ours), exfat = exfat_disk(ours);
      disk &first = begins_exfat ? exfat : fat, &second = begins_exfat ? fat : exfat;
      rig r(first);
      r.told();
      REQUIRE(r.run(r.on.open()).ok());
      const disk left = first, before = second;
      r.in.put(second);
      r.told();
      switch (what) {
      case next::close:
        CHECK(r.run(r.on.close()).ok());
        CHECK(!r.on.is_open());
        CHECK(second == before);
        break;
      case next::repair:
        CHECK(r.run(r.on.repair()).ok());
        CHECK(r.on.is_open());
        CHECK(r.load() == "old\n");
        break;
      case next::holds:
        CHECK(r.run(r.on.holds(ours)).value == true);
        break;
      case next::format:
        CHECK(r.run(r.on.erase_and_format()).ok());
        CHECK(r.on.is_open());
        CHECK(r.load() == "");
        CHECK(r.run(r.on.close()).ok());
        CHECK((begins_exfat ? on_fat(second, ours) : on_exfat(second, ours)) == "");
        break;
      }
      CHECK(first == left);
    }
  }
}

TEST_CASE("a stranger's card with a write broken off asks for a person, who repairs it") {
  for (const bool is_exfat : {false, true}) {
    disk one = is_exfat ? broken_off<vtr::exfat::drive<bay>>(exfat_disk())
                        : broken_off<vtr::fat::drive<bay>>(fat_disk());
    const disk before = one;
    rig r(one);
    CHECK(r.append("x").is(drive_error::needs_repair));
    CHECK(one == before);
    CHECK(!r.on.last_repair());
    CHECK(r.run(r.on.repair()).ok());
    CHECK(!r.on.is_open());
    CHECK(r.on.last_repair().has_value());
    CHECK(!r.on.last_repair()); // once
    CHECK(r.append("x").ok());
  }
}

TEST_CASE("a card with the program's file is repaired without a question, and the repair told") {
  for (const bool is_exfat : {false, true}) {
    disk one = is_exfat ? broken_off<vtr::exfat::drive<bay>>(exfat_disk(ours))
                        : broken_off<vtr::fat::drive<bay>>(fat_disk(ours));
    rig r(one);
    CHECK(r.append("x\n").ok());
    CHECK(r.on.last_repair().has_value());
    CHECK(r.load() == "old\nx\n");
  }
}

// The copy says which of the two the card has: FAT32's block 6, or exFAT's block 12, which a FAT32
// that was made later can have left as it was.
TEST_CASE("a card without its first block is read, and mended by the name of that call") {
  constexpr std::uint64_t size = std::uint64_t{1} << 22; // 2 GB, so FAT32
  const auto card_with = [](auto make) {
    disk one{.blocks = size};
    place shop;
    shop.in.put(one);
    decltype(make(shop.in)) on = make(shop.in);
    REQUIRE(shop.run(on.erase_and_format()).ok());
    REQUIRE(shop.run(on.append("/film", "a part")).ok());
    return one;
  };
  const disk of_fat = card_with([](bay& in) { return vtr::fat::drive<bay>(in); });
  const disk of_exfat = card_with([](bay& in) { return vtr::exfat::drive<bay>(in); });
  disk of_both = of_exfat;
  of_both.put(of_fat, 0);
  of_both.written[12] = of_exfat.written.at(12); // our own format empties it, and others do not
  for (const disk& made : {of_fat, of_exfat, of_both}) {
    disk one = made;
    rig r(one);
    r.in.lost = 0;
    CHECK(r.run(r.on.holds("/film")).is(drive_error::first_block_lost));
    CHECK(r.on.reads_copy());
    CHECK(r.append("x").is(drive_error::first_block_lost));
    CHECK(r.run(r.on.repair()).is(drive_error::first_block_lost));
    REQUIRE(r.run(r.on.open_from_copies()).ok());
    CHECK(r.run(r.on.holds("/film")).value == true);
    CHECK(!r.append("x").ok());
    REQUIRE(r.run(r.on.close()).ok());
    CHECK(one == made);
    REQUIRE(r.run(r.on.repair_from_copies()).ok());
    CHECK(r.append("x").ok());
    CHECK(!r.on.reads_copy());
    CHECK(r.run(r.on.holds("/film")).value == true);
  }
}

// The root directory's sector of one volume is lost, so nobody can say whether it has the program's
// file. Who saves files gets the volume that has it, or the damaged one, and no other call guesses.
TEST_CASE("beside a volume that has lost its directory the files are still read") {
  constexpr std::string_view theirs = "/theirs";
  const std::uint64_t fat_root = [] {
    disk one = fat_disk(ours);
    for (const auto& [at, bytes] : one.written)
      for (std::size_t entry = 0; entry < disk::block_size; entry += 32)
        if (std::memcmp(&bytes[entry], "GATE-7", 6) == 0)
          return at;
    return std::uint64_t{0};
  }();
  const std::uint64_t exfat_root = [] {
    disk one = exfat_disk(ours);
    for (const auto& [at, bytes] : one.written)
      for (std::size_t entry = 0; entry < disk::block_size; entry += 32)
        if (bytes[entry] == std::byte{0x85})
          return at;
    return std::uint64_t{0};
  }();
  REQUIRE(fat_root != 0 && exfat_root != 0);
  for (const bool fat_is_lost : {false, true})
    for (const bool other_has : {false, true}) {
      const disk fat = fat_disk(fat_is_lost || other_has ? ours : theirs);
      const disk exfat = exfat_disk(!fat_is_lost || other_has ? ours : theirs);
      disk one = divided(std::array{part{fat_type, &fat}, part{exfat_type, &exfat}});
      const disk before = one;
      rig r(one);
      r.in.lost = fat_is_lost ? 2048 + fat_root : 2048 + 4096 + exfat_root;
      CHECK(!r.append("x").ok());
      CHECK(!r.run(r.on.repair_from_copies()).ok());
      for (int time = 0; time < 2; ++time) { // on a drive that is open so, too
        const auto opened = r.run(r.on.open_from_copies());
        REQUIRE(opened.ok());
        CHECK_EQ(opened.value->other_may_have_ours, other_has);
      }
      if (other_has)
        CHECK(r.load() == "old\n");
      else // it is said, and not that there is none
        CHECK(!r.run(r.on.holds(ours)).ok());
      CHECK(one == before);
      CHECK_EQ(r.in.writes, 0u);
    }
}

// The disk goes at any request of the choice: that is what the person is told, and nothing of a
// partition that they should name.
TEST_CASE("a disk that is pulled while open_from_copies() chooses is said to be gone") {
  const disk fat = fat_disk("/theirs"), exfat = exfat_disk(ours);
  disk one = divided(std::array{part{fat_type, &fat}, part{exfat_type, &exfat}});
  unsigned pulled = 0;
  for (unsigned at = 1;; ++at) {
    rig r(one);
    r.in.pull_at = at;
    const auto opened = r.run(r.on.open_from_copies());
    if (r.in.pull_at != 0)
      break;
    ++pulled;
    CHECK(opened.is(drive_error::no_medium));
    CHECK(!r.on.is_open());
  }
  CHECK(pulled > 10);
}

TEST_CASE("of two whole volumes open_from_copies() takes the one with the program's file") {
  for (const bool exfat_has : {false, true})
    for (const bool fat_has : {false, true}) {
      const disk fat = fat_disk(fat_has ? ours : "/other.txt");
      const disk exfat = exfat_disk(exfat_has ? ours : "/other.txt");
      disk one = divided(std::array{part{fat_type, &fat}, part{exfat_type, &exfat}});
      rig r(one);
      const auto opened = r.run(r.on.open_from_copies());
      if (exfat_has == fat_has) {
        CHECK(opened.is(drive_error::which_partition));
        CHECK(!r.on.is_open());
      } else {
        REQUIRE(opened.ok());
        CHECK(!opened.value->other_may_have_ours);
        CHECK(r.load() == "old\n");
      }
    }
}

// Each repair reads both tables once. To be sure of the second one takes more, which can be minutes
// on a slow card: a program that is switched on does not begin that, and a person's repair() does.
TEST_CASE("a call does not prove the table of a large card by itself, and repair() does") {
  disk one{.blocks = std::uint64_t{1} << 24}; // 8 GB: two million clusters of 4 KB
  {
    place shop;
    shop.in.put(one);
    vtr::fat::drive<bay> on(shop.in);
    REQUIRE(shop.run(on.erase_and_format()).ok());
    REQUIRE(shop.run(on.append(ours, "old\n")).ok());
  }
  one = broken_off<vtr::fat::drive<bay>>(one);
  const disk before = one;
  const auto& boot = one.written.at(0);
  rig r(one);
  r.in.lost = std::to_integer<unsigned>(boot[14]) + 256 * std::to_integer<unsigned>(boot[15]);
  const auto refused = r.append("x\n");
  CHECK(refused.is(drive_error::file_table_lost));
  CHECK(refused.text.contains("repair()"));
  const unsigned refusing = r.in.reads;
  CHECK(refusing < 2 * 16'384 + 100); // the blocks of both tables, one at a time in this bay
  CHECK(one == before);
  REQUIRE(r.run(r.on.repair()).ok());
  CHECK(r.in.reads - refusing > 3 * 2 * 16'384);
  CHECK(r.append("x\n").ok());
  CHECK(r.load() == "old\nx\n");
}

TEST_CASE("a new volume is of the old one's kind, and on an empty disk of the kind for its size") {
  constexpr std::uint64_t gib = 1u << 21; // blocks
  disk large_fat = fat_disk("/x");
  large_fat.blocks = 33 * gib;
  struct {
    disk one;
    bool gets_exfat;
  } cases[] = {{fat_disk("/x"), false},
               {exfat_disk("/x"), true},
               {{.blocks = 4096}, false},
               {{.blocks = 32 * gib}, false},
               {{.blocks = 32 * gib + 1}, true},
               {{.blocks = 128 * gib}, true},
               {large_fat, false}};
  for (auto& [one, gets_exfat] : cases) {
    rig r(one);
    REQUIRE(r.run(r.on.erase_and_format({.label = "GATE"})).ok());
    CHECK(!r.on.is_open());
    CHECK((gets_exfat ? on_exfat(one, ours) : on_fat(one, ours)) == ""); // its file is there
    CHECK((gets_exfat ? on_exfat(one, "/x") : on_fat(one, "/x")) == "(none)");
    CHECK(r.append("a\n").ok());
  }
}

TEST_CASE("a large disk whose table is damaged gets exFAT, and a small one FAT") {
  constexpr std::uint64_t gib = 1u << 21; // blocks
  for (const std::uint64_t size : {8, 32, 33, 128}) {
    disk one{.blocks = size * gib};
    // The entry that stands before a GPT, and no GPT behind it.
    const std::array<partition::mbr_entry, 1> entry{
        {{.type = 0xee, .first = 1, .count = 0xffffffff}}};
    REQUIRE(partition::build_mbr(std::span(one.written[0]), entry, 1));
    rig r(one);
    CHECK(r.append("x").kind == thrown::malformed_data);
    CHECK(r.run(r.on.erase_and_format()).kind == thrown::malformed_data);
    REQUIRE(r.run(r.on.erase_whole_disk()).ok());
    CHECK((size > 32 ? on_exfat(one, ours) : on_fat(one, ours)) == "");
  }
}

TEST_CASE("the size of the partition decides the kind, and that of the disk when all of it goes") {
  constexpr std::uint32_t gib = 1u << 21; // blocks
  for (const std::uint32_t size : {8u, 33u}) {
    // Beside a partition of another system, and as a cut in a format leaves it: no volume in it.
    const std::array<partition::mbr_entry, 2> entries{
        {{.type = 0x83, .first = 2048, .count = 40 * gib},
         {.type = 0x07, .first = 2048 + 40 * gib, .count = size * gib}}};
    disk one{.blocks = 128 * std::uint64_t{gib}};
    REQUIRE(partition::build_mbr(std::span(one.written[0]), entries, 1));
    rig r(one);
    REQUIRE(r.run(r.on.erase_and_format()).ok());
    CHECK((size > 32 ? on_exfat(one, ours) : on_fat(one, ours)) == "");
    for (const auto& [at, bytes] : one.written)
      CHECK((at == 0 || at >= 2048 + 40 * gib));
    REQUIRE(r.run(r.on.open()).ok());
    REQUIRE(r.run(r.on.erase_whole_disk({.label = "ALL"})).ok());
    CHECK(r.on.is_open());
    REQUIRE(r.run(r.on.close()).ok());
    CHECK(on_exfat(one, ours) == "");
    CHECK(partition::volume_in(one.written.at(0)) == partition::contents::exfat); // no table
  }
}

TEST_CASE("beside a damaged partition the other one is taken only with the program's file") {
  for (const bool damaged_is_fat : {false, true})
    for (const bool other_is_fat : {false, true})
      for (const bool is_first : {false, true})
        for (const bool only_bent : {false, true}) {
          disk damaged = damaged_is_fat ? fat_disk(ours) : exfat_disk(ours);
          auto& block = damaged.written[0];
          if (!only_bent)
            damaged.written.erase(0);
          else if (damaged_is_fat) // it still looks like FAT, and has no length
            std::memset(&block[19], 0, 2), std::memset(&block[32], 0, 4);
          else
            block[10] = std::byte{'x'}; // the end of its name
          const disk theirs = other_is_fat ? fat_disk("/theirs") : exfat_disk("/theirs");
          const disk with_ours = other_is_fat ? fat_disk(ours) : exfat_disk(ours);
          const auto beside = [&](const disk& other) {
            const part first{damaged_is_fat ? fat_type : exfat_type, &damaged};
            const part second{other_is_fat ? fat_type : exfat_type, &other};
            return divided(is_first ? std::array{first, second} : std::array{second, first});
          };
          disk one = beside(theirs);
          const disk before = one;
          rig r(one);
          CHECK(r.append("x").is(drive_error::which_partition));
          CHECK(r.run(r.on.erase_and_format()).is(drive_error::which_partition));
          CHECK(one == before);
          disk known = beside(with_ours);
          rig k(known);
          CHECK(k.append("x\n").ok());
          CHECK(k.load() == "old\nx\n");
          CHECK(k.run(k.on.erase_and_format()).ok());
          CHECK(k.load() == "");
        }
}

TEST_CASE("a volume in a partition is made anew there, and the rest of the disk stays") {
  const disk exfat = exfat_disk("/x");
  disk one = divided(std::array{part{0x83, nullptr}, part{exfat_type, &exfat}});
  one.written[2048].fill(std::byte{7});
  const disk before = one;
  rig r(one);
  REQUIRE(r.run(r.on.erase_and_format()).ok());
  CHECK(one.written[0] == before.written.at(0));
  CHECK(one.written[2048] == before.written.at(2048));
  CHECK(on_exfat(one, ours) == "");
  CHECK(on_exfat(one, "/x") == "(none)");
}

TEST_CASE("the only partition is shown and erased, of the old volume's kind or by its size") {
  constexpr std::uint32_t gib = 1u << 21; // blocks
  const disk fat = fat_disk("/x"), exfat = exfat_disk("/x");
  struct {
    const disk* volume;
    std::uint8_t type;
    std::uint32_t count;
    partition::contents holds;
    bool gets_exfat;
  } const cases[] = {{&fat, 0x83, 40 * gib, partition::contents::fat, false},
                     {&exfat, 0x83, 4096, partition::contents::exfat, true},
                     {nullptr, 0x83, 32 * gib, partition::contents::something_else, false},
                     {nullptr, 0x83, 32 * gib + 1, partition::contents::something_else, true}};
  for (const auto& c : cases) {
    const std::array<partition::mbr_entry, 1> entry{
        {{.type = c.type, .first = 2048, .count = c.count}}};
    disk one{.blocks = 128 * std::uint64_t{gib}};
    REQUIRE(partition::build_mbr(std::span(one.written[0]), entry, 9));
    if (c.volume != nullptr)
      one.put(*c.volume, 2048);
    else
      one.written[2050].fill(std::byte{7}); // as ext4's first fields
    one.written[2047].fill(std::byte{1});   // the last block in front of it
    const disk before = one;
    for (const bool open : {false, true}) {
      rig r(one);
      if (open)
        REQUIRE(r.run(r.on.open()).ok()); // of what the first round has made
      const auto there = r.run(r.on.partition_to_erase());
      REQUIRE(there.ok());
      CHECK(!r.on.is_open());
      CHECK_EQ(there.value->part.first, 2048u);
      CHECK_EQ(there.value->bytes, std::uint64_t{c.count} * 512);
      if (!open) {
        CHECK(there.value->holds == c.holds);
        CHECK(one == before);
      }
      REQUIRE(r.run(r.on.erase_partition(*there.value)).ok());
      CHECK(!r.on.is_open());
      CHECK((c.gets_exfat ? on_exfat(one, ours) : on_fat(one, ours)) == "");
      for (const auto& [at, bytes] : one.written)
        if (at < 2048 || at >= std::uint64_t{2048} + c.count)
          CHECK((before.written.contains(at) && before.written.at(at) == bytes));
    }
  }
}

TEST_CASE("a partition of another disk than the one that was shown is not erased") {
  const disk fat = fat_disk("/x");
  disk one = divided(std::array{part{0x83, &fat}});
  disk other = one;
  rig r(one);
  const auto there = r.run(r.on.partition_to_erase());
  REQUIRE(there.ok());
  r.in.pull();
  r.in.put(other);
  const disk before = other;
  CHECK(r.run(r.on.erase_partition(*there.value)).is(drive_error::not_as_shown));
  CHECK(other == before);
}

TEST_CASE(
    "a format that is stopped while it looks writes nothing, and one that meets data says where") {
  disk one{.blocks = std::uint64_t{8} << 21}; // 8 GiB
  rig r(one);
  io::cancel_source stop;
  stop.request_cancel();
  const auto stopped = r.run(r.on.erase_and_format({}, {.stop = stop.token()}));
  REQUIRE(stopped.ok());
  CHECK(!*stopped.value);
  CHECK(one.written.empty());
  std::optional<drive::data_place> found;
  one.written[2 << 21].fill(std::byte{1}); // 2 GiB from the beginning
  const disk before = one;
  CHECK(r.run(r.on.erase_and_format({}, {.out_found = &found})).is(drive_error::may_hold_files));
  REQUIRE(found.has_value());
  CHECK_EQ(found->bytes, std::uint64_t{2} << 30);
  CHECK(one == before);
  one.written.clear();
  const auto done = r.run(r.on.erase_and_format({}, {.out_found = &found}));
  CHECK((done.ok() && *done.value));
}

TEST_CASE("a stop before the first write leaves a card with files, of either kind") {
  for (const disk& files : {fat_disk("/x"), exfat_disk("/x")}) {
    disk one = files;
    rig r(one);
    io::cancel_source stop;
    stop.request_cancel();
    std::optional<drive::data_place> found = drive::data_place{};
    const auto got = r.run(r.on.erase_and_format({}, {.stop = stop.token(), .out_found = &found}));
    REQUIRE(got.ok());
    CHECK(!*got.value);
    CHECK(!found);
    CHECK(one == files);
  }
}

TEST_CASE("the old volume of a disk that another system has now is not taken for the disk") {
  // md 1.2 begins 4 KiB behind the start, and leaves the first block as it was.
  for (const disk& files : {fat_disk("/x"), exfat_disk("/x")}) {
    disk one = files;
    std::memcpy(one.written[8].data(), "\xfc\x4e\x2b\xa9", 4);
    const disk before = one;
    rig r(one);
    std::optional<drive::data_place> found;
    CHECK(r.run(r.on.erase_and_format({}, {.out_found = &found})).is(drive_error::may_hold_files));
    REQUIRE(found);
    CHECK_EQ(found->bytes, 4096u);
    CHECK(one == before);
  }
}

TEST_CASE("erase_whole_disk() needs no block that can be read") {
  for (const std::uint64_t lost : {std::uint64_t{0}, std::uint64_t{1}, std::uint64_t{12}}) {
    disk one{.blocks = 32768};
    one.written[lost].fill(std::byte{0x42});
    rig r(one);
    r.in.lost = lost;
    CHECK(r.run(r.on.erase_whole_disk()).ok());
    CHECK(on_fat(one, ours) == "");
  }
}

TEST_CASE("the kind of a new volume in a named partition goes by the partition's size") {
  disk table{.blocks = 32768};
  std::vector<std::byte> bytes(table.blocks * disk::block_size);
  partition::guid id{};
  id.bytes[0] = 7;
  const partition::gpt_spec gate{.type = partition::type_guid::basic_data,
                                 .unique = id,
                                 .first = 2048,
                                 .last = 2048 + 4095,
                                 .name = "gate"};
  REQUIRE(partition::build_gpt(bytes, disk::block_size, id, {&gate, 1}));
  disk one{.blocks = 128u << 21}; // 128 GiB
  for (std::uint64_t at = 0; at < 2048; ++at)
    std::memcpy(one.written[at].data(), bytes.data() + at * disk::block_size, disk::block_size);
  rig r(one, {.ours = ours, .partition = u"gate"});
  REQUIRE(r.run(r.on.erase_and_format()).ok());
  place p;
  p.in.put(one);
  fat::drive small(p.in, {.partition = u"gate"});
  CHECK(p.run(small.holds(ours)).value == true);
}

TEST_CASE("calls of two coroutines run one after another, from the look at the disk on") {
  for (const bool is_exfat : {false, true}) {
    disk one = is_exfat ? exfat_disk() : fat_disk();
    rig r(one);
    r.in.slow = true;
    outcome_of<void> first, second;
    outcome_of<drive::listing> third;
    REQUIRE(start_detached(watch(r.on.append(ours, "a\n"), first)));
    REQUIRE(start_detached(watch(r.on.append(ours, "b\n"), second)));
    REQUIRE(start_detached(watch(r.on.list("/"), third)));
    CHECK(!first.done);
    r.go(5000);
    CHECK(first.ok());
    CHECK(second.ok());
    REQUIRE(third.ok());
    CHECK_EQ(third.value->size(), std::size_t{1});
    CHECK((is_exfat ? on_exfat(one, ours) : on_fat(one, ours)) == "a\nb\n");
  }
}

TEST_CASE("dates come from the clock, or from set_time()") {
  struct set_clock {
    std::uint64_t unix_ms() const noexcept { return 1'798'273'810'000; } // 08:30:10 UTC
  } clock;
  for (const bool is_exfat : {false, true}) {
    disk one = is_exfat ? exfat_disk() : fat_disk();
    place p;
    p.in.put(one);
    any_drive dated(p.in, clock, {.minutes_east = 60});
    REQUIRE(p.run(dated.append("/a", "x")).ok());
    any_drive by_hand(p.in);
    CHECK(!by_hand.set_time({.year = 1979}));
    CHECK(by_hand.set_time({.year = 2031, .month = 5, .day = 4, .hour = 3}));
    REQUIRE(p.run(by_hand.append("/b", "x")).ok());
    auto files = p.run(by_hand.list("/"));
    REQUIRE(files.ok() && files.value->size() == 2);
    std::ranges::sort(*files.value, {}, &drive::entry::name);
    CHECK((*files.value)[0].changed ==
          (drive::date_time{
              .year = 2026, .month = 12, .day = 26, .hour = 9, .minute = 30, .second = 10}));
    CHECK((*files.value)[1].changed ==
          (drive::date_time{.year = 2031, .month = 5, .day = 4, .hour = 3}));
  }
}

TEST_CASE("one that is destroyed while a call runs or waits, or changed(), says so") {
  disk one = fat_disk(ours);
  for (int calls = 0; calls < 4; ++calls) {
    const auto [died, text] = vtr::testing::panics_with([&] {
      place p;
      p.in.put(one);
      p.in.slow = true;
      outcome_of<void> out[2];
      outcome_of<bool> told;
      any_drive<bay> on(p.in, {.ours = ours});
      for (int i = 0; i < calls && calls < 3; ++i)
        (void)start_detached(watch(on.append(ours, "1\n"), out[i]));
      if (calls == 3) {
        (void)start_detached(watch(on.changed({}), told));
        p.go(100);
      }
    });
    CHECK_EQ(died, calls != 0);
    CHECK_EQ(text.contains("an any_drive was destroyed while a call on it runs or waits"),
             calls == 1 || calls == 2);
    CHECK_EQ(text.contains("a drive was destroyed while changed() waits"), calls == 3);
  }
}

TEST_CASE("looking which kind it is writes nothing, and costs two reads more") {
  for (const bool is_exfat : {false, true}) {
    disk one = is_exfat ? exfat_disk(ours) : fat_disk(ours);
    rig r(one);
    CHECK(r.load() == "old\n");
    CHECK_EQ(r.in.writes + r.in.flushes, 0u);
    const unsigned any_reads = r.in.reads;
    place p;
    p.in.put(one);
    std::array<char, 20> memory;
    fat::drive small(p.in);
    exfat::drive large(p.in);
    CHECK(p.run(is_exfat ? large.load(ours, std::span<char>(memory))
                         : small.load(ours, std::span<char>(memory)))
              .ok());
    CHECK_EQ(any_reads, p.in.reads + 2);
  }
}
