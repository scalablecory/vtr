// drive: what a second copy must never do. The first block of a card cannot be read, and the copy
// of it speaks for a volume that was there before the disk became another system's; or a read
// fails because another card is in the place now. Nobody may lose a file to that, or be given
// another system's bytes as theirs.
#include "worn_kit.hpp"

#include <vector>

using namespace drive_tests;

namespace {

// What another system writes from block `at` on: 1024 bytes that it leaves alone and then an ext4's
// superblock, or the mark of another one. It leaves the old volume's copy where it was.
struct newcomer {
  const char* what;
  std::size_t at;     // of its partition, or 0 for the whole disk
  std::size_t offset; // of its mark, in bytes
  std::string_view mark;
};
constexpr std::string_view ext{"\x53\xef", 2};
constexpr newcomer newcomers[] = {
    {"ext4 on the whole disk", 0, 1080, ext},
    {"ext4 in an old PC's first partition", 63, 1080, ext},
    {"ext4 at 1056", 1056, 1080, ext},
    {"ext4 in a first partition", 2048, 1080, ext},
    {"ext4 behind 4 MiB", 8192, 1080, ext},
    {"ext4 behind 16 MiB", 32768, 1080, ext},
    {"btrfs", 2048, 65536 + 64, {"_BHRfS_M", 8}},
    {"xfs", 2048, 0, {"XFSB", 4}},
    {"swap space", 2048, 4086, {"SWAPSPACE2", 10}},
    {"LVM", 2048, 512, {"LABELONE", 8}},
    {"NTFS", 2048, 0, {}},
    // Where a volume begins it is seen anywhere in the first 16 MiB.
    {"NTFS on a small card from the factory", 249, 0, {}},
    {"NTFS at the last such block", 32767, 0, {}},
    {"xfs behind 3 MiB", 6144, 0, {"XFSB", 4}},
};

std::vector<std::byte> taken_over(const newcomer& by, std::vector<std::byte> bytes) {
  const std::span<std::byte> room = std::span(bytes).subspan(by.at * 512);
  if (by.mark.empty())
    boot_sector(room, 0, "NTFS    ");
  else
    write_text(room, by.offset, by.mark);
  if (by.mark == ext) {
    store_le32(room.data() + 1024 + 24, 2); // blocks of 4 KiB
    store_le32(room.data() + 1024 + 76, 1); // the version
  }
  if (by.at != 0) {
    const pt::mbr_entry entry[] = {{.type = 0x83,
                                    .first = static_cast<std::uint32_t>(by.at),
                                    .count = static_cast<std::uint32_t>(blocks - by.at)}};
    REQUIRE(pt::build_mbr(std::span(bytes).first(512), entry, 7));
  }
  return bytes;
}

} // namespace

TEST_CASE("an old copy does not speak for a disk that is another system's now") {
  const std::vector<std::byte> sound = made();
  for (const newcomer& by : newcomers) {
    worn disk(taken_over(by, sound));
    disk.lose(0);
    const auto before = disk.one.bytes();
    user<slot> r(disk.one);
    CHECK(r.append(ours, "2\n").is(drive_error::first_block_lost));
    CHECK(run(r.in, r.on.holds(ours)).is(drive_error::first_block_lost));
    CHECK(run(r.in, r.on.repair()).is(drive_error::first_block_lost));
    CHECK(run(r.in, r.on.repair_from_copies()).is(drive_error::copy_unproven));
    CHECK(!r.on.is_open());
    CHECK_EQ(r.in.changes(), 0u);
    CHECK(disk.one.bytes() == before);
  }
}

TEST_CASE("a repair by copies looks past lost blocks for a volume, and not past 64 KiB of them") {
  const std::vector<std::byte> sound = made();
  constexpr std::size_t at = 20'000; // free blocks of the old volume
  const auto repaired = [](const std::vector<std::byte>& bytes, std::size_t from,
                           std::size_t count) {
    worn disk(bytes);
    disk.lose(0);
    for (std::size_t lba = from; lba < from + count; ++lba)
      disk.lose(lba);
    slot in;
    in.put(disk.one);
    test_drive on(in);
    const auto done = run(in, on.repair_from_copies());
    CHECK_EQ(in.writes != 0, done.ok());
    CHECK(done.ok() || done.is(drive_error::copy_unproven));
    return done.ok();
  };
  CHECK(repaired(sound, at, 1));
  CHECK(repaired(sound, at, 200));  // no piece of 64 KiB whole
  CHECK(!repaired(sound, at, 400)); // one is, and nobody knows what is there
  const auto other = taken_over({"NTFS", at + 1, 0, {}}, sound);
  CHECK(!repaired(other, at, 1));
}

// Something on the disk may be another's, and nothing shows whose it is. The program's own file is
// there, but it was there before the other one came, too. Only the person knows.
TEST_CASE("with a doubt whose the disk is it is written to only by that name") {
  const std::vector<std::byte> sound = made();
  for (const std::size_t lost : {std::size_t{0}, std::size_t{1}, std::size_t{2048}}) {
    std::vector<std::byte> bytes = sound;
    if (lost == 0) // the second header of a table that the disk had
      write_text(bytes, (blocks - 1) * 512, "EFI PART");
    worn disk(std::move(bytes));
    disk.lose(0);
    disk.lose(lost);
    user<slot> r(disk.one);
    CHECK(run(r.in, r.on.holds(ours)).is(drive_error::first_block_lost));
    CHECK(r.append(ours, "2\n").is(drive_error::first_block_lost));
    CHECK(run(r.in, r.on.repair()).is(drive_error::first_block_lost));
    CHECK_EQ(r.in.changes(), 0u);
    REQUIRE(run(r.in, r.on.repair_from_copies()).ok());
    CHECK(r.load(large) == long_text());
  }
}

// What a refusal tells a person to do is done, and then the file is there.
TEST_CASE("the call that a refusal names gives the file") {
  const auto says = [](const auto& refused, std::string_view call) {
    return !refused.ok() && refused.text.contains(call);
  };
  for (const bool mends : {false, true}) {
    worn disk(made());
    disk.lose(0);
    user<slot> r(disk.one);
    for (const auto& refused : {run(r.in, r.on.open()), r.append(ours, "2\n")}) {
      CHECK(refused.is(drive_error::first_block_lost));
      CHECK(says(refused, "open_from_copies()"));
      CHECK(says(refused, "repair_from_copies()"));
    }
    REQUIRE(run(r.in, mends ? r.on.repair_from_copies() : r.on.open_from_copies()).ok());
    CHECK(r.load(large) == long_text());
    CHECK_EQ(r.append(ours, "2\n").ok(), mends);
  }
#if !defined(DRIVE_TESTS_EXFAT) // which has one table
  card blank(made());
  bare_volume v(blank);
  REQUIRE(v.mount(true));
  const std::size_t first = v.vol.geometry().reserved, both = v.vol.geometry().fat_sectors;
  for (const bool is_old : {false, true}) {
    std::vector<std::byte> bytes = made();
    if (is_old) // the large file ends sooner by it
      store_le32(bytes.data() + (first + both + 1) * 512 + 4 * 50, 0x0fffffff);
    worn disk(bytes);
    disk.lose(first + 1);
    user<slot> r(disk.one);
    CHECK(r.load(large).contains("repair()"));
    const auto repaired = run(r.in, r.on.repair());
    CHECK_EQ(repaired.ok(), !is_old);
    if (is_old) {
      CHECK(repaired.is(drive_error::copy_unproven));
      CHECK(says(repaired, "open_from_copies()"));
      CHECK(disk.one.bytes() == bytes);
      REQUIRE(run(r.in, r.on.open()).ok()); // that changes the card's mark, and no answer
      CHECK(run(r.in, r.on.repair()).is(drive_error::copy_unproven));
      CHECK(!r.on.is_open());
      CHECK(disk.one.bytes() == bytes);
      REQUIRE(run(r.in, r.on.open_from_copies()).ok());
      CHECK(r.load(ours) == "1\n");
      CHECK(r.load(large) != long_text()); // it can be damaged, and the call's comment says so
    } else {
      CHECK(r.load(large) == long_text());
      const auto changed = r.on.last_repair();
      REQUIRE(changed);
      CHECK_EQ(changed->files_by_copy, 1u);
    }
  }
  // The same old copy, and the last program was cut off: open() cannot repair that.
  std::vector<std::byte> bytes = made();
  store_le32(bytes.data() + (first + both + 1) * 512 + 4 * 50, 0x0fffffff);
  for (const std::size_t table : {first, first + both}) {
    std::byte* const mark = bytes.data() + table * 512 + 4;
    store_le32(mark, load_le32(mark) & ~0x08000000u);
  }
  worn disk(bytes);
  disk.lose(first + 1);
  user<slot> r(disk.one);
  REQUIRE(run(r.in, r.on.open()).ok());
  CHECK(r.load(ours) == "1\n");
  CHECK(r.append(ours, "2\n").is(drive_error::copy_unproven));
  CHECK(disk.one.bytes() == bytes);
#endif
}

// The card was one volume with this program's file once. Then somebody gave it a partition where a
// card's factory puts it, or a PC, and filled it. The old volume's copies still lie before it.
TEST_CASE("an old volume's copy takes no partition from who has the card now") {
  for (const std::size_t first : {2048u, 8192u, 32768u, 65536u, 131072u}) {
    std::vector<std::byte> bytes = made();
    bytes.resize(3 * blocks * 512);
    const std::vector<std::byte> of_now = made(first, false, 2);
    std::copy(of_now.begin() + static_cast<std::ptrdiff_t>(first * 512), of_now.end(),
              bytes.begin() + static_cast<std::ptrdiff_t>(first * 512));
    const pt::mbr_entry one[] = {
        {.type = 0x0c, .first = static_cast<std::uint32_t>(first), .count = blocks}};
    std::ranges::fill(std::span(bytes).first(512), std::byte{0});
    REQUIRE(pt::build_mbr(std::span(bytes).first(512), one, 7));
    worn disk(bytes);
    disk.lose(0);
    user<slot> r(disk.one);
    const auto before = disk.one.bytes();
    CHECK(!r.append(ours, "2\n").ok());
    CHECK(!run(r.in, r.on.repair()).ok());
    CHECK_EQ(r.in.changes(), 0u);
    CHECK(disk.one.bytes() == before);
    // Nor is what lies there now given as the old volume's file.
    const std::string got = r.load(large);
    CHECK(got == long_text() || got.size() < 400);
  }
}

// A reader that has no number for its card and goes on with the next one after a request that
// failed. The next card is a copy of the first, and its file has grown since.
TEST_CASE("a card that is taken for the one before it keeps the rows that it has more") {
  const std::string mine = "a,1\n", theirs = "a,1\nb,2\nc,3\nd,4\n";
  const auto with = [](std::string_view text) {
    card blank(4096);
    bare_volume v(blank);
    v.format();
    REQUIRE(v.mount());
    v.put(ours, text);
    REQUIRE(v.unmount());
    return v.bytes;
  };
  const std::vector<std::byte> first = with(mine), second = with(theirs);
  unsigned failed = 0;
  for (unsigned at = 1; at < 60; ++at) {
    card one(first), next(second);
    slot in;
    in.put(one);
    test_drive on(in, {.ours = ours});
    REQUIRE(run(in, on.open()).ok());
    in.failed = false;
    in.fail_at = at;
    in.unnoticed = &next;
    (void)run(in, on.append(ours, "z,9\n"));
    if (!in.failed)
      break;
    ++failed;
    on.forget();
    CHECK(loaded(next, ours).starts_with(theirs));
  }
  CHECK(failed > 4);
}

// At each read of a call: also the last one of a mount, after which nothing was asked of the card
// again before the first write.
TEST_CASE("whichever read fails, no write gets to the card that is there now") {
  const auto one = made(), other = made(0, false);
  for (const bool first_is_lost : {false, true})
    for (const bool repairs : {false, true})
      for (unsigned at = 1; at < 400; at += at < 30 ? 1 : 29) {
        worn mine(one);
        if (first_is_lost)
          mine.lose(0);
        card theirs(other);
        user<swapping> r(mine.one);
        r.in.next = &theirs;
        r.in.at = at;
        if (first_is_lost)
          r.in.lost = 0;
        const bool ok = (!repairs        ? r.append(ours, "2\n")
                         : first_is_lost ? run(r.in, r.on.repair_from_copies())
                                         : run(r.in, r.on.repair()))
                            .ok();
        if (!r.in.swapped)
          break;
        // A call that has written nothing yet may do all of it on the card that it finds.
        if (theirs.bytes() == other)
          continue;
        CHECK(ok);
        CHECK_EQ(faults_of(theirs), 0u);
        CHECK(user<slot>(theirs).load(large) == long_text());
      }
}

TEST_CASE("a first sector that stays bad does not cost every call a look through the card") {
  card one(made());
  one.dev.fail_reads(0, 1);
  user<slot> r(one);
  CHECK(r.append(ours, "2\n").is(drive_error::first_block_lost));
  CHECK(r.in.reads < 20);
  CHECK_EQ(r.in.changes(), 0u);
}

// A cut in keep() can leave a file empty, with its bytes in one beside it. When that one's name is
// in a sector that is lost, the empty file is not what the person has kept.
TEST_CASE("an empty file is not given for one whose bytes may be in a lost sector") {
  card one(made());
  bare_volume v(one);
  REQUIRE(v.mount());
  v.put("/set.txt", "");
  for (char name[] = "/a file between them 0.txt"; name[21] <= '9'; ++name[21])
    v.put(name, "x");
  v.put("/set.txt.CBF43926.new", "123456789"); // the CRC-32's check value
  const auto beside = run(v.dev, v.vol.stat("/set.txt.CBF43926.new"));
  const auto empty = run(v.dev, v.vol.stat("/set.txt"));
  REQUIRE(beside.value->has_value() && empty.value->has_value());
  const std::uint64_t lost = (*beside.value)->slots[0].lba;
  REQUIRE((*empty.value)->slots[0].lba != lost);
  REQUIRE(v.unmount());
  worn after(v.bytes);
  {
    user<slot> r(after.one);
    REQUIRE(run(r.in, r.on.open_from_copies()).ok());
    CHECK(r.load("/set.txt") == "123456789");
  }
  after.lose(static_cast<std::size_t>(lost));
  user<slot> r(after.one);
  REQUIRE(run(r.in, r.on.open_from_copies()).ok());
  std::vector<char> memory(100);
  const auto got = run(r.in, r.on.load("/set.txt", std::span(memory)));
  CHECK(!got.ok());
  CHECK(got.is(kit::system::error::io));
}

// It was the plug, and not the sector: FAT's first one of its table, and exFAT's of its map.
// Who saves the files of a card gives each its own name, and says of each that is lost.
TEST_CASE("the list of a card that is read by its copies says the name that a cut keep() was for") {
  card one(made());
  bare_volume v(one);
  REQUIRE(v.mount());
  v.put("/set.txt.CBF43926.new", "123456789"); // whole: the CRC-32's check value
  v.put("/half.txt.CBF43926.new", "12345");    // the cut came before the end
  v.put("/a.new", "123456789");
  const auto place = run(v.dev, v.vol.stat("/set.txt.CBF43926.new"));
  REQUIRE(place.value->has_value());
  const std::uint64_t bytes_at = v.vol.geometry().cluster_sector((*place.value)->first_cluster);
  REQUIRE(v.unmount());
  const auto own_names = [](const drive::listing& in) {
    std::vector<std::string> all;
    for (const drive::entry& file : in) {
      CHECK_EQ(file.left_by_keep, file.name != file.own_name());
      CHECK(!file.may_be_deleted);
      all.emplace_back(file.own_name());
    }
    std::ranges::sort(all);
    return all;
  };
  const std::vector<std::string> as_saved{"a.new", "half.txt.CBF43926.new", "large.bin",
                                          std::string(ours.substr(1)), "set.txt"};
  const auto sorted = [](std::vector<std::string> names) {
    std::ranges::sort(names);
    return names;
  };
  worn after(v.bytes);
  for (const bool is_lost : {false, true}) {
    if (is_lost)
      after.lose(static_cast<std::size_t>(bytes_at));
    user<slot> r(after.one);
    REQUIRE(run(r.in, r.on.open_from_copies()).ok());
    const auto got = run(r.in, r.on.list("/"));
    REQUIRE(got.ok());
    CHECK(got.value->is_whole());
    CHECK(own_names(*got.value) == sorted(as_saved));
    std::vector<char> memory(100);
    const auto text = run(r.in, r.on.load("/set.txt", std::span(memory)));
    CHECK_EQ(text.ok(), !is_lost);
    if (text.ok())
      CHECK(text.value->value_or("") == "123456789");
    else
      CHECK(text.is(kit::system::error::io));
  }
  // Any other list has the names that are there.
  user<slot> r(after.one);
  const auto got = run(r.in, r.on.list("/"));
  REQUIRE(got.ok());
  for (const drive::entry& file : *got.value)
    CHECK_EQ(file.own_name(), file.name);
}

TEST_CASE("a list says which files may be deleted ones, behind a lost sector") {
  card one(made());
  bare_volume v(one);
  REQUIRE(v.mount());
  for (char name[] = "/a file with a long name A.txt"; name[25] <= 'Z'; ++name[25])
    v.put(name, "x");
  const auto place = run(v.dev, v.vol.stat("/a file with a long name M.txt"));
  REQUIRE(place.value->has_value());
  const std::uint64_t lost = (*place.value)->slots[0].lba;
  REQUIRE(v.unmount());
  worn after(v.bytes);
  after.lose(static_cast<std::size_t>(lost));
  user<slot> r(after.one);
  REQUIRE(run(r.in, r.on.open_from_copies()).ok());
  const auto got = run(r.in, r.on.list("/"));
  REQUIRE(got.ok());
  CHECK(!got.value->is_whole());
  unsigned certain = 0, doubtful = 0;
  for (const drive::entry& file : *got.value) {
    certain += !file.may_be_deleted;
    doubtful += file.may_be_deleted;
    if (file.name.starts_with("a file with"))
      CHECK_EQ(file.may_be_deleted, file.name[24] > 'M');
  }
  CHECK(certain > 3);
  CHECK(doubtful > 3);
}

TEST_CASE("a card whose repairs have failed is repaired by a later call, and another one at once") {
  card one(made());
  worn other(made(0, true, 77));
  bare_volume v(one);
  REQUIRE(v.mount(true));
#if defined(DRIVE_TESTS_EXFAT)
  const std::uint64_t bad = v.vol.geometry().cluster_sector(2);
#else
  const std::uint64_t bad = v.vol.geometry().reserved;
#endif
  other.lose(static_cast<std::size_t>(bad));
  one.dev.fail_reads(bad, 1);
  user<slot> r(one);
  unsigned reads[7]{};
  for (unsigned& of_this : reads) {
    const unsigned before = r.in.reads;
    CHECK(!r.append(ours, "2\n").ok());
    of_this = r.in.reads - before;
  }
  CHECK(reads[6] < reads[1]); // which tried a repair
  r.in.put(other.one);
  CHECK(r.append(ours, "2\n").ok());
  CHECK(r.load(ours) == "1\n2\n");

  r.in.put(one);
  for (int i = 0; i < 7; ++i)
    CHECK(!r.append(ours, "2\n").ok());
  one.dev.fail_reads(0, 0);
  int calls = 1;
  while (!r.append(ours, "2\n").ok())
    REQUIRE(++calls < 16);
  CHECK(r.load(ours) == "1\n2\n");
}
