// drive: media that are somebody else's although their first block says a volume that a drive would
// take, or a table without a partition; and the last look before the first write.
#include "erase_kit.hpp"

#include <cstdio>
#include <memory>
#include <vtr/partition/begin_format.hpp>

using namespace drive_tests;

namespace {

disk_bytes with_volume(std::string_view name, std::size_t blocks = 64 * mib) {
  disk_bytes disk(blocks * 512);
  whole_volume(disk, name);
  return disk;
}

// No call that erases may take this disk, or say that it could.
void refuses(const disk_bytes& disk, const std::string& what) {
  card one(disk);
  rig r(one);
  std::optional<drive::data_place> found = drive::data_place{};
  const auto erased = run(r.in, r.on.erase_and_format({}, {.out_found = &found}));
  if (!erased.is(files) || !found)
    std::printf("  %s: %s\n", what.c_str(), erased.ok() ? "erased" : erased.text.c_str());
  CHECK(erased.is(files));
  CHECK(found.has_value());
  CHECK(!run(r.in, r.on.erase_and_format()).ok());
  CHECK(!run(r.in, r.on.partition_to_erase()).ok());
  CHECK(!run(r.in, r.on.erase_partition({})).ok());
  CHECK_EQ(r.in.changes(), 0u);
  CHECK(one.bytes() == disk);
}

// A partition of this type with the medium in it: only a person's answer takes it.
void refuses_partition(const medium& theirs, std::string_view old, std::uint8_t type) {
  disk_bytes disk = with_partition(type);
  whole_volume(room_in(disk), old);
  theirs.write(room_in(disk));
  card one(disk);
  rig r(one);
  CHECK(!run(r.in, r.on.erase_and_format()).ok());
  CHECK_EQ(r.in.changes(), 0u);
  CHECK(one.bytes() == disk);
  // Alone in the table, it can be shown.
  const pt::mbr_entry entry{.type = type, .first = part_first, .count = part_count};
  REQUIRE(pt::build_mbr(std::span(disk).first(512), {&entry, 1}, 7));
  card alone(disk);
  rig s(alone);
  const auto shown = run(s.in, s.on.partition_to_erase());
  REQUIRE(shown.ok());
  CHECK(shown.value->holds == pt::contents::something_else);
  CHECK_EQ(s.in.changes(), 0u);
}

} // namespace

TEST_CASE("the old first block of a volume opens no other system's disk to erase_and_format()") {
  unsigned tried = 0;
  for (const medium& theirs : media()) {
    if (!theirs.keeps_first_block)
      continue;
    for (const char* const old : volume_names) {
      disk_bytes disk = with_volume(old, 4 * mib);
      theirs.write(disk);
      refuses(disk, theirs.what + " behind an old " + old);
      ++tried;
    }
  }
  CHECK(tried >= 36);
}

TEST_CASE("the old first block of a volume opens no other system's partition") {
  for (const medium& theirs : media())
    if (theirs.keeps_first_block)
      refuses_partition(theirs, kit::is_exfat ? "EXFAT   " : "MSDOS5.0",
                        kit::is_exfat ? 0x07 : 0x0c);
}

TEST_CASE("a volume in a partition of a type that is not for files is not taken") {
  // Linux's RAID with its data at the end keeps the first block of the volume in it.
  for (const std::uint8_t type : {std::uint8_t{0xfd}, std::uint8_t{0x83}, std::uint8_t{0x8e}}) {
    disk_bytes disk = with_partition(type);
    whole_volume(room_in(disk), kit::is_exfat ? "EXFAT   " : "MSDOS5.0");
    card one(disk);
    rig r(one);
    CHECK(!run(r.in, r.on.erase_and_format()).ok());
    CHECK_EQ(r.in.changes(), 0u);
  }
}

TEST_CASE("a whole volume is taken, and one of which only the first block is left is not") {
  for (const char* const name : volume_names) {
    card whole(with_volume(name));
    rig r(whole);
    const unsigned before = r.in.reads;
    REQUIRE(run(r.in, r.on.erase_and_format()).ok());
    CHECK(r.in.reads - before < 600); // it does not look through a healthy card
    CHECK_EQ(loaded(whole, ours, {.ours = ours}), "");

    disk_bytes head(64 * mib * 512);
    boot_sector(head, 0, name);
    refuses(head, std::string("the first block of ") + name);
  }
  // FAT's second table alone is gone, or its first one: another system has written there.
  for (const std::size_t lba : {32u, 96u}) {
    disk_bytes disk = with_volume("MSDOS5.0");
    std::ranges::fill(std::span(disk).subspan(lba * 512, 512), std::byte{0x42});
    refuses(disk, "a FAT table written over");
  }
  // From a larger disk than this one.
  disk_bytes larger = with_volume("MSDOS5.0");
  store_le32(larger.data() + 32, 64 * mib + 1);
  refuses(larger, "a volume that is larger than the disk");
}

TEST_CASE("an unfinished format takes no disk that another system has been written on since") {
  // A format is cut off when its mark lies on the disk, and the disk is given to another system.
  for (const medium& theirs : media()) {
    if (!theirs.keeps_first_block)
      continue;
    card one(4 * mib);
    {
      rig r(one);
      one.dev.cut_power_after_writes(2, {.seed = 1});
      CHECK(!run(r.in, r.on.erase_and_format()).ok());
      one.dev.power_on();
    }
    disk_bytes disk = one.bytes();
    REQUIRE(pt::has_format_mark(std::span(disk).first(512)));
    theirs.write(disk);
    card now(disk);
    rig r(now);
    CHECK(run(r.in, r.on.erase_and_format()).is(files));
    CHECK_EQ(r.in.changes(), 0u);
    CHECK(now.bytes() == disk);
  }
}

TEST_CASE("a table that this program cannot use stays, also behind a FAT volume's old fields") {
  // GRUB keeps the first fields of a FAT volume in front of its program and of the table, and a
  // tool that writes a table keeps all but the table. What is behind block 0 still says a whole
  // volume.
  for (const char* const old : volume_names) {
    disk_bytes disk = with_volume(old);
    std::byte* const entry = disk.data() + pt::mbr_entry_offset;
    entry[4] = std::byte{0x83};
    store_le32(entry + 8, 2048);
    store_le32(entry + 12, 64 * mib); // ends 1 MiB behind the disk
    card one(disk);
    rig r(one);
    CHECK(!run(r.in, r.on.erase_and_format()).ok());
    CHECK_EQ(r.in.changes(), 0u);
  }
}

TEST_CASE("a disk that somebody has written on behind an old volume's beginning is not taken") {
  // What nobody knows has no mark: as an encrypted disk whose first blocks were left alone. An
  // exFAT volume's first FAT entries are behind all of these places, and a FAT volume's tables too.
  for (const char* const old : volume_names)
    for (const std::size_t from : {std::size_t{4096}, std::size_t{8192}, std::size_t{12288}}) {
      disk_bytes disk = with_volume(old, 4 * mib);
      std::uint32_t noise = 1;
      for (std::byte& b : std::span(disk).subspan(from)) {
        noise = noise * 1664525 + 1013904223;
        b = static_cast<std::byte>(noise >> 24);
      }
      refuses(disk, "unknown bytes behind an old " + std::string(old));
    }
}

TEST_CASE("a GPT without partitions is no empty disk when its MBR names one") {
  for (const std::uint8_t type : {std::uint8_t{0}, std::uint8_t{0x83}, std::uint8_t{0x0c}}) {
    disk_bytes disk(64 * mib * 512);
    REQUIRE(pt::build_gpt(disk, 512, {.bytes = {9}}, {}));
    std::byte* const entry = disk.data() + pt::mbr_entry_offset + 16;
    entry[4] = std::byte{type};
    store_le32(entry + 8, 32 * mib);
    store_le32(entry + 12, 8 * mib);
    card one(disk);
    rig r(one);
    const auto got = run(r.in, r.on.erase_and_format());
    CHECK_EQ(got.ok(), type == 0); // the control: with no entry it is taken
    if (type != 0) {
      CHECK(got.is(drive_error::other_partitions));
      CHECK(one.bytes() == disk);
    }
  }
}

TEST_CASE("in blocks of 4096 bytes all of the first one counts, and so does a table for 512") {
  for (const bool is_written : {false, true}) {
    disk_bytes disk((std::size_t{64} << 20));
    REQUIRE(pt::build_mbr(std::span(disk).first(4096), {}, 7));
    if (is_written)
      write_text(disk, 4000, "x");
    if (is_written) {
      card one(disk, {.block_size = 4096});
      rig r(one);
      std::optional<drive::data_place> found;
      CHECK(run(r.in, r.on.erase_and_format({}, {.out_found = &found})).is(files));
      REQUIRE(found);
      CHECK_EQ(r.in.changes(), 0u);
    } else {
      card one(disk, {.block_size = 4096});
      rig r(one);
      CHECK(run(r.in, r.on.erase_and_format()).ok());
    }
  }
  // Written in a reader with blocks of 512 bytes: the partition is an eighth as far from the start,
  // where the volume is, and where this reader looks for it is nothing.
  const pt::mbr_entry entry{.type = kit::is_exfat ? std::uint8_t{0x07} : std::uint8_t{0x0c},
                            .first = 2048,
                            .count = 8192};
  for (const bool has_volume : {false, true}) {
    disk_bytes disk(std::size_t{64} << 20);
    REQUIRE(pt::build_mbr(std::span(disk).first(512), {&entry, 1}, 7));
    if (has_volume)
      whole_volume(std::span(disk).subspan(2048 * 512, 8192 * 512), "MSDOS5.0");
    card one(disk, {.block_size = 4096});
    rig r(one);
    const auto got = run(r.in, r.on.erase_and_format());
    CHECK_EQ(got.ok(), !has_volume);
    if (has_volume) {
      CHECK(got.is(files));
      CHECK(!run(r.in, r.on.partition_to_erase()).ok());
      CHECK(!run(r.in, r.on.erase_partition({})).ok());
      CHECK_EQ(r.in.changes(), 0u);
    }
  }
}

TEST_CASE("a stop that comes before the first write ends the call, whatever is on the card") {
  const disk_bytes disks[] = {with_volume("MSDOS5.0", 8 * mib), with_volume("EXFAT   ", 8 * mib),
                              disk_bytes(8 * mib * 512)};
  for (const disk_bytes& disk : disks) {
    unsigned stopped = 0;
    for (std::size_t at = 0;; ++at) { // 0: before the call
      card one(disk);
      stopping in;
      in.put(one);
      in.at = at;
      if (at == 0)
        in.stop.request_cancel();
      kit::drive<stopping> on(in, {.ours = ours});
      std::optional<drive::data_place> found = drive::data_place{};
      const auto got =
          run(in, on.erase_and_format({}, {.stop = in.stop.token(), .out_found = &found}));
      REQUIRE(got.ok());
      CHECK(!found);
      if (*got.value)
        break; // the stop came after the first write
      ++stopped;
      CHECK_EQ(in.changes(), 0u);
      CHECK(one.bytes() == disk);
      CHECK(!on.is_open());
    }
    CHECK(stopped >= 5);
  }
}

TEST_CASE("a stop ends the look at a partition, and then nobody can say what it holds") {
  disk_bytes disk = with_partition();
  const pt::mbr_entry entry{.type = 0x83, .first = part_first, .count = part_count};
  REQUIRE(pt::build_mbr(std::span(disk).first(512), {&entry, 1}, 7));
  card one(disk);
  for (const std::size_t at : {std::size_t{20}, std::size_t{0}}) {
    stopping in;
    in.put(one);
    in.at = at;
    kit::drive<stopping> on(in, {.ours = ours});
    const auto shown = run(in, on.partition_to_erase(in.stop.token()));
    REQUIRE(shown.ok());
    CHECK(shown.value->holds == (at == 0 ? pt::contents::nothing_known : pt::contents::not_read));
    CHECK_EQ(in.reads < 30, at != 0);
  }
}

TEST_CASE("a medium that can only be read is refused before the look at all of it") {
  card one(64 * mib, {.volatile_cache = false, .read_only = true});
  rig r(one);
  const auto got = run(r.in, r.on.erase_and_format());
  CHECK(!got.ok());
  CHECK(got.text.find("can only be read") != std::string::npos);
  CHECK(r.in.reads < 5);
  CHECK_EQ(r.in.changes(), 0u);
}

TEST_CASE("erase_partition() does not take a partition that holds something else than was shown") {
  disk_bytes disk = with_partition(0x83);
  const pt::mbr_entry entry{.type = 0x83, .first = part_first, .count = part_count};
  REQUIRE(pt::build_mbr(std::span(disk).first(512), {&entry, 1}, 7));
  const auto card_with = [&](auto write) {
    disk_bytes other = disk;
    write(room_in(other));
    return std::make_unique<card>(std::move(other));
  };
  // Two cards of one image have one table, and a volume its number in the first block.
  const auto shown = card_with([](auto room) { whole_volume(room, "MSDOS5.0"); });
  const std::unique_ptr<card> others[] = {
      card_with([](auto room) {
        whole_volume(room, "MSDOS5.0");
        store_le32(room.data() + 39, 0x1234);
      }),
      card_with([](auto room) { write_text(room, 1080, "\x53\xef"); }), card_with([](auto) {}),
      card_with([](auto room) {
        whole_volume(room, "MSDOS5.0");
        write_text(room, 4096, "\xfc\x4e\x2b\xa9"); // the same first block, and a RAID's mark
      })};
  rig r(*shown);
  const auto there = run(r.in, r.on.partition_to_erase());
  REQUIRE(there.ok());
  CHECK(there.value->holds == pt::contents::fat);
  for (const auto& other : others) {
    const disk_bytes before = other->bytes();
    r.in.put(*other);
    CHECK(run(r.in, r.on.erase_partition(*there.value)).is(drive_error::not_as_shown));
    CHECK(other->bytes() == before);
  }
  r.in.put(*shown);
  CHECK(run(r.in, r.on.erase_partition(*there.value)).ok());
}

TEST_CASE("a partition whose first block cannot be read is shown as such, and can be erased") {
  disk_bytes disk = with_partition(0x83);
  const pt::mbr_entry entry{.type = 0x83, .first = part_first, .count = part_count};
  REQUIRE(pt::build_mbr(std::span(disk).first(512), {&entry, 1}, 7));
  card one(disk);
  counting_slot in;
  in.put(one);
  in.lost = part_first;
  kit::drive<counting_slot> on(in, {.ours = ours});
  const auto there = run(in, on.partition_to_erase());
  REQUIRE(there.ok());
  CHECK(there.value->holds == pt::contents::not_read);
  CHECK_EQ(there.value->part.first, part_first);
  const auto got = run(in, on.erase_partition(*there.value));
  if (!got.ok())
    std::printf("  %s\n", got.text.c_str());
  CHECK(got.ok());
  CHECK(same_outside(one.bytes(), disk, part_first, part_count));
}

TEST_CASE("erase_whole_disk() needs no block that can be read, on a reader that counts its cards") {
  for (const std::uint64_t lost : {std::uint64_t{0}, std::uint64_t{1}, std::uint64_t{12},
                                   std::uint64_t{8 * mib - 1}, ~std::uint64_t{0}}) {
    card one(disk_bytes(8 * mib * 512, std::byte{0x42}));
    counting_slot in;
    in.put(one);
    in.lost = lost;
    kit::drive<counting_slot> on(in, {.ours = ours});
    const auto got = run(in, on.erase_whole_disk());
    if (!got.ok())
      std::printf("  block %llu: %s\n", static_cast<unsigned long long>(lost), got.text.c_str());
    CHECK(got.ok());
    CHECK_EQ(loaded(one, ours, {.ours = ours}), "");
  }
  // And nobody's leave is a reason to write over a block that cannot be read.
  card blank(8 * mib);
  counting_slot in;
  in.put(blank);
  in.lost = 12;
  kit::drive<counting_slot> on(in, {.ours = ours});
  CHECK(!run(in, on.erase_and_format()).ok());
  CHECK_EQ(in.changes(), 0u);
}

TEST_CASE("a card that is put in while a block fails is not erased for the one before it") {
  card one(disk_bytes(8 * mib * 512, std::byte{0x42})), theirs(with_volume("NTFS    ", 8 * mib));
  const disk_bytes before = theirs.bytes();
  unsigned swaps = 0;
  for (unsigned at = 1; at < 4; ++at) {
    counting_slot in;
    in.put(one);
    in.lost = 12;
    in.swaps_at_lost = true;
    in.swap_at = at;
    in.next = &theirs;
    kit::drive<counting_slot> on(in, {.ours = ours});
    const auto got = run(in, on.erase_whole_disk());
    CHECK_EQ(got.ok(), !in.swapped);
    if (!in.swapped)
      break;
    ++swaps;
    CHECK(in.writes_at_swap > 0);
    CHECK(theirs.bytes() == before);
  }
  CHECK(swaps >= 1);
}
