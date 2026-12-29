// drive: which medium and which volume it takes, when it repairs, when it refuses, and what it
// leaves alone.
#include "kit.hpp"

#include <array>
#include <cstring>
#include <vtr/testing/panics.hpp>

using namespace drive_tests;
namespace pt = vtr::partition;
using drive_error = vtr::drive::error;

namespace {

constexpr std::string_view ours = "/station-7.csv";

// A drive over a slot with this card.
struct rig {
  explicit rig(card* one, drive::options how = {.ours = ours}) : on(in, how) {
    if (one != nullptr)
      in.put(*one);
  }
  auto append(std::string_view text, std::string_view path = ours) {
    return run(in, on.append(path, text));
  }
  slot in;
  test_drive on;
};

card made(const char* label = "OTHER", std::size_t blocks = 4096) {
  card blank(blocks);
  bare_volume v(blank);
  v.format(label);
  return card(v.bytes);
}

struct part {
  pt::guid type;
  const char* name;
  bool formatted;
};
// A GPT with parts of 4096 blocks from block 2048 on.
card divided(std::span<const part> parts) {
  card whole(2048 + parts.size() * 4096 + 64);
  std::vector<pt::gpt_spec> specs;
  for (std::size_t i = 0; i < parts.size(); ++i) {
    pt::guid id{};
    id.bytes[0] = static_cast<std::uint8_t>(i + 1);
    const std::uint64_t first = 2048 + i * 4096;
    specs.push_back({.type = parts[i].type,
                     .unique = id,
                     .first = first,
                     .last = first + 4095,
                     .name = parts[i].name});
    if (parts[i].formatted) {
      bare_volume v(whole, first, 4096);
      v.format();
      whole.media = v.bytes;
      whole.cache = v.bytes;
    }
  }
  pt::guid disk{};
  disk.bytes[0] = 9;
  std::vector<std::byte> bytes = whole.media;
  REQUIRE(pt::build_gpt(bytes, 512, disk, specs));
  return card(bytes);
}

// The card as a write that was broken off leaves it.
card marked(const card& from) {
  card copy(from.bytes());
  bare_volume v(copy);
  REQUIRE(v.mount());
  v.put("/other.txt", "other"); // marks the volume; no unmount
  return card(v.bytes);
}

} // namespace

TEST_CASE("a medium that is there is looked for once, whatever is opened and closed") {
  card one = made();
  rig r(&one);
  REQUIRE(r.append("1\n").ok());
  CHECK_EQ(r.in.looks, 1u);
  for (int i = 0; i < 5; ++i) {
    REQUIRE(r.append("2\n").ok());
    REQUIRE(run(r.in, r.on.open()).ok());
    REQUIRE(run(r.in, r.on.open()).ok()); // and again, on an open drive
    REQUIRE(run(r.in, r.on.close()).ok());
    REQUIRE(run(r.in, r.on.close()).ok()); // and on a closed one
  }
  CHECK_EQ(r.in.looks, 1u);
}

TEST_CASE("without a medium a call says no_medium, and the next one looks again") {
  rig r(nullptr);
  for (unsigned i = 1; i <= 3; ++i) {
    const auto lost = r.append("1\n");
    CHECK(lost.is(drive_error::no_medium));
    CHECK(lost.kind == thrown::io_failure);
    CHECK(!r.on.is_open());
    CHECK_EQ(r.in.looks, i);
  }
  card one = made();
  r.in.put(one);
  CHECK(r.append("2\n").ok());
  CHECK(loaded(one, ours) == "2\n");
}

TEST_CASE("what find_medium() says is thrown with its code") {
  rig r(nullptr);
  r.in.has_failure = true;
  r.in.look_fails = io::error::timed_out;
  const auto lost = r.append("1\n");
  CHECK(lost.kind == thrown::io_failure);
  CHECK(lost.code == errc::timed_out);
}

TEST_CASE("a first look that fails is made once more, after find_medium()") {
  card one = made();
  rig r(&one);
  REQUIRE(r.append("1\n").ok());
  r.in.fail_at = 1;
  CHECK(r.append("2\n").ok());
  CHECK_EQ(r.in.looks, 2u);
  r.in.fail_at = 1;
  r.in.fail_count = 1000; // the whole card, and not only its first block, which can have a copy
  const auto lost = r.append("3\n");
  CHECK(lost.kind == thrown::io_failure);
  CHECK(lost.code == errc::io_failure);
  CHECK_EQ(r.in.looks, 3u);
  CHECK(loaded(one, ours) == "1\n2\n");
}

TEST_CASE("another card between two calls gets the next line, and nothing of the first card") {
  card first = made("FIRST"), second = made("SECOND");
  rig r(&first);
  REQUIRE(r.append("one\n").ok());
  const auto before = first.bytes();
  r.in.put(second);
  REQUIRE(r.append("two\n").ok());
  CHECK(first.bytes() == before);
  CHECK(loaded(second, ours) == "two\n");
  CHECK(loaded(first, ours) == "one\n");
}

TEST_CASE("a card pulled out at any request ends the mount, and the lines before it stay") {
  for (unsigned at = 1;; ++at) {
    card one = made(), other = made();
    rig r(&one);
    REQUIRE(r.append("first\n").ok());
    REQUIRE(run(r.in, r.on.open()).ok());
    r.in.pull_at = at;
    const auto pulled = r.append("second\n");
    if (r.in.pull_at != 0) {
      REQUIRE(pulled.ok());
      CHECK(at > 5); // each request had its turn
      break;
    }
    CHECK(pulled.is(drive_error::no_medium));
    CHECK(!r.on.is_open());
    r.in.put(other);
    const auto before = other.bytes();
    CHECK(run(r.in, r.on.holds(ours)).value == false);
    CHECK(other.bytes() == before);
    r.in.put(one);
    REQUIRE(r.append("third\n").ok());
    const std::string all = loaded(one, ours);
    CHECK(all == "first\nthird\n" || all == "first\nsecond\nthird\n");
  }
}

TEST_CASE("the only partition with the file system is taken, and a PC's start-up one is not") {
  const part parts[] = {{pt::type_guid::efi_system, "EFI", true},
                        {pt::type_guid::linux_data, "root", false},
                        {pt::type_guid::basic_data, "data", true}};
  card one = divided(parts);
  const auto before = one.bytes();
  rig r(&one);
  REQUIRE(r.append("1\n").ok());
  CHECK(loaded(one, ours) == "1\n");
  // Nothing outside of the third partition has changed.
  const auto after = one.bytes();
  const std::size_t from = (2048 + 2 * 4096) * 512, to = from + 4096 * 512;
  CHECK(std::equal(before.begin(), before.begin() + from, after.begin()));
  CHECK(std::equal(before.begin() + to, before.end(), after.begin() + to));
  bare_volume v(one, 2048 + 2 * 4096, 4096);
  REQUIRE(v.mount());
  CHECK_EQ(v.names().size(), 1u);
}

TEST_CASE("two partitions that fit are refused until one is named") {
  const part parts[] = {{pt::type_guid::basic_data, "music", true},
                        {pt::type_guid::basic_data, "data", true}};
  card one = divided(parts);
  const auto before = one.bytes();
  rig r(&one);
  const auto lost = r.append("1\n");
  CHECK(lost.is(drive_error::which_partition));
  CHECK(lost.kind == thrown::invalid_argument);
  CHECK(run(r.in, r.on.erase_and_format()).is(drive_error::which_partition));
  rig wrong(&one, {.partition = u"dat"});
  CHECK(wrong.append("1\n").is(drive_error::no_such_partition));
  CHECK(run(wrong.in, wrong.on.erase_and_format()).is(drive_error::no_such_partition));
  CHECK(one.bytes() == before);

  rig named(&one, {.partition = u"data"});
  REQUIRE(named.append("1\n").ok());
  CHECK(loaded(one, ours, {.partition = u"data"}) == "1\n");
  CHECK(loaded(one, ours, {.partition = u"music"}) == "(none)");
}

TEST_CASE("a name that two partitions have is refused") {
  const part parts[] = {{pt::type_guid::basic_data, "data", true},
                        {pt::type_guid::basic_data, "data", true}};
  card one = divided(parts);
  rig r(&one, {.partition = u"data"});
  CHECK(r.append("1\n").is(drive_error::which_partition));
}

TEST_CASE("more partitions than a drive looks at are refused, unless none can be meant") {
  std::vector<part> parts(17, part{pt::type_guid::basic_data, "x", false});
  parts[3] = {pt::type_guid::basic_data, "data", true};
  card one = divided(parts);
  CHECK(rig(&one).append("1\n").is(drive_error::which_partition));
  CHECK(rig(&one, {.partition = u"data"}).append("1\n").is(drive_error::which_partition));
  CHECK(rig(&one, {.partition = u"none"}).append("1\n").is(drive_error::no_such_partition));
}

TEST_CASE("an MBR's partition is taken, and has no name") {
  card one(2048 + 4096 + 4096);
  bare_volume v(one, 2048, 4096);
  v.format();
  const pt::mbr_entry entries[] = {{.type = 0x0c, .first = 2048, .count = 4096},
                                   {.type = 0xef, .first = 2048 + 4096, .count = 4096}};
  REQUIRE(pt::build_mbr(std::span(v.bytes).first(512), entries, 7));
  card with(v.bytes);
  CHECK(rig(&with).append("1\n").ok());
  CHECK(loaded(with, ours) == "1\n");
  CHECK(rig(&with, {.partition = u"data"}).append("1\n").is(drive_error::no_such_partition));
}

TEST_CASE("a volume on the whole disk has no partition name") {
  card one = made();
  CHECK(rig(&one, {.partition = u"data"}).append("1\n").is(drive_error::no_such_partition));
}

TEST_CASE("a table whose first copy is damaged is refused") {
  const part parts[] = {{pt::type_guid::basic_data, "data", true}};
  card one = divided(parts);
  auto bytes = one.bytes();
  bytes[512 + 60] ^= std::byte{1}; // in the first header
  card damaged(bytes);
  const auto lost = rig(&damaged).append("1\n");
  CHECK(lost.is(drive_error::first_copy_damaged));
  CHECK(lost.kind == thrown::malformed_data);
  CHECK(damaged.bytes() == bytes);

  bytes[bytes.size() - 512 + 60] ^= std::byte{1}; // and the second
  card gone(bytes);
  const auto both = rig(&gone).append("1\n");
  CHECK(both.is(pt::error::bad_crc));
  CHECK(both.kind == thrown::malformed_data);
  CHECK(gone.bytes() == bytes);
}

TEST_CASE("a disk without the volume says what is on it, and nothing is written") {
  struct {
    drive_error want;
    void (*make)(std::vector<std::byte>&);
  } const disks[] = {
      {drive_error::nothing_known, [](std::vector<std::byte>&) {}},
      {drive_error::other_contents, [](std::vector<std::byte>& b) { b[700] = std::byte{1}; }},
      {drive_error::empty_table,
       [](std::vector<std::byte>& b) {
         b[510] = std::byte{0x55};
         b[511] = std::byte{0xaa};
       }},
      {drive_error::other_ntfs,
       [](std::vector<std::byte>& b) {
         b[0] = std::byte{0xe9};
         std::memcpy(b.data() + 3, "NTFS    ", 8);
         b[510] = std::byte{0x55};
         b[511] = std::byte{0xaa};
       }},
#if defined(DRIVE_TESTS_EXFAT)
      {drive_error::other_fat,
       [](std::vector<std::byte>& b) {
         b[0] = std::byte{0xe9};
         b[12] = std::byte{2}; // sectors of 512 bytes, one a cluster, one reserved, two FATs
         b[13] = b[14] = std::byte{1};
         b[16] = std::byte{2};
         b[21] = std::byte{0xf8};
         b[510] = std::byte{0x55};
         b[511] = std::byte{0xaa};
       }},
#else
      {drive_error::other_exfat,
       [](std::vector<std::byte>& b) {
         b[0] = std::byte{0xe9};
         std::memcpy(b.data() + 3, "EXFAT   ", 8);
         b[510] = std::byte{0x55};
         b[511] = std::byte{0xaa};
       }},
#endif
      {drive_error::other_partitions,
       [](std::vector<std::byte>& b) {
         const pt::mbr_entry entry{.type = 0x83, .first = 2048, .count = 1024};
         REQUIRE(pt::build_mbr(std::span(b).first(512), {&entry, 1}, 7));
       }},
      {drive_error::lost_table,
       [](std::vector<std::byte>& b) {
         const pt::gpt_spec spec{.type = pt::type_guid::basic_data, .first = 2048, .last = 3000};
         pt::guid disk{};
         disk.bytes[0] = 9;
         REQUIRE(pt::build_gpt(b, 512, disk, {&spec, 1}));
         std::fill_n(b.begin(), 512, std::byte{0});
       }},
  };
  for (const auto& disk : disks) {
    std::vector<std::byte> bytes(4096 * 512);
    disk.make(bytes);
    card one(bytes);
    rig r(&one);
    const auto lost = r.append("1\n");
    CHECK(lost.is(disk.want));
    CHECK_EQ(lost.text, std::string(describe(disk.want)));
    CHECK(run(r.in, r.on.repair()).is(disk.want));
    CHECK(!run(r.in, r.on.load(ours, std::span<char>{})).ok());
    CHECK(run(r.in, r.on.holds(ours)).value == false);
    CHECK_EQ(r.in.changes(), 0u);
    CHECK(one.bytes() == bytes);
    // And a person may have it erased; where partitions are or were, or something that nobody
    // knows, only by saying so.
    if (disk.want == drive_error::other_partitions || disk.want == drive_error::lost_table) {
      CHECK(run(r.in, r.on.erase_and_format()).is(disk.want));
      CHECK(one.bytes() == bytes);
      CHECK(run(r.in, r.on.erase_whole_disk()).ok());
    } else if (disk.want == drive_error::nothing_known || disk.want == drive_error::empty_table) {
      CHECK(run(r.in, r.on.erase_and_format()).ok());
    } else { // the volumes here are only a first block
      CHECK(run(r.in, r.on.erase_and_format()).is(drive_error::may_hold_files));
      CHECK(one.bytes() == bytes);
      CHECK(run(r.in, r.on.erase_whole_disk()).ok());
    }
    CHECK(r.append("1\n").ok());
  }
}

TEST_CASE("a volume's start that cannot be one is the volume's own error") {
  card one = made();
  auto bytes = one.bytes();
  if (kit::is_exfat) {
    for (const std::size_t block : {0, 12})
      bytes[block * 512 + 110] = std::byte{3}; // the number of FATs, in both boot regions
  } else {
    bytes[17] = bytes[18] = std::byte{0}; // no first directory
    bytes[22] = bytes[23] = std::byte{0}; // and no table
  }
  card damaged(bytes);
  CHECK(rig(&damaged).append("1\n").is(kit::system::no_volume));
  CHECK(damaged.bytes() == bytes);
}

TEST_CASE("a marked volume that is not shown to be ours is not touched") {
  const card one = marked(made());
  for (const drive::options how : {drive::options{.ours = ours}, drive::options{}}) {
    card copy(one.bytes());
    rig r(&copy, how);
    const auto lost = r.append("1\n");
    CHECK(lost.is(drive_error::needs_repair));
    CHECK(lost.kind == thrown::state_conflict);
    CHECK(run(r.in, r.on.open()).is(drive_error::needs_repair));
    CHECK(!r.on.is_open());
    CHECK(!r.on.last_repair());
    // It can be read, and that writes nothing either.
    std::array<char, 16> memory;
    CHECK(text_of(*run(r.in, r.on.load("/other.txt", memory)).value) == "other");
    CHECK_EQ(r.in.changes(), 0u);
    CHECK(copy.bytes() == one.bytes());

    // A person says that it is theirs.
    REQUIRE(run(r.in, r.on.repair()).ok());
    CHECK(r.on.last_repair().has_value());
    CHECK(!r.on.last_repair()); // once
    CHECK(!r.on.is_open());
    CHECK(r.append("1\n").ok());
    CHECK(loaded(copy, "/other.txt") == "other");
  }
}

TEST_CASE("a marked volume with our file on it is repaired without a question") {
  for (const std::string_view shows : {ours, std::string_view("/station-7.csv.1A2B3C4D.new")}) {
    card one = made();
    {
      bare_volume v(one);
      REQUIRE(v.mount());
      v.put(shows, "1\n");
      one.media = one.cache = v.bytes; // not unmounted
    }
    rig r(&one);
    REQUIRE(r.append("2\n").ok());
    CHECK(r.on.last_repair().has_value());
    REQUIRE(r.append("3\n").ok());
    CHECK(!r.on.last_repair()); // it was unmounted
    bare_volume after(one);
    REQUIRE(after.mount(true));
    CHECK_EQ(after.faults(), 0u);
  }
}

TEST_CASE("a directory of our file's name shows nothing") {
  card one = made();
  {
    bare_volume v(one);
    REQUIRE(v.mount());
    REQUIRE(run(v.dev, v.vol.mkdir(ours)).value->has_value());
    v.put("/x", "x");
    one.media = one.cache = v.bytes;
  }
  rig r(&one);
  CHECK(r.append("2\n", "/y").is(drive_error::needs_repair));
}

TEST_CASE("repair() of a sound volume finds nothing, on an open drive too") {
  card one = made();
  rig r(&one);
  REQUIRE(run(r.in, r.on.repair()).ok());
  auto report = r.on.last_repair();
  REQUIRE(report);
  CHECK(!report->changed());
  REQUIRE(run(r.in, r.on.open()).ok());
  REQUIRE(run(r.in, r.on.repair()).ok());
  CHECK(r.on.last_repair().has_value());
  CHECK(r.on.is_open());
  REQUIRE(run(r.in, r.on.close()).ok());
}

TEST_CASE("erase_and_format() erases the volume that is meant and leaves its neighbors") {
  const part parts[] = {{pt::type_guid::efi_system, "EFI", true},
                        {pt::type_guid::basic_data, "data", true}};
  card one = divided(parts);
  rig r(&one);
  REQUIRE(r.append("1\n").ok());
  const auto before = one.bytes();
  REQUIRE(run(r.in, r.on.erase_and_format({.label = "NEW"})).ok());
  CHECK(!r.on.is_open());
  const auto after = one.bytes();
  const std::size_t from = (2048 + 4096) * 512;
  CHECK(std::equal(before.begin(), before.begin() + from, after.begin()));
  CHECK(loaded(one, ours).empty()); // it is there and empty: the card is known
  bare_volume v(one, 2048 + 4096, 4096);
  REQUIRE(v.mount(true));
  CHECK_EQ(v.names().size(), 1u);
  CHECK_EQ(v.faults(), 0u);
}

TEST_CASE("erase_and_format() erases nothing when two fit, also behind a damaged first table") {
  const part parts[] = {{pt::type_guid::basic_data, "one", true},
                        {pt::type_guid::basic_data, "two", true}};
  auto bytes = divided(parts).bytes();
  for (const bool damaged : {false, true}) {
    if (damaged)
      bytes[512 + 60] ^= std::byte{1}; // in the first header
    card one(bytes);
    rig r(&one);
    CHECK(run(r.in, r.on.erase_and_format()).is(drive_error::which_partition));
    CHECK(one.bytes() == bytes);
  }
  const part alone[] = {{pt::type_guid::basic_data, "one", true}};
  bytes = divided(alone).bytes();
  bytes[512 + 60] ^= std::byte{1};
  card one(bytes);
  rig r(&one);
  CHECK(run(r.in, r.on.erase_and_format()).is(drive_error::first_copy_damaged));
  CHECK(one.bytes() == bytes);
  REQUIRE(run(r.in, r.on.erase_whole_disk({.label = "ALL"})).ok());
  bare_volume v(one); // on the whole disk
  CHECK(v.mount(true));
}

TEST_CASE("erase_and_format() takes a whole disk whose table has no partition, and no other") {
  card empty(divided({}).bytes());
  rig r(&empty);
  REQUIRE(run(r.in, r.on.erase_and_format()).ok());
  bare_volume v(empty);
  CHECK(v.mount(true));

  // A damaged table of the old kind may have had partitions.
  std::vector<std::byte> bytes(4096 * 512);
  const pt::mbr_entry past_the_end{.type = 0x83, .first = 2048, .count = 1u << 20};
  REQUIRE(pt::build_mbr(std::span(bytes).first(512), {&past_the_end, 1}, 7));
  card damaged(bytes);
  rig s(&damaged);
  CHECK(!run(s.in, s.on.erase_and_format()).ok());
  CHECK(damaged.bytes() == bytes);
  CHECK(run(s.in, s.on.erase_whole_disk()).ok());
  CHECK(s.append("1\n").ok());
}

TEST_CASE("erase_whole_disk() leaves nothing of the partitions, but not when one is named") {
  const part parts[] = {{pt::type_guid::basic_data, "one", true},
                        {pt::type_guid::basic_data, "two", true}};
  const card start = divided(parts);
  card named(start.bytes());
  rig n(&named, {.ours = ours, .partition = u"one"});
  CHECK(run(n.in, n.on.erase_whole_disk()).is(drive_error::no_such_partition));
  CHECK(named.bytes() == start.bytes());

  card one(start.bytes());
  rig r(&one);
  REQUIRE(run(r.in, r.on.erase_whole_disk()).ok());
  CHECK(!r.on.is_open());
  bare_volume v(one);
  REQUIRE(v.mount(true));
  CHECK_EQ(v.faults(), 0u);
  CHECK(r.append("1\n").ok());
  CHECK_EQ(loaded(one, ours), "1\n");
}

TEST_CASE("erase_and_format() on an open drive leaves it open, and without `ours` nothing on it") {
  card one = made();
  rig r(&one, {});
  REQUIRE(run(r.in, r.on.open()).ok());
  REQUIRE(run(r.in, r.on.erase_and_format()).ok());
  CHECK(r.on.is_open());
  REQUIRE(run(r.in, r.on.close()).ok());
  bare_volume v(one);
  REQUIRE(v.mount(true));
  CHECK(v.names().empty());
}

TEST_CASE("a disk that cannot be written says so, and is read") {
  card made_one = made();
  {
    rig r(&made_one);
    REQUIRE(r.append("1\n").ok());
  }
  card locked(made_one.bytes(), {.read_only = true});
  rig r(&locked);
  CHECK(r.append("2\n").is(kit::error::read_only));
  CHECK(run(r.in, r.on.erase_and_format()).is(kit::error::read_only));
  CHECK(loaded(locked, ours) == "1\n");
}

TEST_CASE("a drive opened for reading writes nothing until it is opened for writing") {
  card one = made();
  rig r(&one);
  REQUIRE(r.append("1\n").ok());
  const unsigned changes = r.in.changes();
  REQUIRE(run(r.in, r.on.open({.read_only = true})).ok());
  CHECK(r.on.volume().read_only());
  CHECK(r.append("2\n").is(kit::error::read_only));
  CHECK(r.on.is_open());
  REQUIRE(run(r.in, r.on.open({.read_only = true})).ok());
  CHECK_EQ(r.in.changes(), changes);
  REQUIRE(run(r.in, r.on.open()).ok());
  CHECK(!r.on.volume().read_only());
  REQUIRE(run(r.in, r.on.open({.read_only = true})).ok()); // it can be read already
  CHECK(r.append("3\n").ok());
  REQUIRE(run(r.in, r.on.close()).ok());
  CHECK(loaded(one, ours) == "1\n3\n");
}

TEST_CASE("volume() is of an open drive, and its handles end with the mount") {
  card one = made();
  rig r(&one);
  const auto closed = io::testing::caught_from([&] { (void)r.on.volume(); });
  CHECK(closed.kind == thrown::state_conflict);
  CHECK(closed.code == errc::closed);
  REQUIRE(run(r.in, r.on.open()).ok());
  auto file = run(r.in, r.on.volume().open("/x", {.create = true}));
  REQUIRE(file.value->has_value());
  REQUIRE(run(r.in, r.on.close()).ok());
  REQUIRE(run(r.in, r.on.open()).ok());
  std::array<std::byte, 8> memory;
  const auto read = run(r.in, r.on.volume().read(**file.value, 0, lease::borrow(memory)));
  CHECK(read.value->first == std::unexpected(kit::error::invalid_argument));
  r.on.forget();
  CHECK(!r.on.is_open());
}

TEST_CASE("close() says that what was written may be lost, and the drive is closed") {
  card one = made();
  rig r(&one);
  REQUIRE(run(r.in, r.on.open()).ok());
  auto file = run(r.in, r.on.volume().open("/x", {.create = true}));
  REQUIRE(file.value->has_value());
  r.in.flushes_fail = true;
  const auto lost = run(r.in, r.on.close());
  CHECK(lost.kind == thrown::io_failure);
  CHECK(!r.on.is_open());
}

TEST_CASE("forget() while a call runs panics") {
  card one = made();
  CHECK(vtr::testing::panics([&] {
    rig r(&one);
    outcome<nothing> out;
    bool done = false;
    (void)start_detached(watch(r.on.append(ours, "1\n"), out, done));
    r.on.forget();
  }));
}

TEST_CASE("a drive that is destroyed while a call runs or waits says so") {
  card one = made();
  for (const int calls : {0, 1, 2}) {
    const auto [died, text] = vtr::testing::panics_with([&] {
      slot in;
      in.put(&one);
      outcome<nothing> out[2];
      bool done[2]{};
      kit::drive<slot> on(in, {.ours = ours});
      for (int i = 0; i < calls; ++i)
        (void)start_detached(watch(on.append(ours, "1\n"), out[i], done[i]));
    });
    CHECK_EQ(died, calls != 0);
    CHECK_EQ(text.contains("a drive was destroyed while a call on it runs or waits"), calls != 0);
  }
}

TEST_CASE("a device that wants buffers at more than a page is refused") {
  card one(made().bytes(), {.buffer_alignment = 8192});
  rig r(&one);
  CHECK(r.append("1\n").is(drive_error::unsuitable_alignment));
}

TEST_CASE("a card with blocks of 4096 bytes works, and buffers start where it wants them") {
  card one(4096, {.block_size = 4096, .buffer_alignment = 4096});
  rig r(&one);
  REQUIRE(run(r.in, r.on.erase_and_format()).ok());
  alignas(4096) static std::array<std::byte, 8192> text{};
  text.fill(std::byte{'x'});
  REQUIRE(run(r.in, r.on.append(ours, text)).ok());
  CHECK_EQ(loaded(one, ours).size(), text.size());
}

#if defined(DRIVE_TESTS_EXFAT)
namespace {

// The volume's bytes, not unmounted, with a wrong time in the entry of `path`: so its checksum is
// wrong too, as after a torn write of it.
std::vector<std::byte> with_torn_entry(bare_volume& v, std::string_view path) {
  const auto entry = run(v.dev, v.vol.stat(path));
  REQUIRE(entry.value->has_value());
  const auto at = (*entry.value)->slots[0];
  std::vector<std::byte> bytes = v.bytes;
  bytes[at.lba * 512 + at.offset + 12] ^= std::byte{1};
  return bytes;
}

} // namespace

TEST_CASE(
    "a file whose entry is torn is read from a whole one beside it, else said to be corrupt") {
  card one = made();
  bare_volume v(one);
  REQUIRE(v.mount());
  v.put("/a.txt", "123456789");
  v.put("/a.txt.CBF43926.new", "123456789"); // the CRC-32's check value
  v.put("/b.txt", "old");
  v.put("/b.txt.CBF43926.new", "12345"); // not whole
  card first(with_torn_entry(v, "/a.txt"));
  CHECK(loaded(first, "/a.txt") == "123456789");
  card second(with_torn_entry(v, "/b.txt"));
  CHECK(loaded(second, "/b.txt") == describe(exfat::error::corrupt));
}

TEST_CASE("our file in a directory whose entry is torn does not show whose the volume is") {
  card one = made();
  bare_volume v(one);
  REQUIRE(v.mount());
  REQUIRE(run(v.dev, v.vol.mkdir("/logs")).value->has_value());
  v.put("/logs/ours.txt", "1\n");
  card torn(with_torn_entry(v, "/logs"));
  const auto before = torn.bytes();
  rig r(&torn, {.ours = "/logs/ours.txt"});
  CHECK(r.append("2\n").is(exfat::error::corrupt));
  CHECK(torn.bytes() == before);
}

TEST_CASE("our file shows whose the volume is also when its own entry is torn") {
  card one = made();
  std::vector<std::byte> bytes;
  {
    bare_volume v(one);
    REQUIRE(v.mount());
    v.put(ours, "1\n");
    bytes = with_torn_entry(v, ours);
  }
  card torn(bytes);
  rig r(&torn);
  CHECK(run(r.in, r.on.holds(ours)).value == true);
  CHECK(loaded(torn, ours) == describe(exfat::error::corrupt));
  CHECK_EQ(r.in.changes(), 0u);
  CHECK(rig(&torn, {.ours = "/another"}).append("2\n").is(drive_error::needs_repair));
  CHECK(torn.bytes() == bytes);
  REQUIRE(r.append("2\n").ok());
  const auto report = r.on.last_repair();
  REQUIRE(report);
  CHECK_EQ(report->notes, 1u);
  CHECK(loaded(torn, ours) == "1\n2\n");
}

TEST_CASE("a root directory that cannot be read shows nothing") {
  card one = marked(made());
  bare_volume v(one);
  REQUIRE(v.mount(true));
  const auto& shape = v.vol.geometry();
  auto bytes = one.bytes();
  // The root's chain goes on in a cluster that no volume has.
  const std::size_t at = shape.fat_offset * 512uz + shape.root_cluster * 4uz;
  bytes[at] = bytes[at + 1] = bytes[at + 2] = std::byte{0xf0};
  bytes[at + 3] = std::byte{0};
  card damaged(bytes);
  rig r(&damaged);
  CHECK(r.append("1\n").is(drive_error::beyond_repair));
  CHECK(run(r.in, r.on.holds(ours)).value == false);
  CHECK(damaged.bytes() == bytes);
}

TEST_CASE("repair() tells what it changed on a volume that is damaged and not marked") {
  card one = made();
  std::vector<std::byte> bytes = one.bytes();
  {
    bare_volume v(one);
    REQUIRE(v.mount(true));
    const auto& shape = v.vol.geometry();
    // The root directory is a cluster that the bitmap calls free. The bitmap begins in cluster 2.
    const std::uint32_t bit = shape.root_cluster - 2;
    bytes[shape.cluster_sector(2) * 512 + bit / 8] &= ~(std::byte{1} << bit % 8);
  }
  card damaged(bytes);
  rig r(&damaged);
  CHECK(r.append("1\n").is(drive_error::needs_repair));
  CHECK(damaged.bytes() == bytes);
  REQUIRE(run(r.in, r.on.repair()).ok());
  const auto report = r.on.last_repair();
  REQUIRE(report);
  CHECK_EQ(report->bits_set, 1u);
  CHECK(r.append("1\n").ok());
}

TEST_CASE("a partition whose first boot region is damaged is taken, and not free space") {
  const part parts[] = {{pt::type_guid::basic_data, "data", true}};
  auto bytes = divided(parts).bytes();
  bytes[2048 * 512 + 110] = std::byte{3}; // the number of FATs
  card one(bytes);
  rig r(&one);
  // The second one speaks of the volume, and may be old: only who asks for it by name gets it.
  CHECK(run(r.in, r.on.holds(ours)).is(drive_error::first_block_lost));
  CHECK(r.append("1\n").is(drive_error::first_block_lost));
  CHECK(run(r.in, r.on.repair()).is(drive_error::first_block_lost));
  CHECK(run(r.in, r.on.repair_from_copies()).is(drive_error::first_block_lost));
  REQUIRE(run(r.in, r.on.open_from_copies()).ok());
  CHECK(run(r.in, r.on.repair_from_copies()).is(drive_error::first_block_lost));
  CHECK(!r.on.is_open());
  CHECK(one.bytes() == bytes);

  bytes[2060 * 512 + 110] = std::byte{3}; // and in the second region
  card both(bytes);
  CHECK(rig(&both).append("1\n").is(exfat::error::not_exfat));
  CHECK(both.bytes() == bytes);
}
#endif
