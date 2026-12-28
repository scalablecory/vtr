// What a second copy must never do. FAT32 has two tables and two boot sectors, and a sector that
// cannot be read may have its bytes in the other one. That one can be old, or not know what the
// first one said: to read from it is a help, to write because of it can cost every file. Each case
// says what must be on the card afterwards, whatever the volume answered on the way.
#include "harness.hpp"

#include <cstdio>
#include <span>
#include <vector>

namespace {
using namespace vtr;
using namespace vtr::fat::testing;
using block::block_health;

template <class F>
fat::result<fat::check_report> repair(F& f, fat::repair_report* out = nullptr) {
  std::vector<std::uint64_t> bits(fat::repair_bitmap_words(f.vol.geometry()));
  return wait(f.drive.dev, fat::repair(f.vol, std::span(bits), out));
}

std::vector<std::byte> film() { return pattern(7, 100 * 512); }
std::vector<std::byte> note() { return pattern(8, 3 * 512); }

fat::layout layout_of(const std::vector<std::byte>& card) {
  return fat::parse_boot_sector(card, 512, card.size() / 512).value();
}
std::span<std::byte> table(std::vector<std::byte>& card, unsigned number) {
  const fat::layout on = layout_of(card);
  return std::span(card).subspan(std::size_t{on.reserved + number * on.fat_sectors} * 512,
                                 std::size_t{on.fat_sectors} * 512);
}

// A card with FAT32, a film and a note, unmounted; and one that is only formatted.
std::vector<std::byte> empty_card() {
  disk d(fat32_blocks, false);
  REQUIRE(format(d, fat32_options()));
  return d.media;
}
std::vector<std::byte> card_with_files() {
  disk d(empty_card(), false);
  fs<> f(d);
  REQUIRE(f.mount());
  REQUIRE(f.put("/film.bin", film()));
  REQUIRE(f.put("/note.txt", note()));
  REQUIRE(f.mkdir("/more"));
  REQUIRE(f.unmount());
  return d.media;
}

void expect_files(const std::vector<std::byte>& card) {
  disk d(card, false);
  fs<> f(d);
  REQUIRE(f.mount({.read_only = true}));
  CHECK(same(f.get("/film.bin"), film()));
  CHECK(same(f.get("/note.txt"), note()));
}

// Everything that a program does with a card that it finds damaged.
void use(disk& d) {
  fs<> f(d);
  if (!f.mount())
    return;
  if (f.vol.needs_repair())
    (void)repair(f);
  (void)f.put("/new.txt", pattern(9, 700));
  (void)f.unmount();
}

// Reads the film on a card that is only read: its bytes, or an error, and never others.
void expect_no_other_bytes(disk& d) {
  fs<> f(d);
  if (!f.mount({.read_only = true}))
    return;
  const auto got = f.get("/film.bin");
  CHECK(!got || same(got, film()));
}

} // namespace

// Another system kept one table only, so the second one is as the format left it.
TEST_CASE("fat copies: an old second table is not written over a first one that failed once") {
  std::vector<std::byte> card = card_with_files(), fresh = empty_card();
  std::ranges::copy(table(fresh, 1), table(card, 1).begin());
  disk d(card, false);
  {
    fs<> f(d);
    d.dev.fail_reads(layout_of(card).reserved, 1);
    const bool mounted = f.mount().has_value();
    d.dev.fail_reads(0, 0); // the card reads all of it again
    if (mounted) {
      if (f.vol.needs_repair())
        (void)repair(f);
      (void)f.unmount();
    }
  }
  expect_files(d.media);
  use(d);
  expect_files(d.media);
}

TEST_CASE("fat copies: nor over one whose sector stays lost") {
  std::vector<std::byte> card = card_with_files(), fresh = empty_card();
  std::ranges::copy(table(fresh, 1), table(card, 1).begin());
  disk d(card, false);
  std::vector<block_health> health(fat32_blocks, block_health::sound);
  d.dev.torn_blocks_fail(health);
  health[layout_of(card).reserved] = block_health::unreadable;
  expect_no_other_bytes(d);
  use(d);
  // Nobody has written it, so whoever can read the card with better tools finds it there.
  CHECK(health[layout_of(card).reserved] == block_health::unreadable);
  expect_files(d.media);
}

// A PC was writing to the card when it was pulled out, so the card says that it is in use, as after
// a cut of ours. The PC had moved the film's second half (a defragmenter does), and one sector of
// the second table does not know it yet. Another sector of the first table is lost.
TEST_CASE("fat copies: a card that a PC was writing keeps the table that the PC wrote last") {
  std::vector<std::byte> card = card_with_files();
  const fat::layout on = layout_of(card);
  std::uint32_t first = 0;
  {
    disk d(card, false);
    fs<> f(d);
    REQUIRE(f.mount({.read_only = true}));
    first = f.stat("/film.bin")->first_cluster;
  }
  const std::uint32_t entries = 128, half = first + 50, now = 3 * entries;
  REQUIRE(first + 100 < entries && first == 0 + first);
  const auto entry = [&](unsigned number, std::uint32_t cluster) {
    return table(card, number).data() + std::size_t{cluster} * 4;
  };
  // Both tables have the film's second half at its new place, and the first one the link to it.
  for (const unsigned number : {0u, 1u})
    for (std::uint32_t i = 0; i < 50; ++i)
      store_le32(entry(number, now + i), i == 49 ? 0x0fffffff : now + i + 1);
  store_le32(entry(0, half - 1), now);
  for (std::uint32_t i = 0; i < 50; ++i)
    std::copy_n(card.begin() + static_cast<std::ptrdiff_t>(on.cluster_sector(half + i) * 512), 512,
                card.begin() + static_cast<std::ptrdiff_t>(on.cluster_sector(now + i) * 512));
  // The film's old clusters are a new photo's by now, whose entry was not written any more.
  for (std::uint32_t i = 0; i < 50; ++i)
    std::fill_n(card.begin() + static_cast<std::ptrdiff_t>(on.cluster_sector(half + i) * 512), 512,
                std::byte{0x55});
  for (const unsigned number : {0u, 1u}) // "in use": FAT[1] without its clean bit
    store_le32(entry(number, 1), load_le32(entry(number, 1)) & ~0x08000000u);
  expect_files(card);

  for (const std::uint32_t lost : {3u, 5u}) { // with links of the film in it, and with none
    disk d(card, false);
    std::vector<block_health> health(fat32_blocks, block_health::sound);
    d.dev.torn_blocks_fail(health);
    health[on.reserved + lost] = block_health::unreadable;
    expect_no_other_bytes(d);
    use(d);
    CHECK(load_le32(d.media.data() + std::size_t{on.reserved} * 512 + (half - 1) * 4) == now);
    health[on.reserved + lost] = block_health::sound;
    expect_files(d.media);
  }
}

// The first table's first sector is lost, with the places of both files. The second table stands
// for it when everything else is as a cut of a sync leaves it; one thing that no cut leaves, and
// nothing is written.
TEST_CASE("fat copies: the second table is taken when all is as a cut leaves it, and only then") {
  const std::vector<std::byte> card = [] {
    std::vector<std::byte> bytes = card_with_files();
    for (const unsigned number : {0u, 1u}) {
      std::byte* const mark = table(bytes, number).data() + 4;
      store_le32(mark, load_le32(mark) & ~0x08000000u); // in use when the power went
    }
    return bytes;
  }();
  struct damage {
    const char* what;
    bool taken;
    void (*make)(std::vector<std::byte>&, std::vector<block_health>&);
  };
  using bytes_of = std::vector<std::byte>&;
  using health_of = std::vector<block_health>&;
  static constexpr std::uint32_t far = 700; // a cluster of no file, in the sixth sector
  static const auto entry = [](bytes_of bytes, unsigned number, std::uint32_t cluster) {
    return table(bytes, number).data() + std::size_t{cluster} * 4;
  };
  // The last cluster of the chain that `from` is in: the film, the note and a directory follow
  // each other.
  static const auto end_from = [](bytes_of bytes, std::uint32_t from) {
    while ((load_le32(entry(bytes, 1, from)) & 0x0fffffff) < 0x0ffffff8)
      ++from;
    return from;
  };
  const damage all[] = {
      {"nothing else", true, [](bytes_of, health_of) {}},
      {"clusters taken by the sync that was cut, in 15 sectors", true,
       [](bytes_of bytes, health_of) {
         for (std::uint32_t i = 1; i <= 15; ++i)
           store_le32(entry(bytes, 0, i * 128), 0x0fffffff);
       }},
      {"more sectors than one sync writes", false,
       [](bytes_of bytes, health_of) {
         for (std::uint32_t i = 1; i <= 16; ++i)
           store_le32(entry(bytes, 0, i * 128), 0x0fffffff);
       }},
      {"a difference, and a second table that was put away", false,
       [](bytes_of bytes, health_of) {
         store_le32(entry(bytes, 0, far), 0x0fffffff);
         store_le32(entry(bytes, 1, 1), load_le32(entry(bytes, 1, 1)) | 0x08000000u);
       }},
      {"a cluster that leads to another one than before", false,
       [](bytes_of bytes, health_of) {
         store_le32(entry(bytes, 0, far), far + 1);
         store_le32(entry(bytes, 1, far), far + 2);
       }},
      {"a sector of the second table that is lost too", false,
       [](bytes_of bytes, health_of health) {
         const fat::layout on = layout_of(bytes);
         health[on.reserved + on.fat_sectors + 5] = block_health::unreadable;
       }},
      {"a file that is shorter by the second table", false,
       [](bytes_of bytes, health_of) { store_le32(entry(bytes, 1, 50), 0x0fffffff); }},
      {"a file that runs into another one", false,
       [](bytes_of bytes, health_of) {
         const std::uint32_t last = end_from(bytes, 100); // the note begins behind the film
         store_le32(entry(bytes, 1, last), last + 1);
       }},
      {"a file that runs into a directory", false,
       [](bytes_of bytes, health_of) {
         const std::uint32_t last = end_from(bytes, end_from(bytes, 100) + 1);
         store_le32(entry(bytes, 1, last), last + 1);
       }},
      {"a directory whose cluster is free by the second table", false,
       [](bytes_of bytes, health_of) {
         const std::uint32_t last = end_from(bytes, end_from(bytes, 100) + 1);
         store_le32(entry(bytes, 1, last + 1), 0);
       }},
      {"a file whose clusters are free by the second table", false,
       [](bytes_of bytes, health_of) { store_le32(entry(bytes, 1, 50), 0); }},
  };
  for (const damage& one : all) {
    std::vector<std::byte> bytes = card;
    std::vector<block_health> health(fat32_blocks, block_health::sound);
    one.make(bytes, health);
    disk d(bytes, false);
    const std::uint32_t lost = layout_of(bytes).reserved;
    health[lost] = block_health::unreadable;
    d.dev.torn_blocks_fail(health);
    fs<> f(d);
    REQUIRE(f.mount());
    const auto before = d.media;
    const auto mended = repair(f);
    if (mended.has_value() != one.taken)
      std::printf("%s\n", one.what);
    CHECK_EQ(mended.has_value(), one.taken);
    if (one.taken) {
      CHECK(health[lost] == block_health::sound);
      REQUIRE(f.unmount());
      expect_files(d.media);
      continue;
    }
    REQUIRE(!mended);
    CHECK(mended.error() == fat::error::reads_copy);
    CHECK(f.put("/new.txt", note()).error() == fat::error::reads_copy);
    CHECK(d.media == before);
    // The film is not given either, and a check says why; a program can ask for it by its copy.
    CHECK(f.get("/film.bin").error() == fat::error::reads_copy);
    std::vector<std::uint64_t> bits(fat::check_bitmap_words(f.vol.geometry()));
    CHECK(wait(d.dev, fat::check(f.vol, std::span(bits))).error() == fat::error::reads_copy);
    REQUIRE(f.unmount());
    CHECK(d.media == before);
  }
}

// The proof reads the volume once more: who has not asked for a repair can leave it out.
TEST_CASE("fat copies: over the size that the caller gives, a lost sector is not mended") {
  std::vector<std::byte> card = card_with_files();
  for (const unsigned number : {0u, 1u}) {
    std::byte* const mark = table(card, number).data() + 4;
    store_le32(mark, load_le32(mark) & ~0x08000000u); // in use when the power went
  }
  const fat::layout on = layout_of(card);
  for (const bool fits : {false, true}) {
    disk d(card, false);
    std::vector<block_health> health(card.size() / 512);
    health[on.reserved + 1] = block_health::unreadable;
    d.dev.torn_blocks_fail(health);
    fs<> f(d);
    REQUIRE(f.mount());
    const std::vector<std::byte> before = d.media;
    std::vector<std::uint64_t> bits(fat::repair_bitmap_words(f.vol.geometry()));
    const auto got = wait(f.drive.dev, fat::repair(f.vol, std::span(bits), nullptr,
                                                   on.cluster_count - (fits ? 0 : 1)));
    CHECK_EQ(got.has_value(), fits);
    if (!fits) {
      REQUIRE(!got);
      CHECK(got.error() == fat::error::reads_copy);
      CHECK(d.media == before);
    }
  }
}

// BPB_ExtFlags can say that one table alone is kept, and which. The copy of the boot sector is as
// the format left it, and says that both are.
TEST_CASE("fat copies: the copy of the boot sector does not know which table is in use") {
  std::vector<std::byte> card = card_with_files(), fresh = empty_card();
  std::ranges::copy(table(fresh, 1), table(card, 0).begin());
  card[40] = std::byte{0x81}; // one table, the second
  expect_files(card);
  disk d(card, false);
  std::vector<block_health> health(fat32_blocks, block_health::sound);
  d.dev.torn_blocks_fail(health);
  health[0] = block_health::unreadable;
  expect_no_other_bytes(d);
  use(d);
  CHECK(std::ranges::equal(table(d.media, 1), table(card, 1)));

  // Asked for by name, the boot sector is written over two equal tables only. Here one has a
  // cluster more, as after a cut; which of them is the volume's, nobody knows.
  std::ranges::copy(table(card, 1), table(card, 0).begin());
  for (const unsigned number : {0u, 1u}) {
    std::byte* const mark = table(card, number).data() + 4;
    store_le32(mark, load_le32(mark) & ~0x08000000u);
  }
  store_le32(table(card, 0).data() + std::size_t{700} * 4, 0x0fffffff);
  std::ranges::copy(card, d.media.begin());
  fs<> f(d);
  const auto mended = f.repair_from_copies();
  REQUIRE(!mended);
  CHECK(mended.error() == fat::error::reads_copy);
  CHECK(!f.vol.mounted());
  CHECK(d.media == card);
}

// The sector takes no write either. Nothing else that the repair would have done is done then.
TEST_CASE("fat copies: a repair that cannot write the lost sector again changes nothing") {
  std::vector<std::byte> card = card_with_files();
  const fat::layout on = layout_of(card);
  for (const unsigned number : {0u, 1u}) {
    std::byte* const mark = table(card, number).data() + 4;
    store_le32(mark, load_le32(mark) & ~0x08000000u);
  }
  // Something to repair: a part of a long name that belongs to no file, behind the last entry.
  std::byte* slot = card.data() + on.cluster_sector(on.root_cluster) * 512;
  while (*slot != std::byte{0})
    slot += 32;
  std::fill_n(slot, 32, std::byte{0xff});
  slot[0] = std::byte{0x41};
  slot[11] = std::byte{0x0f};
  slot[12] = slot[26] = slot[27] = std::byte{0};
  for (const bool bad : {true, false}) {
    disk d(card, false);
    if (bad)
      d.dev.fail_reads(on.reserved + 5, 1); // the places of no file
    fs<> f(d);
    REQUIRE(f.mount());
    const auto mended = repair(f);
    CHECK_EQ(mended.has_value(), !bad);
    CHECK_EQ(d.media == card, bad);
    REQUIRE(f.unmount());
  }
}

// A program holds the card mounted. Somebody takes it to a PC, which adds a photo, and puts it
// back. The reader fails the first request after that, and goes on.
TEST_CASE("fat copies: a read that fails while the volume is written to is told, not tried again") {
  const auto photo = pattern(77, 40 * 512);
  for (unsigned reads = 0; reads < 12; ++reads) {
    disk d(empty_card(), false);
    fs<small_vol> f(d);
    REQUIRE(f.mount());
    REQUIRE(f.put("/film.bin", film()));
    REQUIRE(f.put("/filler.bin", pattern(3, 60 * 512)));
    auto log = f.open("/log.txt", {.create = true});
    REQUIRE(log);
    REQUIRE(f.write(*log, 0, pattern(1, 512)));
    REQUIRE(f.sync());
    // What the volume has in its memory then differs from run to run.
    auto part = f.open("/film.bin", {.write = false});
    REQUIRE(part);
    for (std::uint64_t at = 0; at < reads; ++at)
      REQUIRE(f.read(*part, at * 512 + 1, 100));
    REQUIRE(f.stat("/log.txt"));
    {
      disk pc(d.media, false);
      fs<> w(pc);
      REQUIRE(w.mount());
      REQUIRE(repair(w));
      REQUIRE(w.put("/photo.jpg", photo));
      REQUIRE(w.unmount());
      std::ranges::copy(pc.media, d.media.begin());
    }
    d.dev.fail_next(1);
    const auto wrote = f.write(*log, 512, pattern(2, 20 * 512));
    if (wrote) {
      (void)f.sync();
      (void)f.unmount();
    } else {
      f.vol.abandon(); // the program is told, and lets go of the card
    }
    CHECK(!wrote);
    fs<> look(d);
    REQUIRE(look.mount({.read_only = true}));
    CHECK(same(look.get("/photo.jpg"), photo));
  }
}

// A cut has torn the second table's first sector, and nobody noticed. The next start writes the
// mark into the first table's, and is cut there.
TEST_CASE("fat copies: two power cuts one after the other do not take both tables") {
  const std::vector<std::byte> card = card_with_files();
  const fat::layout on = layout_of(card);
  for (std::uint64_t at = 1; at <= 5; ++at)
    for (std::uint64_t seed = 1; seed <= 8; ++seed) {
      disk d(card);
      std::vector<block_health> health(fat32_blocks, block_health::sound);
      d.dev.torn_blocks_fail(health);
      health[on.reserved + on.fat_sectors] = block_health::unreadable;
      d.dev.cut_power_after_writes(at, {.seed = seed});
      {
        fs<> f(d);
        if (f.mount() && f.vol.needs_repair())
          (void)repair(f);
        f.vol.abandon();
      }
      if (d.dev.powered())
        d.dev.power_cut({.seed = seed});
      d.dev.power_on();
      expect_files(d.media);
      fs<> f(d);
      REQUIRE(f.mount());
      if (f.vol.needs_repair())
        REQUIRE(repair(f));
      CHECK(same(f.get("/film.bin"), film()));
      REQUIRE(f.unmount());
    }
}

// The card asks for a repair, and the program asks the person. They take the card to a PC first,
// which formats it, and say yes when it is back.
TEST_CASE("fat copies: a repair writes nothing to a card that was formatted since the mount") {
  using type = fat::format_options::type_choice;
  // With another shape, and with the same one, where only the volume's number is new.
  const fat::format_options formats[] = {
      {.type = type::fat16, .sectors_per_cluster = 8, .label = "PC"},
      {.type = type::fat32, .sectors_per_cluster = 1, .volume_id = 77}};
  for (unsigned round = 0; round < 8; ++round) {
    const unsigned failing = round % 4;
    disk d(empty_card(), false);
    {
      fs<> f(d);
      REQUIRE(f.mount());
      REQUIRE(f.put("/log.txt", pattern(1, 5000)));
      REQUIRE(f.sync());
      f.vol.abandon(); // the power goes
    }
    fs<> f(d);
    REQUIRE(f.mount());
    REQUIRE(f.vol.needs_repair());
    {
      disk pc(d.media, false);
      REQUIRE(format(pc, formats[round / 4]));
      fs<> w(pc);
      REQUIRE(w.mount());
      REQUIRE(w.put("/photo.jpg", pattern(77, 300 * 512)));
      REQUIRE(w.unmount());
      std::ranges::copy(pc.media, d.media.begin());
    }
    const std::vector<std::byte> before = d.media;
    d.dev.fail_next(failing);
    CHECK(!repair(f));
    f.vol.abandon();
    CHECK(d.media == before);
  }
}

// The root goes on in a sector that the first table has lost, and the second table is old there.
TEST_CASE("fat copies: a volume that is opened by its copies takes no write") {
  disk d(empty_card(), false);
  const std::uint32_t lost = layout_of(d.media).reserved + 1;
  const std::uint32_t copy = lost + layout_of(d.media).fat_sectors;
  std::vector<std::byte> old(512);
  {
    fs<> f(d);
    REQUIRE(f.mount());
    REQUIRE(f.put("/big.bin", pattern(3, 200 * 512))); // to behind cluster 128
    for (int i = 0; i < 30; ++i)
      REQUIRE(f.put("/a rather long file name number " + std::to_string(i), {}));
    REQUIRE(f.sync());
    std::copy_n(d.media.begin() + copy * 512, 512, old.begin());
    REQUIRE(f.put("/film.bin", film()));
    REQUIRE(f.unmount());
  }
  std::ranges::copy(old, d.media.begin() + copy * 512);
  std::vector<block_health> health(fat32_blocks, block_health::sound);
  health[lost] = block_health::unreadable;
  d.dev.torn_blocks_fail(health);
  const std::vector<std::byte> before = d.media;
  fs<> f(d);
  REQUIRE(f.mount_from_copies());
  CHECK(f.put("/new.bin", note()).error() == fat::error::read_only);
  CHECK(!f.vol.reads_copy()); // nothing has asked for the lost sector yet
  CHECK(!f.get("/film.bin")); // behind the root's part that the old copy knows
  CHECK(f.vol.reads_copy());
  REQUIRE(f.unmount());
  CHECK(d.media == before);
  CHECK(health[lost] == block_health::unreadable);
}

// The old volume's boot sector is lost, and its place is somebody else's by now.
TEST_CASE("fat copies: without sector 0 no file is given, a small one neither, unless asked for") {
  std::vector<std::byte> card;
  std::uint32_t at = 0;
  {
    disk d(empty_card(), false);
    fs<> f(d);
    REQUIRE(f.mount());
    REQUIRE(f.put("/small.txt", pattern(1, 400)));
    at = f.stat("/small.txt")->first_cluster;
    REQUIRE(f.unmount());
    card = d.media;
  }
  const fat::layout on = layout_of(card);
  for (const bool others : {false, true}) {
    disk d(card, false);
    if (others) {
      for (std::size_t i = std::size_t{on.reserved} * 512; i < on.root_start * 512; ++i)
        d.media[i] = static_cast<std::byte>(i * 31 >> 3);
      std::fill_n(d.media.begin() + static_cast<std::ptrdiff_t>(on.cluster_sector(at) * 512), 512,
                  std::byte{'X'});
    }
    std::vector<block_health> health(fat32_blocks, block_health::sound);
    health[0] = block_health::unreadable;
    d.dev.torn_blocks_fail(health);
    const std::vector<std::byte> before = d.media;
    fs<> f(d);
    for (const bool read_only : {true, false})
      CHECK(f.mount({.read_only = read_only}).error() == fat::error::reads_copy);
    REQUIRE(f.mount_from_copies());
    CHECK(f.vol.reads_copy());
    CHECK_EQ(same(f.get("/small.txt"), pattern(1, 400)), !others);
    REQUIRE(f.unmount());
    CHECK_EQ(f.repair_from_copies().has_value(), !others);
    CHECK(!others || d.media == before);
  }
}

// The second table has the film in another order in the sector that the first one has lost, and
// nothing else shows it. A person asked for the repair; they are told which file to look at.
TEST_CASE("fat copies: a repair names each file that only the second table could place") {
  std::vector<std::byte> card = card_with_files();
  const fat::layout on = layout_of(card);
  std::byte* const links = table(card, 1).data();
  store_le32(links + std::size_t{10} * 4, 12);
  store_le32(links + std::size_t{12} * 4, 11);
  store_le32(links + std::size_t{11} * 4, 13);
  for (const std::uint32_t lost : {0u, 1u}) { // with the film's links, and with none
    disk d(card, false);
    std::vector<block_health> health(fat32_blocks, block_health::sound);
    health[on.reserved + lost] = block_health::unreadable;
    d.dev.torn_blocks_fail(health);
    if (lost == 1) // the mount does not meet it; the last program was cut
      for (const std::uint32_t copy : {0u, on.fat_sectors}) {
        std::byte* const mark = d.media.data() + std::size_t{on.reserved + copy} * 512 + 4;
        store_le32(mark, load_le32(mark) & ~0x08000000u);
      }
    fs<> f(d);
    REQUIRE(f.mount());
    REQUIRE(f.vol.needs_repair());
    fat::repair_report told;
    const bool mended = repair(f, &told).has_value();
    if (lost == 1) { // the two orders are there to be seen
      CHECK(!mended);
      continue;
    }
    CHECK(mended);
    CHECK(!same(f.get("/film.bin"), film()));
    CHECK_EQ(told.files_by_copy, 3u); // the film, the note, and the directory
    CHECK(told.names_by_copy[0] ==
          fat::short_name{'F', 'I', 'L', 'M', '~', '1', ' ', ' ', 'B', 'I', 'N'});
    REQUIRE(f.unmount());
  }
}

// The mark says that the card was put away, so no cut of ours explains a second table that is
// older in one sector: a file is longer than it says, or clusters are in use that no file has.
TEST_CASE("fat copies: on a card that was put away the second table must be exact") {
  using bytes_of = std::vector<std::byte>&;
  struct difference {
    bool taken;
    void (*make)(bytes_of, const fat::layout&);
  };
  static const auto entry = [](bytes_of card, std::uint32_t cluster) {
    return table(card, 1).data() + std::size_t{cluster} * 4;
  };
  const difference all[] = {
      {true, [](bytes_of, const fat::layout&) {}},
      {false, [](bytes_of card, const fat::layout&) { store_le32(entry(card, 125), 0x0fffffff); }},
      {false, // the directory goes on
       [](bytes_of card, const fat::layout&) {
         std::uint32_t last = 126;
         while (load_le32(entry(card, last)) == 0)
           --last;
         store_le32(entry(card, last - 1), last + 1);
         store_le32(entry(card, last + 1), 0x0fffffff);
       }},
      {false, // FSInfo counted one more
       [](bytes_of card, const fat::layout& on) {
         std::byte* const free = card.data() + std::size_t{on.fsinfo_sector} * 512 + 488;
         store_le32(free, load_le32(free) + 1);
       }},
      {true, // nobody has counted
       [](bytes_of card, const fat::layout& on) {
         store_le32(card.data() + std::size_t{on.fsinfo_sector} * 512 + 488, 0xffffffff);
       }},
      {false, // nobody has counted, and a cluster is in use that no file has
       [](bytes_of card, const fat::layout& on) {
         store_le32(card.data() + std::size_t{on.fsinfo_sector} * 512 + 488, 0xffffffff);
         store_le32(entry(card, 125), 0x0fffffff);
       }},
      {false, // nor counted, and the film is longer than it says
       [](bytes_of card, const fat::layout& on) {
         store_le32(card.data() + std::size_t{on.fsinfo_sector} * 512 + 488, 0xffffffff);
         std::uint32_t last = 3;
         while (load_le32(entry(card, last)) == last + 1)
           ++last;
         store_le32(entry(card, last), 125);
         store_le32(entry(card, 125), 0x0fffffff);
       }},
  };
  for (const difference& one : all) {
    std::vector<std::byte> card = card_with_files();
    const fat::layout on = layout_of(card);
    one.make(card, on);
    disk d(card, false);
    std::vector<block_health> health(fat32_blocks, block_health::sound);
    health[on.reserved] = block_health::unreadable;
    d.dev.torn_blocks_fail(health);
    fs<> f(d);
    REQUIRE(f.mount());
    const auto mended = repair(f);
    CHECK_EQ(mended.has_value(), one.taken);
    if (!one.taken) {
      REQUIRE(!mended);
      CHECK(mended.error() == fat::error::reads_copy);
      CHECK(d.media == card);
    }
  }
}

// The mount marks both tables itself when the sector with the marks can be read. That is no sign of
// a cut, also not for a second repair, or one after the next mount.
TEST_CASE("fat copies: this mount's own mark does not make the second table good enough") {
  std::vector<std::byte> card = card_with_files();
  const fat::layout on = layout_of(card);
  std::byte* const unused = table(card, 1).data() + 255 * 4;
  REQUIRE(load_le32(unused) == 0);
  store_le32(unused, 0x0fffffff); // in use, and no file has it
  disk d(card, false);
  std::vector<block_health> health(fat32_blocks, block_health::sound);
  health[on.reserved + 1] = block_health::unreadable;
  d.dev.torn_blocks_fail(health);
  for (int mounts = 0; mounts < 2; ++mounts) {
    fs<> f(d);
    REQUIRE(f.mount());
    CHECK(!f.vol.needs_repair());
    for (int tries = 0; tries < 2; ++tries) {
      const auto mended = repair(f);
      REQUIRE(!mended);
      CHECK(mended.error() == fat::error::reads_copy);
    }
    CHECK(!f.put("/new.txt", note()));
    REQUIRE(f.unmount());
    CHECK(d.media == card);
  }
}

// The card was put away, and the next mount was cut between the marks of the two tables. A sector
// that no file needs was lost with it.
TEST_CASE("fat copies: a mark in one table alone does not keep the volume from its repair") {
  std::vector<std::byte> card = card_with_files();
  const fat::layout on = layout_of(card);
  std::byte* const mark = table(card, 0).data() + 4;
  store_le32(mark, load_le32(mark) & ~0x08000000u);
  disk d(card, false);
  std::vector<block_health> health(fat32_blocks, block_health::sound);
  health[on.reserved + 1] = block_health::unreadable;
  d.dev.torn_blocks_fail(health);
  fs<> f(d);
  REQUIRE(f.mount());
  REQUIRE(f.vol.needs_repair());
  CHECK(repair(f));
  CHECK(same(f.get("/film.bin"), film()));
  REQUIRE(f.unmount());
  CHECK(health[on.reserved + 1] == block_health::sound);
  expect_files(d.media);
}
