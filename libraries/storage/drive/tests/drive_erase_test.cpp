// drive: what erase_and_format() may take without a question, and what it leaves: media of other
// systems behind a first block that is blank, cuts at any byte of a format, a card that is changed
// while it is looked at, a stop; and erase_partition(), which takes one partition and no more.
#include "kit.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <functional>
#include <memory>
#include <vtr/io/cancel.hpp>

using namespace drive_tests;
namespace pt = vtr::partition;
using drive_error = vtr::drive::error;
using disk_bytes = std::vector<std::byte>;

namespace {

constexpr std::string_view ours = "/log.csv";
constexpr std::size_t mib = 2048; // blocks of 512 bytes
constexpr auto files = drive_error::may_hold_files;

struct rig {
  explicit rig(card& one, drive::options how = {.ours = ours}) : on(in, how) { in.put(one); }
  slot in;
  test_drive on;
};

void write_text(std::span<std::byte> disk, std::size_t at, std::string_view text) {
  std::ranges::copy(std::as_bytes(std::span(text)), disk.begin() + static_cast<std::ptrdiff_t>(at));
}
// The first block of a volume of Windows or of a camera.
void boot_sector(std::span<std::byte> disk, std::size_t lba, std::string_view name) {
  const std::span<std::byte> s = disk.subspan(lba * 512, 512);
  write_text(s, 0, "\xeb\x58\x90");
  write_text(s, 3, name);
  if (name == "MSDOS5.0") {
    store_le16(s.data() + 11, 512);
    s[13] = std::byte{8};
    store_le16(s.data() + 14, 32);
    s[16] = std::byte{2};
    s[21] = std::byte{0xf8};
  }
  s[510] = std::byte{0x55};
  s[511] = std::byte{0xaa};
}

// What another system writes on `room` (a disk or a partition) that leaves its first block blank,
// or gives it bytes that no volume known here has.
struct medium {
  std::string what;
  std::function<void(std::span<std::byte> room)> write;
};
std::vector<medium> media() {
  std::vector<medium> all;
  // As mke2fs writes it: 1024 blank bytes, then the superblock.
  const auto ext4 = [](std::span<std::byte> r, std::size_t lba) {
    store_le16(r.data() + lba * 512 + 1080, 0xef53);
  };
  const auto at = [](std::string what, std::size_t byte, std::string text) {
    return medium{std::move(what),
                  [byte, text](std::span<std::byte> r) { write_text(r, byte, text); }};
  };
  const auto at_end = [](std::string what, std::size_t before_end, std::string text) {
    return medium{std::move(what), [before_end, text](std::span<std::byte> r) {
                    write_text(r, r.size() - before_end, text);
                  }};
  };
  all.push_back({"ext4", [ext4](std::span<std::byte> r) { ext4(r, 0); }});
  for (const std::size_t lba : {std::size_t{63}, 1 * mib, 4 * mib, 16 * mib, 32 * mib})
    all.push_back({"ext4 at block " + std::to_string(lba),
                   [ext4, lba](std::span<std::byte> r) { ext4(r, lba); }});
  all.push_back(at("LUKS", 0, "LUKS\xba\xbe"));
  all.push_back(at("LUKS2, the second header alone", 16384, "SKUL\xba\xbe"));
  all.push_back(at("LVM", 512, "LABELONE"));
  all.push_back(at("swap space", 4086, "SWAPSPACE2"));
  all.push_back(at("btrfs", 65536 + 64, "_BHRfS_M"));
  all.push_back(at("xfs", 0, "XFSB"));
  all.push_back(at("f2fs", 1024, "\x10\x20\xf5\xf2"));
  all.push_back(at("HFS+", 1024, "H+"));
  all.push_back(at("APFS", 32, "NXSB"));
  all.push_back(at("a CD's file system", 32769, "CD001"));
  all.push_back(at_end("a RAID's member, md 1.0", 8192, "\xfc\x4e\x2b\xa9"));
  all.push_back(at_end("a RAID's member, md 0.90", 65536, "\xfc\x4e\x2b\xa9"));
  all.push_back(at_end("a RAID of a controller", 512, "\xde\x11\xde\x11"));
  all.push_back(at_end("ZFS, the last label alone", 262144 - 16384, "\x0c\xb1\xba"));
  for (const std::size_t lba : {std::size_t{1}, std::size_t{2048}, std::size_t{8192},
                                std::size_t{32768}, std::size_t{65536}})
    for (const char* const name : {"MSDOS5.0", "EXFAT   ", "NTFS    "})
      all.push_back({std::string(name) + " at block " + std::to_string(lba),
                     [lba, name](std::span<std::byte> r) { boot_sector(r, lba, name); }});
  all.push_back({"a GPT and its partition behind a blank block 0", [ext4](std::span<std::byte> r) {
                   const pt::gpt_spec one{
                       .type = pt::type_guid::linux_data, .first = 2048, .last = 9000};
                   REQUIRE(pt::build_gpt(r, 512, {.bytes = {9}}, {&one, 1}));
                   ext4(r, 2048);
                   std::ranges::fill(r.first(512), std::byte{0});
                 }});
  all.push_back({"a GPT's second copy alone", [](std::span<std::byte> r) {
                   const pt::gpt_spec one{
                       .type = pt::type_guid::linux_data, .first = 2048, .last = 9000};
                   REQUIRE(pt::build_gpt(r, 512, {.bytes = {9}}, {&one, 1}));
                   std::ranges::fill(r.first(34 * 512), std::byte{0});
                 }});
  return all;
}

// One partition of a type for files, and another one of Linux's behind it.
constexpr std::size_t part_first = 2048, part_count = 40 * mib;
disk_bytes with_partition(std::uint8_t type = kit::is_exfat ? 0x07 : 0x0c) {
  disk_bytes disk((part_first + part_count + 2 * mib) * 512, std::byte{0x5a});
  const pt::mbr_entry two[] = {{.type = type, .first = part_first, .count = part_count},
                               {.type = 0x83, .first = part_first + part_count, .count = 2 * mib}};
  REQUIRE(pt::build_mbr(std::span(disk).first(512), two, 7));
  std::ranges::fill(std::span(disk).subspan(part_first * 512, part_count * 512), std::byte{0});
  return disk;
}
std::span<std::byte> room_in(disk_bytes& disk) {
  return std::span(disk).subspan(part_first * 512, part_count * 512);
}
bool same_outside(const disk_bytes& a, const disk_bytes& b, std::size_t first, std::size_t count) {
  const auto from = static_cast<std::ptrdiff_t>(first * 512);
  const auto to = static_cast<std::ptrdiff_t>((first + count) * 512);
  return a.size() == b.size() && std::equal(a.begin(), a.begin() + from, b.begin()) &&
         std::equal(a.begin() + to, a.end(), b.begin() + to);
}

} // namespace

TEST_CASE("erase_and_format() erases no other system's disk behind a first block that is blank") {
  for (const auto& [what, write] : media()) {
    disk_bytes disk(64 * mib * 512);
    write(disk);
    card one(disk);
    rig r(one);
    std::optional<drive::data_place> found;
    const auto got = run(r.in, r.on.erase_and_format({}, {.out_found = &found}));
    if (!got.is(files) && !got.is(drive_error::lost_table))
      std::printf("  %s: %s\n", what.c_str(), got.ok() ? "erased" : got.text.c_str());
    CHECK(got.is(files) || got.is(drive_error::lost_table));
    CHECK_EQ(found.has_value(), got.is(files));
    CHECK_EQ(r.in.changes(), 0u);
    CHECK(one.bytes() == disk);
    CHECK(!r.on.is_open());
  }
}

TEST_CASE("erase_and_format() erases no other system's partition that has a type for files") {
  for (const auto& [what, write] : media()) {
    disk_bytes disk = with_partition();
    write(room_in(disk));
    card one(disk);
    rig r(one);
    std::optional<drive::data_place> found;
    const auto got = run(r.in, r.on.erase_and_format({}, {.out_found = &found}));
    if (!got.is(files))
      std::printf("  %s: %s\n", what.c_str(), got.ok() ? "erased" : got.text.c_str());
    CHECK(got.is(files));
    CHECK(found.has_value());
    CHECK_EQ(r.in.changes(), 0u);
    CHECK(one.bytes() == disk);
  }
  // The control: with nothing in it, it is taken.
  const disk_bytes blank = with_partition();
  card one(blank);
  rig r(one);
  REQUIRE(run(r.in, r.on.erase_and_format()).ok());
  CHECK(same_outside(one.bytes(), blank, part_first, part_count));
  CHECK_EQ(loaded(one, ours, {.ours = ours}), "");
}

TEST_CASE("a partition that is named is looked at like the others before it is erased") {
  disk_bytes disk(16 * mib * 512);
  const pt::gpt_spec parts[] = {
      {.type = pt::type_guid::basic_data, .first = 2048, .last = 10239, .name = "data"},
      {.type = pt::type_guid::basic_data, .first = 10240, .last = 20479, .name = "theirs"}};
  REQUIRE(pt::build_gpt(disk, 512, {.bytes = {9}}, parts));
  for (const bool is_blank : {false, true}) {
    if (is_blank)
      disk[2050 * 512 + 56] = std::byte{0};
    else
      disk[2050 * 512 + 56] = std::byte{0x53};
    card one(disk);
    rig r(one, {.ours = ours, .partition = u"data"});
    const auto got = run(r.in, r.on.erase_and_format());
    CHECK_EQ(got.ok(), is_blank);
    if (is_blank) {
      CHECK(same_outside(one.bytes(), disk, 2048, 8192));
    } else {
      CHECK(got.is(files));
      CHECK(one.bytes() == disk);
    }
  }
}

TEST_CASE("a program can say where something is written") {
  const auto says = [](std::uint64_t bytes) {
    return std::string(drive::data_place{bytes}.describe().view());
  };
  CHECK_EQ(says(0), "something is written at its beginning");
  CHECK_EQ(says((1u << 20) - 1), "something is written at its beginning");
  CHECK_EQ(says(1u << 20), "something is written 1 MiB from its beginning");
  CHECK_EQ(says(std::uint64_t{64} << 20), "something is written 64 MiB from its beginning");
  CHECK_EQ(says((std::uint64_t{10} << 30) - 1),
           "something is written 10239 MiB from its beginning");
  CHECK_EQ(says(std::uint64_t{10} << 30), "something is written 10 GiB from its beginning");
  CHECK_EQ(says(~std::uint64_t{0}), "something is written 17179869183 GiB from its beginning");

  disk_bytes disk(64 * mib * 512);
  disk[(32 * mib + 5) * 512 + 7] = std::byte{1};
  card one(disk);
  rig r(one);
  std::optional<drive::data_place> found;
  CHECK(run(r.in, r.on.erase_and_format({}, {.out_found = &found})).is(files));
  REQUIRE(found);
  CHECK_EQ(found->bytes, (32 * mib + 5) * 512);
}

namespace {

// Requests the stop at the read of this number.
class stopping : public slot {
public:
  std::size_t at = 0;
  io::cancel_source stop;
  transfer read_blocks(std::uint64_t lba, std::uint32_t count, vtr::lease buffer,
                       io::cancel_token token = {}) {
    if (at != 0 && --at == 0)
      stop.request_cancel();
    return slot::read_blocks(lba, count, std::move(buffer), token);
  }
};

} // namespace

TEST_CASE("a look that is stopped ends the call with nothing written") {
  card one(64 * mib);
  const disk_bytes before = one.bytes();
  unsigned stopped = 0;
  for (std::size_t at = 1;; at += 37) {
    stopping in;
    in.put(one);
    kit::drive<stopping> on(in, {.ours = ours});
    in.at = at;
    const auto got = run(in, on.erase_and_format({}, {.stop = in.stop.token()}));
    REQUIRE(got.ok());
    if (*got.value)
      break; // it had looked at all of it, and this was a read after that
    ++stopped;
    CHECK_EQ(in.changes(), 0u);
    CHECK(!on.is_open());
    CHECK(one.bytes() == before);
    // The next call is another one.
    if (at == 1)
      CHECK(run(in, on.load(ours, std::span<char>{})).is(drive_error::nothing_known));
  }
  CHECK(stopped > 5);
  CHECK_EQ(loaded(one, ours), "");
}

namespace {

// A reader that goes on by itself with whatever card is there, and only counts that it did.
class counting_slot : public slot {
public:
  std::uint32_t finds = 1;
  unsigned swap_at = 0; // the read of this number finds `next`; 0: none
  card* next = nullptr;
  bool swapped = false;

  [[nodiscard]] std::uint32_t medium_finds() const noexcept { return finds; }
  transfer read_blocks(std::uint64_t lba, std::uint32_t count, vtr::lease buffer,
                       io::cancel_token stop = {}) {
    if (swap_at != 0 && --swap_at == 0) {
      swap_unnoticed(*next);
      ++finds;
      swapped = true;
    }
    return slot::read_blocks(lba, count, std::move(buffer), stop);
  }
};

} // namespace

TEST_CASE("a card that is changed while the first one is looked at is not erased for it") {
  disk_bytes before(4096 * 512);
  write_text(before, 1080, "\x53\xef"); // ext4
  card theirs(before);
  unsigned refused = 0, was_away = 0;
  for (unsigned at = 1;; ++at) {
    card blank(4096);
    counting_slot in;
    in.put(blank);
    in.swap_at = at;
    in.next = &theirs;
    kit::drive<counting_slot> on(in, {.ours = ours});
    const auto got = run(in, on.erase_and_format());
    if (!in.swapped) {
      CHECK(got.ok());
      break;
    }
    // Within the format itself only the device can tell: sd::card and usb::stick fail the requests
    // for another card than the one that was found, and this one here does not.
    if (in.changes() != 0)
      break;
    ++refused;
    was_away += got.is(drive_error::was_away);
    CHECK(!got.ok());
    CHECK(theirs.bytes() == before);
    CHECK(blank.bytes() == disk_bytes(4096 * 512));
  }
  std::printf("  the card was changed at %u reads before the first write: %u was_away\n", refused,
              was_away);
  CHECK(refused > 30);
  CHECK(was_away > 25); // the others found what is on their card
}

TEST_CASE("a first look that finds another card at its end begins again with that one") {
  card first(4096), second(4096);
  counting_slot in;
  in.put(first);
  in.swap_at = 1; // while the table is read
  in.next = &second;
  kit::drive<counting_slot> on(in, {.ours = ours});
  CHECK(run(in, on.erase_and_format()).ok());
  CHECK(in.swapped);
  CHECK(first.bytes() == disk_bytes(4096 * 512));
  CHECK_EQ(loaded(second, ours), "");
}

TEST_CASE("each cut of a format, at any byte of the first block, is formatted again or was not") {
  // On a whole disk, over what erase_and_format() takes and over what only erase_whole_disk() does.
  constexpr std::size_t blocks = kit::is_exfat ? 2500 : 1024; // exFAT has no volume under 1 MiB
  const auto disk_with = [&](auto write) {
    disk_bytes disk(blocks * 512);
    write(std::span(disk));
    return disk;
  };
  const pt::mbr_entry entry{.type = 0x83, .first = 64, .count = 900};
  const pt::gpt_spec part{.type = pt::type_guid::linux_data, .first = 64, .last = 900};
  struct trial {
    const char* what;
    disk_bytes disk;
    bool is_mine; // what erase_and_format() takes at once
  };
  const trial trials[] = {
      {"zeros", disk_with([](auto) {}), true},
      {"ones", disk_with([](auto s) { std::ranges::fill(s, std::byte{0xff}); }), true},
      {"FAT", disk_with([](auto s) { boot_sector(s, 0, "MSDOS5.0"); }), true},
      {"exFAT", disk_with([](auto s) {
         boot_sector(s, 0, "EXFAT   ");
         boot_sector(s, 12, "EXFAT   ");
       }),
       true},
      {"NTFS", disk_with([](auto s) { boot_sector(s, 0, "NTFS    "); }), true},
      {"an MBR", disk_with([&](auto s) {
         std::ranges::fill(s.first(440), std::byte{0x33});
         REQUIRE(pt::build_mbr(s.first(512), {&entry, 1}, 0x12345678, blocks));
       }),
       false},
      {"GRUB's MBR", disk_with([&](auto s) {
         std::ranges::fill(s.first(440), std::byte{0xb8});
         write_text(s, 0, "\xeb\x63\x90");
         REQUIRE(pt::build_mbr(s.first(512), {&entry, 1}, 0x12345678, blocks));
       }),
       false},
      {"a GPT",
       disk_with([&](auto s) { REQUIRE(pt::build_gpt(s, 512, {.bytes = {9}}, {&part, 1})); }),
       false},
      {"something else", disk_with([](auto s) { std::ranges::fill(s, std::byte{0x5a}); }), false},
  };
  for (const auto& [what, disk, is_mine] : trials) {
    unsigned done_again = 0, asked = 0;
    for (unsigned at = 1;; ++at) {
      REQUIRE(at < 200); // else it never comes to its end
      bool ended = false;
      for (unsigned draw = 0; draw < (at <= 5 ? 60u : 2u) && !ended; ++draw) {
        card one(disk);
        {
          rig r(one);
          one.dev.cut_power_after_writes(at, {.seed = draw * 1000ull + at});
          const auto first =
              is_mine ? run(r.in, r.on.erase_and_format()) : run(r.in, r.on.erase_whole_disk());
          ended = first.ok() && one.dev.powered();
          one.dev.power_on();
        }
        if (ended)
          break;
        const disk_bytes left = one.bytes();
        rig r(one);
        const auto next = run(r.in, r.on.erase_and_format());
        if (next.ok()) {
          ++done_again;
          CHECK_EQ(loaded(one, ours), "");
          continue;
        }
        // It asks only where it would have asked before, and then all behind block 0 is there.
        ++asked;
        CHECK(!is_mine);
        CHECK(one.bytes() == left);
        CHECK(std::equal(disk.begin() + 512, disk.end(), left.begin() + 512));
      }
      if (ended)
        break;
    }
    std::printf("  %s: %u cuts formatted again, %u asked\n", what, done_again, asked);
    CHECK(done_again > 100);
    CHECK_EQ(asked > 0, !is_mine);
  }
}

// --- erase_partition() ---

namespace {

constexpr std::uint8_t linux_type = 0x83;

// A disk with these partitions, of 4096 blocks each, filled with a byte that no volume has.
disk_bytes table_of(std::span<const pt::gpt_spec> parts) {
  disk_bytes disk((2048 + (parts.size() + 1) * 4096) * 512, std::byte{0x5a});
  REQUIRE(pt::build_gpt(disk, 512, {.bytes = {9}}, parts));
  return disk;
}
pt::gpt_spec spec(std::size_t number, pt::guid type, const char* name) {
  return {.type = type,
          .unique = {.bytes = {static_cast<std::uint8_t>(number + 1)}},
          .first = 2048 + number * 4096,
          .last = 2048 + number * 4096 + 4095,
          .name = name};
}

} // namespace

TEST_CASE("erase_partition() takes the only partition, whatever is in it, and nothing else") {
  for (const std::uint8_t type : {linux_type, std::uint8_t{0x0c}, std::uint8_t{0x82}}) {
    disk_bytes disk((2048 + 4096 + 100) * 512, std::byte{0x5a});
    const pt::mbr_entry entry{.type = type, .first = 2048, .count = 4096};
    REQUIRE(pt::build_mbr(std::span(disk).first(512), {&entry, 1}, 0x12345678));
    card one(disk);
    rig r(one);
    CHECK(!run(r.in, r.on.erase_and_format()).ok());
    const auto there = run(r.in, r.on.partition_to_erase());
    REQUIRE(there.ok());
    CHECK_EQ(there.value->part.number, 1u);
    CHECK_EQ(there.value->part.mbr_type, type);
    CHECK_EQ(there.value->bytes, 4096u * 512);
    CHECK(there.value->holds == pt::contents::something_else);
    CHECK_EQ(r.in.changes(), 0u);
    CHECK(one.bytes() == disk);
    REQUIRE(run(r.in, r.on.erase_partition(*there.value)).ok());
    CHECK(same_outside(one.bytes(), disk, 2048, 4096));
    CHECK(!r.on.is_open());
    // The next calls find the volume there, though the table still says another type.
    CHECK(run(r.in, r.on.append(ours, "one\n")).ok());
    CHECK_EQ(loaded(one, ours, {.ours = ours}), "one\n");
  }
}

TEST_CASE("erase_partition() takes the partition of the name, and refuses when one is not enough") {
  const pt::gpt_spec parts[] = {
      spec(0, pt::type_guid::linux_data, "system"), spec(1, pt::type_guid::linux_data, "data"),
      spec(2, pt::type_guid::basic_data, "twice"), spec(3, pt::type_guid::basic_data, "twice"),
      spec(4, pt::type_guid::efi_system, "start")};
  const disk_bytes disk = table_of(parts);
  const struct {
    std::u16string_view name;
    std::optional<drive_error> refused;
    std::size_t number;
  } names[] = {{u"data", {}, 1},
               {u"system", {}, 0},
               {u"start", {}, 4}, // a program that names it means it
               {u"", drive_error::which_partition, 0},
               {u"twice", drive_error::which_partition, 0},
               {u"dat", drive_error::no_such_partition, 0}};
  for (const auto& [name, refused, number] : names) {
    card one(disk);
    rig r(one, {.ours = ours, .partition = name});
    const auto there = run(r.in, r.on.partition_to_erase());
    CHECK_EQ(there.ok(), !refused);
    if (refused) {
      CHECK(there.is(*refused));
      CHECK(run(r.in, r.on.erase_partition({})).is(*refused));
      CHECK_EQ(r.in.changes(), 0u);
      CHECK(one.bytes() == disk);
      continue;
    }
    CHECK_EQ(there.value->part.number, number + 1);
    CHECK_EQ(there.value->part.first, parts[number].first);
    REQUIRE(run(r.in, r.on.erase_partition(*there.value)).ok());
    CHECK(same_outside(one.bytes(), disk, parts[number].first, 4096));
    CHECK_EQ(loaded(one, ours, {.ours = ours, .partition = name}), "");
  }
}

TEST_CASE("erase_partition() refuses a disk without one, a start-up one, and a damaged table") {
  const auto refuses = [](const disk_bytes& disk, auto want) {
    card one(disk);
    rig r(one);
    CHECK(run(r.in, r.on.partition_to_erase()).is(want));
    CHECK(run(r.in, r.on.erase_partition({})).is(want));
    CHECK_EQ(r.in.changes(), 0u);
    CHECK(one.bytes() == disk);
  };
  refuses(disk_bytes(4096 * 512), drive_error::no_such_partition);
  refuses(table_of({}), drive_error::no_such_partition);
  const pt::gpt_spec start[] = {spec(0, pt::type_guid::efi_system, "start")};
  refuses(table_of(start), drive_error::other_partitions);
  const pt::gpt_spec one[] = {spec(0, pt::type_guid::basic_data, "data")};
  disk_bytes damaged = table_of(one);
  damaged[512 + 60] ^= std::byte{1};
  refuses(damaged, drive_error::first_copy_damaged);
  std::vector<pt::gpt_spec> many;
  for (std::size_t i = 0; i < 17; ++i) // more than a drive looks at
    many.push_back(spec(i, pt::type_guid::basic_data, "data"));
  refuses(table_of(many), drive_error::which_partition);
}

TEST_CASE("erase_partition() erases only what was shown") {
  const pt::gpt_spec parts[] = {spec(0, pt::type_guid::basic_data, "data")};
  const disk_bytes disk = table_of(parts);
  card one(disk);
  rig r(one);
  const auto shown = run(r.in, r.on.partition_to_erase());
  REQUIRE(shown.ok());
  // Another table, by one of the things that a person may have been shown.
  using change = std::function<void(pt::gpt_spec&, pt::guid&)>;
  const change changes[] = {[](pt::gpt_spec&, pt::guid& id) { id.bytes[3] = 1; },
                            [](pt::gpt_spec& p, pt::guid&) { p.name = "DATA"; },
                            [](pt::gpt_spec& p, pt::guid&) { p.unique.bytes[5] = 1; },
                            [](pt::gpt_spec& p, pt::guid&) { p.type = pt::type_guid::linux_data; },
                            [](pt::gpt_spec& p, pt::guid&) { --p.last; },
                            [](pt::gpt_spec& p, pt::guid&) { ++p.first; }};
  for (const change& make : changes) {
    pt::gpt_spec other = parts[0];
    pt::guid id{.bytes = {9}};
    make(other, id);
    disk_bytes changed = disk;
    REQUIRE(pt::build_gpt(changed, 512, id, {&other, 1}));
    card now(changed);
    r.in.put(now);
    CHECK(run(r.in, r.on.erase_partition(*shown.value)).is(drive_error::not_as_shown));
    CHECK(now.bytes() == changed);
  }
  r.in.put(one);
  CHECK(run(r.in, r.on.erase_partition({})).is(drive_error::not_as_shown));
  CHECK(one.bytes() == disk);
  CHECK(run(r.in, r.on.erase_partition(*shown.value)).ok());

  // The disk's four bytes, on one of the old kind.
  disk_bytes old = with_partition(linux_type);
  const pt::mbr_entry entry{.type = linux_type, .first = 2048, .count = 4096};
  REQUIRE(pt::build_mbr(std::span(old).first(512), {&entry, 1}, 1));
  card first(old);
  REQUIRE(pt::build_mbr(std::span(old).first(512), {&entry, 1}, 2));
  card second(old);
  rig s(first);
  const auto of_first = run(s.in, s.on.partition_to_erase());
  REQUIRE(of_first.ok());
  s.in.put(second);
  CHECK(run(s.in, s.on.erase_partition(*of_first.value)).is(drive_error::not_as_shown));
  CHECK(second.bytes() == old);
}

TEST_CASE("a copy of the card that was shown is not erased, when the device tells of it") {
  const pt::gpt_spec parts[] = {spec(0, pt::type_guid::basic_data, "data")};
  const disk_bytes disk = table_of(parts);
  card one(disk), copy(disk);
  counting_slot in;
  in.put(one);
  kit::drive<counting_slot> on(in, {.ours = ours});
  const auto shown = run(in, on.partition_to_erase());
  REQUIRE(shown.ok());
  in.swap_unnoticed(copy);
  ++in.finds;
  CHECK(run(in, on.erase_partition(*shown.value)).is(drive_error::not_as_shown));
  CHECK(copy.bytes() == disk);
}

TEST_CASE("partition_to_erase() says what is in a partition, and closes an open drive") {
  for (const auto& [what, write] : media()) {
    disk_bytes disk = with_partition();
    // The only one of the table.
    const pt::mbr_entry entry{.type = linux_type, .first = part_first, .count = part_count};
    REQUIRE(pt::build_mbr(std::span(disk).first(512), {&entry, 1}, 7));
    write(room_in(disk));
    card one(disk);
    rig r(one);
    const auto there = run(r.in, r.on.partition_to_erase());
    REQUIRE(there.ok());
    CHECK(there.value->holds == pt::contents::something_else);
  }
  const std::pair<const char*, pt::contents> known[] = {{"MSDOS5.0", pt::contents::fat},
                                                        {"EXFAT   ", pt::contents::exfat},
                                                        {"NTFS    ", pt::contents::ntfs},
                                                        {"", pt::contents::nothing_known}};
  for (const auto& [name, what] : known) {
    disk_bytes disk = with_partition();
    const pt::mbr_entry entry{.type = linux_type, .first = part_first, .count = part_count};
    REQUIRE(pt::build_mbr(std::span(disk).first(512), {&entry, 1}, 7));
    if (*name != '\0')
      boot_sector(room_in(disk), 0, name);
    card one(disk);
    rig r(one);
    const auto there = run(r.in, r.on.partition_to_erase());
    REQUIRE(there.ok());
    CHECK(there.value->holds == what);
    if (what != pt::contents::nothing_known)
      continue;
    REQUIRE(run(r.in, r.on.erase_partition(*there.value)).ok());
    REQUIRE(run(r.in, r.on.open()).ok());
    REQUIRE(run(r.in, r.on.append(ours, "one\n")).ok());
    const auto mine = run(r.in, r.on.partition_to_erase());
    REQUIRE(mine.ok());
    CHECK(mine.value->holds == kit::system::on_disk);
    CHECK(!r.on.is_open());
    CHECK_EQ(loaded(one, ours, {.ours = ours}), "one\n");
    bare_volume v(one, part_first, part_count);
    REQUIRE(v.mount(true));
    CHECK_EQ(v.faults(), 0u); // it was closed, not dropped
  }
}

TEST_CASE("a table whose first copy cannot be read is a failure of the device, and no old copy") {
  const pt::gpt_spec parts[] = {spec(0, pt::type_guid::basic_data, "data")};
  card one(table_of(parts));
  // The first header is the second block that is read.
  for (const unsigned times : {1u, 100u}) {
    rig r(one);
    (void)run(r.in, r.on.holds(ours)); // the card is found
    r.in.fail_at = 2;
    r.in.fail_count = times;
    const auto got = run(r.in, r.on.append(ours, "1\n"));
    CHECK(!got.is(drive_error::first_copy_damaged));
    CHECK_EQ(got.kind == thrown::io_failure, times > 1); // once more is enough
    CHECK_EQ(r.in.changes(), 0u);
  }
}
