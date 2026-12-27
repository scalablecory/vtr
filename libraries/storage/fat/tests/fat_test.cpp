// fat: boot-sector parsing and refusals; format, mount and the file and directory
// operations on FAT12, FAT16 and FAT32 over the simulated block device; names (long names,
// generated short names, case-insensitive lookup); the error paths (no space with nothing
// changed, a failing device, read-only); the checker finding each kind of damage and
// repair fixing it; interop with mkfs.fat, fsck.fat and mtools when installed; the order
// of metadata writes. Crash consistency is fat_crash_test (fat_crash_test.cpp).
#include "harness.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <string>
#include <unistd.h>
#include <vector>

using namespace vtr;
using namespace vtr::fat::testing;

namespace {

std::span<const std::byte> text(const char* s) {
  return std::as_bytes(std::span(s, std::strlen(s)));
}

// The host tools, which ctest's PATH may not reach (/usr/sbin).
std::string tool(const char* name) {
  for (const char* dir : {"/usr/sbin/", "/sbin/", "/usr/bin/", "/bin/"}) {
    std::string p = std::string(dir) + name;
    if (::access(p.c_str(), X_OK) == 0)
      return p;
  }
  return {};
}
int sh(const std::string& cmd) {
  const int s = std::system(("MTOOLS_SKIP_CHECK=1 " + cmd + " >/dev/null 2>&1").c_str());
  return WIFEXITED(s) ? WEXITSTATUS(s) : -1;
}
std::string capture(const std::string& cmd) {
  std::string out;
  FILE* p = ::popen(("MTOOLS_SKIP_CHECK=1 " + cmd).c_str(), "r");
  if (!p)
    return out;
  char buf[4096];
  std::size_t n;
  while ((n = std::fread(buf, 1, sizeof buf, p)) > 0)
    out.append(buf, n);
  ::pclose(p);
  return out;
}
struct temp_file {
  temp_file() {
    char name[] = "fat_test.XXXXXX";
    const int fd = ::mkstemp(name);
    VTR_ASSERT(fd >= 0);
    ::close(fd);
    path = name;
  }
  ~temp_file() { ::unlink(path.c_str()); }
  std::vector<std::byte> load() const {
    std::vector<std::byte> v;
    FILE* f = std::fopen(path.c_str(), "rb");
    std::byte b[65536];
    std::size_t n;
    while ((n = std::fread(b, 1, sizeof b, f)) > 0)
      v.insert(v.end(), b, b + n);
    std::fclose(f);
    return v;
  }
  void store(std::span<const std::byte> v) const {
    FILE* f = std::fopen(path.c_str(), "wb");
    std::fwrite(v.data(), 1, v.size(), f);
    std::fclose(f);
  }
  std::string path;
};

} // namespace

// --- names ----------------------------------------------------------------------------------

TEST_CASE("fat: names: UTF-8 and UTF-16, validity, short names and the checksum") {
  fat::name16 n;
  CHECK(fat::to_utf16("héllo €𝄞", n));
  CHECK_EQ(n.size, std::size_t{9}); // the clef is a surrogate pair
  std::array<char, 64> back{};
  const std::size_t len = fat::to_utf8(n.view(), back);
  CHECK(std::string_view(back.data(), len) == "héllo €𝄞");
  CHECK(!fat::to_utf16("\xc0\xaf", n));     // overlong
  CHECK(!fat::to_utf16("\xed\xa0\x80", n)); // a surrogate
  CHECK(!fat::to_utf16("\xe2\x82", n));     // truncated
  CHECK(!fat::to_utf16(std::string(256, 'a'), n));
  CHECK(fat::to_utf16(std::string(255, 'a'), n));
  const char16_t lone[] = {u'a', 0xd800};
  CHECK_EQ(fat::to_utf8(std::u16string_view(lone, 2), back), std::size_t{0});

  CHECK(fat::valid_name(u"Long name.txt"));
  CHECK(!fat::valid_name(u"a:b"));
  CHECK(!fat::valid_name(u"trailing."));
  CHECK(!fat::valid_name(u"trailing "));
  CHECK(!fat::valid_name(u".."));
  CHECK(!fat::valid_name(u""));

  fat::short_name s;
  CHECK(fat::exact_short_name(u"README.TXT", s));
  CHECK(std::memcmp(s.data(), "README  TXT", 11) == 0);
  CHECK(!fat::exact_short_name(u"readme.txt", s)); // lowercase: a long name keeps it
  CHECK(!fat::exact_short_name(u"ABCDEFGHI", s));
  CHECK(!fat::exact_short_name(u"A.B.C", s));
  bool lossy = false;
  auto b = fat::basis_name(u"The quick brown.fox jumps", lossy);
  CHECK(lossy);
  CHECK(std::memcmp(b.data(), "THEQUICKFOX", 11) == 0);
  CHECK(std::memcmp(fat::with_tail(b, 1).data(), "THEQUI~1FOX", 11) == 0);
  CHECK(std::memcmp(fat::with_tail(b, 12345).data(), "TH~12345FOX", 11) == 0);
  b = fat::basis_name(u"...a+b", lossy);
  CHECK(std::memcmp(b.data(), "A_B        ", 11) == 0);
  // The checksum of "README  TXT" (computed with the spec's algorithm by hand).
  std::uint8_t sum = 0;
  for (char c : std::string_view("README  TXT"))
    sum = static_cast<std::uint8_t>(((sum & 1) ? 0x80 : 0) + (sum >> 1) +
                                    static_cast<std::uint8_t>(c));
  CHECK(fat::exact_short_name(u"README.TXT", s));
  CHECK_EQ(fat::short_name_checksum(s), sum);
  char t[13];
  CHECK(std::string_view(t, fat::short_name_text(s, 0x18, t)) == "readme.txt");
}

// --- boot sector ---------------------------------------------------------------------------

TEST_CASE("fat: a boot sector with a field out of range is refused") {
  disk d(fat16_blocks, false);
  REQUIRE(format(d));
  const std::vector<std::byte> good(d.media.begin(), d.media.begin() + 512);
  CHECK(fat::parse_boot_sector(good, 512, fat16_blocks));
  CHECK(fat::parse_boot_sector(good, 512, fat16_blocks)->type == fat::fat_type::fat16);
  struct edit {
    std::size_t at;
    std::uint8_t value;
    fat::error want;
  };
  const edit edits[] = {
      {0, 0x00, fat::error::not_fat},   // no jump
      {510, 0x00, fat::error::not_fat}, // no signature
      {11, 0x01, fat::error::not_fat},  // bytes per sector 0x0201
      {13, 0x03, fat::error::not_fat},  // sectors per cluster not a power of two
      {13, 0x00, fat::error::not_fat},
      {14, 0x00, fat::error::not_fat}, // no reserved sectors (0x0000 with byte 15 0)
      {16, 0x00, fat::error::not_fat}, // no FATs
      {16, 0x09, fat::error::not_fat},
      {21, 0x12, fat::error::not_fat}, // media byte
      {22, 0x01, fat::error::not_fat}, // a FAT too small for the clusters
      {17, 0x01, fat::error::not_fat}, // root entries not a whole sector
  };
  for (const edit& e : edits) {
    std::vector<std::byte> s = good;
    s[e.at] = std::byte{e.value};
    if (e.at == 22)
      s[23] = std::byte{0};
    auto r = fat::parse_boot_sector(s, 512, fat16_blocks);
    CHECK(!r);
    if (!r)
      CHECK(r.error() == e.want);
  }
  CHECK(fat::parse_boot_sector(good, 512, fat16_blocks - 1).error() == fat::error::not_fat);
  CHECK(fat::parse_boot_sector(good, 4096, fat16_blocks).error() == fat::error::unsupported);
  CHECK(fat::parse_boot_sector(std::span(good).first(511), 512, fat16_blocks).error() ==
        fat::error::not_fat);

  disk d32(fat32_blocks, false);
  REQUIRE(format(d32, fat32_options()));
  std::vector<std::byte> s32(d32.media.begin(), d32.media.begin() + 512);
  auto l32 = fat::parse_boot_sector(s32, 512, fat32_blocks);
  REQUIRE(l32);
  CHECK(l32->type == fat::fat_type::fat32);
  store_le32(s32.data() + 44, 1); // root cluster out of range
  CHECK(!fat::parse_boot_sector(s32, 512, fat32_blocks));
  s32.assign(d32.media.begin(), d32.media.begin() + 512);
  store_le16(s32.data() + 42, 1); // FSVer 0.1
  CHECK(fat::parse_boot_sector(s32, 512, fat32_blocks).error() == fat::error::unsupported);
  s32.assign(d32.media.begin(), d32.media.begin() + 512);
  store_le16(s32.data() + 40, 0x80 | 3); // active FAT 3 of 2
  CHECK(!fat::parse_boot_sector(s32, 512, fat32_blocks));
}

// --- format and mount ------------------------------------------------------------------------

TEST_CASE("fat: format picks the type by size and mounts clean") {
  struct size_case {
    std::size_t blocks;
    fat::format_options o;
    fat::fat_type want;
  };
  const size_case cases[] = {
      {fat12_blocks, {}, fat::fat_type::fat12},
      {fat16_blocks, {}, fat::fat_type::fat16},
      {fat32_blocks, fat32_options(), fat::fat_type::fat32},
      {360, {.root_entries = 16}, fat::fat_type::fat12},
  };
  for (const auto& c : cases) {
    disk d(c.blocks);
    auto l = format(d, c.o);
    REQUIRE(l);
    CHECK(l->type == c.want);
    fs f(d);
    REQUIRE(f.mount());
    CHECK(f.vol.geometry().type == c.want);
    CHECK(!f.vol.was_dirty());
    CHECK(f.list("/").empty());
    expect_clean(f.check());
    REQUIRE(f.unmount());
  }
  disk tiny(8);
  CHECK(format(tiny).error() == fat::error::unsupported);
  disk forced(fat12_blocks);
  CHECK(format(forced, {.type = fat::format_options::type_choice::fat32}).error() ==
        fat::error::unsupported); // too few clusters for FAT32
}

// P12S-6: options the boot sector cannot carry are refused before anything is written,
// never a volume that its own mount (or any other) refuses.
TEST_CASE("fat: format refuses a cluster size, media byte or label it cannot write") {
  const fat::format_options bad[] = {
      {.sectors_per_cluster = 3},
      {.sectors_per_cluster = 6},
      {.sectors_per_cluster = 256},
      {.media = 0x12},
      {.media = 0xf7},
      {.label = nullptr},
      {.type = fat::format_options::type_choice::fat16, .root_entries = 0},
  };
  for (const auto& o : bad) {
    disk d(fat16_blocks, false);
    CHECK(format(d, o).error() == fat::error::invalid_argument);
    CHECK(
        std::all_of(d.media.begin(), d.media.end(), [](std::byte b) { return b == std::byte{0}; }));
  }
  for (const std::uint32_t spc : {1u, 2u, 4u, 8u}) { // what it accepts, it mounts
    disk d(fat16_blocks);
    REQUIRE(format(d, {.sectors_per_cluster = spc, .media = 0xf0}));
    fs f(d);
    REQUIRE(f.mount());
    CHECK_EQ(f.vol.geometry().sectors_per_cluster, spc);
    CHECK_EQ(f.vol.geometry().media, 0xf0u);
  }
}

TEST_CASE("fat: without a cluster size, format takes the specification's for the volume's size") {
  using choice = fat::format_options::type_choice;
  constexpr std::uint64_t mib = 2048, gib = 1024 * mib; // in sectors
  struct {
    std::uint64_t sectors;
    choice type;
    std::uint32_t cluster_bytes;
  } const cases[] = {
      {8 * mib, choice::automatic, 2048}, // FAT12: the smallest that fits
      {16 * mib, choice::fat16, 1024},      {16 * mib + 1, choice::fat16, 2048},
      {128 * mib, choice::fat16, 2048},     {128 * mib + 1, choice::fat16, 4096},
      {256 * mib, choice::fat16, 4096},     {256 * mib + 1, choice::fat16, 8192},
      {512 * mib, choice::fat16, 8192},     {512 * mib + 1, choice::fat16, 16384},
      {1 * gib, choice::fat16, 16384},      {1 * gib + 1, choice::fat16, 32768},
      {3 * mib, choice::fat16, 512}, // too few clusters of the usual size
      {260 * mib, choice::fat32, 512},      {260 * mib + 1, choice::fat32, 4096},
      {8 * gib, choice::automatic, 4096},   {8 * gib + 1, choice::automatic, 8192},
      {16 * gib, choice::automatic, 8192},  {16 * gib + 1, choice::automatic, 16384},
      {32 * gib, choice::automatic, 16384}, {32 * gib + 1, choice::automatic, 32768},
  };
  for (const auto& c : cases) {
    const auto plan = fat::detail::choose(c.sectors, 512, {.type = c.type});
    CHECK(plan.ok);
    CHECK_EQ(plan.l.cluster_bytes, c.cluster_bytes);
  }
  // Blocks of 4 KiB: no cluster is smaller than one.
  CHECK_EQ(fat::detail::choose(100 * mib / 8, 4096, {}).l.cluster_bytes, 4096u);
  // A card of 32 GB: tables of 8 MB, and 0.5 MB of bitmap for a repair.
  const auto card = fat::detail::choose(62'500'000, 512, {}).l;
  CHECK_EQ(card.fat_sectors, 15259u);
  CHECK_EQ(fat::repair_bitmap_words(card) * 8, 488'048u);
}

TEST_CASE("fat: the date set before a mount stays, and one that FAT cannot write is refused") {
  disk d(fat12_blocks);
  REQUIRE(format(d));
  fs f(d);
  REQUIRE(f.vol.set_time(
      {.year = 2026, .month = 12, .day = 24, .hour = 23, .minute = 59, .second = 58}));
  REQUIRE(f.mount());
  const auto stamp = [&](const char* path) {
    REQUIRE(f.create(path));
    const auto e = f.stat(path);
    return std::pair{e->write_date, e->write_time};
  };
  const std::pair<std::uint16_t, std::uint16_t> want{46 << 9 | 12 << 5 | 24,
                                                     23 << 11 | 59 << 5 | 29};
  CHECK(stamp("/a") == want);
  for (const fat::calendar_time& bad : std::initializer_list<fat::calendar_time>{{.year = 1979},
                                                                                 {.year = 2108},
                                                                                 {.year = 1970},
                                                                                 {.month = 0},
                                                                                 {.month = 13},
                                                                                 {.day = 0},
                                                                                 {.day = 32},
                                                                                 {.hour = 24},
                                                                                 {.minute = 60},
                                                                                 {.second = 60}})
    CHECK(!f.vol.set_time(bad));
  CHECK(stamp("/b") == want);
  CHECK(f.vol.set_time({.year = 2107, .month = 12, .day = 31}));
  CHECK(f.vol.set_time({.year = 1980}));
  REQUIRE(f.unmount());
  REQUIRE(f.mount({.date = 1 << 9 | 2 << 5 | 3, .time = 4})); // the option still wins
  CHECK(stamp("/c") == std::pair<std::uint16_t, std::uint16_t>{1 << 9 | 2 << 5 | 3, 4});
  REQUIRE(f.unmount());
}

TEST_CASE("fat: a file marked read-only is not written, cut or emptied") {
  disk d(fat12_blocks, false);
  REQUIRE(format(d));
  fs f(d);
  REQUIRE(f.mount());
  const auto kept = pattern(3, 700);
  REQUIRE(f.put("/keep", kept));
  const auto at = f.stat("/keep")->where();
  REQUIRE(f.unmount());
  d.media[at.lba * 512 + at.offset + 11] |= std::byte{fat::attr::read_only};
  REQUIRE(f.mount());
  auto h = f.open("/keep");
  REQUIRE(h);
  CHECK(f.write(*h, 0, text("x")).error() == fat::error::read_only);
  CHECK(f.truncate(*h, 5).error() == fat::error::read_only);
  CHECK(f.open("/keep", {.create = true, .truncate = true}).error() == fat::error::read_only);
  CHECK(same(f.get("/keep"), kept));
  REQUIRE(f.remove("/keep")); // the mark is about the contents
  REQUIRE(f.unmount());
}

TEST_CASE("fat: open_existing opens what is there, for reading or for writing") {
  disk d(fat12_blocks, false);
  REQUIRE(format(d));
  fs f(d);
  REQUIRE(f.mount());
  REQUIRE(f.put("/a.txt", text("old")));
  REQUIRE(f.put("/keep", text("old")));
  REQUIRE(f.mkdir("/dir"));
  const auto at = f.stat("/keep")->where();
  REQUIRE(f.unmount());
  d.media[at.lba * 512 + at.offset + 11] |= std::byte{fat::attr::read_only};
  REQUIRE(f.mount());
  const auto open = [&](std::string_view path, bool write) {
    return wait(d.dev, f.vol.open_existing(path, write));
  };
  auto reading = open("/a.txt", false);
  REQUIRE(reading);
  CHECK(same(f.read(*reading, 0, 16), text("old")));
  CHECK(f.write(*reading, 0, text("new")).error() == fat::error::read_only);
  auto writing = open("/a.txt", true);
  REQUIRE(writing);
  CHECK(f.write(*writing, 0, text("new")));
  CHECK(same(f.get("/a.txt"), text("new")));
  auto kept = open("/keep", true);
  REQUIRE(kept);
  CHECK(f.write(*kept, 0, text("new")).error() == fat::error::read_only);
  CHECK(open("/missing", true).error() == fat::error::not_found);
  CHECK(f.stat("/missing").error() == fat::error::not_found);
  for (const std::string_view path : {"/", "/dir"}) {
    const auto dir = open(path, false);
    REQUIRE(dir);
    CHECK(dir->is_dir());
  }
  REQUIRE(f.unmount());
}

TEST_CASE("fat: a list of a file says that it is no directory") {
  disk d(fat12_blocks);
  REQUIRE(format(d));
  fs f(d);
  REQUIRE(f.mount());
  REQUIRE(f.put("/file", pattern(1, 600)));
  auto place = f.vol.list(*f.open("/file"));
  CHECK(wait(d.dev, f.vol.next(place)).error() == fat::error::not_dir);
  auto root = f.vol.list(f.vol.root());
  CHECK(wait(d.dev, f.vol.next(root)));
}

// P12S-1: FSInfo's free count is a hint (spec 5). One too low, as another OS or a power cut
// leaves it, must not refuse allocations while the FAT has free clusters; a dirty volume's
// count is not trusted at all.
TEST_CASE("fat: a stale FSInfo free count does not refuse allocations") {
  for (const std::uint32_t hint : {0u, 3u}) {
    disk d(fat32_blocks, false);
    REQUIRE(format(d, fat32_options()));
    store_le32(d.media.data() + 512 + 488, hint);
    fs f(d);
    REQUIRE(f.mount());
    CHECK_EQ(f.vol.free_hint(), hint);
    for (int i = 0; i < 6; ++i)
      CHECK(f.put("/f" + std::to_string(i), pattern(i, 100)));
    for (int i = 0; i < 6; ++i)
      CHECK(same(f.get("/f" + std::to_string(i)), pattern(i, 100)));
    const auto r = f.check();
    expect_clean(r); // the hint went to unknown when it proved wrong: not stale
    CHECK(f.vol.free_hint() == 0xffffffffu || f.vol.free_hint() == r.free_clusters);
    REQUIRE(f.unmount());
  }
  { // A dirty volume: the count is unknown, whatever FSInfo says.
    disk d(fat32_blocks, false);
    REQUIRE(format(d, fat32_options()));
    {
      fs f(d);
      REQUIRE(f.mount());
      REQUIRE(f.sync()); // no unmount
    }
    fs f(d);
    REQUIRE(f.mount({.read_only = true}));
    CHECK(f.vol.was_dirty());
    CHECK_EQ(f.vol.free_hint(), 0xffffffffu);
  }
  { // A full volume still says no_space, and the count becomes exact.
    disk d(fat12_blocks);
    REQUIRE(format(d));
    fs f(d);
    REQUIRE(f.mount());
    const std::uint32_t cb = f.vol.geometry().cluster_bytes;
    const auto free = f.check().free_clusters;
    REQUIRE(f.put("/filler", pattern(9, std::size_t{free} * cb)));
    CHECK(f.put("/more", pattern(1, 10)).error() == fat::error::no_space);
  }
}

// P12S-5: offset + length past 4 GiB - 1 is too_large, including when the sum wraps; the
// volume is unchanged.
// P12S-40: each write used to walk the file's chain from its first cluster, so appends
// were quadratic (the review measured 6 sector reads at append #1000, 312 at #40000). With
// a four-sector cache every FAT sector of a long chain is a miss: the reads per append
// must not grow with the file. FAT32 at one sector a cluster: 128 chain links a FAT sector.
TEST_CASE("fat: an append costs the same number of reads at any file length") {
  disk d(fat32_blocks);
  REQUIRE(format(d, fat32_options()));
  fs<small_vol> f(d);
  REQUIRE(f.mount());
  REQUIRE(f.vol.geometry().cluster_bytes == 512);
  auto h = f.create("/log");
  REQUIRE(h);
  const auto chunk = pattern(1, 512);
  const auto appends = [&](int n) {
    const auto before = f.vol.stats().sector_reads;
    for (int i = 0; i < n; ++i)
      REQUIRE(f.write(*h, h->size, chunk));
    return f.vol.stats().sector_reads - before;
  };
  const auto early = appends(200);
  (void)appends(3000); // a chain across 25 FAT sectors
  const auto late = appends(200);
  std::fprintf(stderr, "  sector reads for 200 appends: %llu at the start, %llu past 3200\n",
               static_cast<unsigned long long>(early), static_cast<unsigned long long>(late));
  CHECK(late <= early + 8);
  REQUIRE(f.unmount());
  fs g(d);
  REQUIRE(g.mount());
  expect_clean(g.check());
  CHECK_EQ(g.stat("/log")->size, 3400u * 512);
}

TEST_CASE("fat: a write whose end wraps past 2^64 is too_large and changes nothing") {
  disk d(fat16_blocks);
  REQUIRE(format(d));
  fs f(d);
  REQUIRE(f.mount());
  auto h = f.create("/a.bin");
  REQUIRE(h);
  const std::uint64_t offsets[] = {~std::uint64_t{0}, ~std::uint64_t{0} - 1, 0xffffffffu,
                                   0x100000000ull};
  for (const std::uint64_t at : offsets) {
    auto r = f.write(*h, at, pattern(1, 2));
    CHECK(!r);
    if (!r)
      CHECK(r.error() == fat::error::too_large);
    CHECK_EQ(h->first_cluster, 0u);
    CHECK_EQ(h->size, 0u);
  }
  CHECK(f.truncate(*h, ~std::uint64_t{0}).error() == fat::error::too_large);
  expect_clean(f.check());
}

TEST_CASE("fat: mount refuses what is not a FAT volume and a second mount") {
  disk d(fat12_blocks);
  fs f(d);
  CHECK(f.mount().error() == fat::error::not_fat); // all zeros
  CHECK(!f.vol.mounted());
  REQUIRE(format(d));
  REQUIRE(f.mount());
  CHECK(f.mount().error() == fat::error::invalid_argument);
  REQUIRE(f.unmount());
  CHECK(f.unmount().error() == fat::error::invalid_argument);
  d.dev.fail_next(1);
  CHECK(f.mount().error() == fat::error::io);
  CHECK(!f.vol.mounted());
}

// FAT12 keeps its flag in the boot sector (BS_Reserved1 bit 0), the others in FAT[1].
TEST_CASE("fat: the dirty flag is set while mounted, cleared by unmount, kept once found") {
  for (int type = 0; type < 3; ++type) {
    const bool f32 = type == 2;
    disk d(type == 0 ? fat12_blocks : f32 ? fat32_blocks : fat16_blocks);
    REQUIRE(format(d, f32 ? fat32_options() : fat::format_options{}));
    {
      fs f(d);
      REQUIRE(f.mount());
      CHECK(!f.vol.was_dirty());
      fs other(d); // what the disk says while the first is mounted
      REQUIRE(other.mount({.read_only = true}));
      CHECK(other.vol.was_dirty());
      REQUIRE(f.unmount());
    }
    {
      fs f(d);
      REQUIRE(f.mount());
      CHECK(!f.vol.was_dirty()); // the unmount cleared it
      REQUIRE(f.put("/a.txt", text("hello")));
      REQUIRE(f.sync()); // no unmount: a crash now
    }
    {
      fs f(d);
      REQUIRE(f.mount());
      CHECK(f.vol.was_dirty());
      CHECK(f.check().dirty);
      CHECK(f.vol.needs_repair());
      REQUIRE(f.unmount());
    }
    if (type == 0)
      CHECK((d.media[37] & std::byte{1}) != std::byte{0});
    // Found dirty, it stays so (unmount clears only the flag its own mount set): the
    // volume still needs a repair.
    fs f(d);
    REQUIRE(f.mount({.read_only = true}));
    CHECK(f.vol.was_dirty());
    CHECK(same(f.get("/a.txt"), text("hello")));
  }
}

// --- files ------------------------------------------------------------------------------------

template <class V>
void file_operations(disk& d) {
  fs<V> f(d);
  REQUIRE(f.mount());
  const std::uint32_t cb = f.vol.geometry().cluster_bytes;
  const std::uint32_t free0 = f.vol.free_hint();
  const auto big = pattern(1, 3 * cb + 123);
  REQUIRE(f.put("/A long file name.bin", big));
  CHECK(same(f.get("/A long file name.bin"), big));
  CHECK(same(f.get("/a LONG file NAME.BIN"), big)); // case-insensitive
  auto st = f.stat("/A long file name.bin");
  REQUIRE(st);
  CHECK_EQ(st->size, big.size());
  CHECK(st->has_long_name);
  CHECK(std::memcmp(st->sname.data(), "ALONGF~1BIN", 11) == 0);
  CHECK(same(f.get("/ALONGF~1.BIN"), big)); // the short name finds it too

  // Reads at offsets and across clusters; past the end.
  auto h = f.open("/A long file name.bin");
  REQUIRE(h);
  auto part = f.read(*h, cb - 10, 30);
  REQUIRE(part);
  CHECK(std::equal(part->begin(), part->end(), big.begin() + cb - 10));
  CHECK_EQ(f.read(*h, big.size() - 5, 100)->size(), std::size_t{5});
  CHECK_EQ(f.read(*h, big.size() + 5, 100)->size(), std::size_t{0});
  auto back = f.read(*h, 5, 2 * cb); // walks back from the cached position
  REQUIRE(back);
  CHECK(std::equal(back->begin(), back->end(), big.begin() + 5));

  // Overwrite in the middle, append, and a write past the end leaving a zeroed gap.
  auto expect = big;
  const auto mid = pattern(2, cb);
  REQUIRE(f.write(*h, 100, mid));
  std::copy(mid.begin(), mid.end(), expect.begin() + 100);
  const auto tail = pattern(3, 777);
  REQUIRE(f.write(*h, expect.size() + 2 * cb + 1, tail));
  expect.resize(expect.size() + 2 * cb + 1, std::byte{0});
  expect.insert(expect.end(), tail.begin(), tail.end());
  CHECK(same(f.get("/A long file name.bin"), expect));
  expect_clean(f.check());

  // Truncate down (keeping a partial cluster), to a cluster boundary, up (zeros), to 0.
  REQUIRE(f.truncate(*h, cb + 7));
  expect.resize(cb + 7);
  CHECK(same(f.get("/A long file name.bin"), expect));
  REQUIRE(f.truncate(*h, cb));
  expect.resize(cb);
  CHECK(same(f.get("/A long file name.bin"), expect));
  REQUIRE(f.truncate(*h, cb + 300));
  expect.resize(cb + 300, std::byte{0});
  CHECK(same(f.get("/A long file name.bin"), expect));
  expect_clean(f.check());
  REQUIRE(f.truncate(*h, 0));
  CHECK_EQ(h->first_cluster, 0u);
  CHECK(same(f.get("/A long file name.bin"), {}));
  expect_clean(f.check());
  REQUIRE(f.write(*h, 0, text("again")));
  CHECK(same(f.get("/A long file name.bin"), text("again")));

  // Open modes.
  CHECK(f.open("/A long file name.bin", {.create = true, .exclusive = true}).error() ==
        fat::error::exists);
  auto t = f.open("/A long file name.bin", {.truncate = true});
  REQUIRE(t);
  CHECK_EQ(t->size, 0u);
  CHECK(f.open("/missing").error() == fat::error::not_found);
  auto ro = f.open("/A long file name.bin", {.write = false});
  REQUIRE(ro);
  CHECK(f.write(*ro, 0, text("x")).error() == fat::error::read_only);
  CHECK(f.truncate(*ro, 0).error() == fat::error::read_only);

  // Remove gives the clusters back.
  REQUIRE(f.put("/x.dat", pattern(4, 5 * cb)));
  REQUIRE(f.remove("/x.dat"));
  CHECK(f.stat("/x.dat").error() == fat::error::not_found);
  REQUIRE(f.remove("/A long file name.bin"));
  REQUIRE(f.sync());
  if (free0 != 0xffffffffu) {
    CHECK_EQ(f.vol.free_hint(), free0);
  }
  expect_clean(f.check());
  CHECK(f.list("/").empty());
  REQUIRE(f.unmount());
}

TEST_CASE("fat: files on FAT12, FAT16 and FAT32") {
  for (int t = 0; t < 3; ++t) {
    disk d(t == 0 ? fat12_blocks : t == 1 ? fat16_blocks : fat32_blocks);
    REQUIRE(format(d, t == 2 ? fat32_options() : fat::format_options{}));
    file_operations<vol_t>(d);
  }
}

TEST_CASE("fat: a four-sector cache: every eviction path, the same results") {
  for (int t = 0; t < 3; ++t) {
    disk d(t == 0 ? fat12_blocks : t == 1 ? fat16_blocks : fat32_blocks);
    REQUIRE(format(d, t == 2 ? fat32_options() : fat::format_options{}));
    file_operations<small_vol>(d);
  }
}

TEST_CASE("fat: FAT12 entries that straddle a sector boundary") {
  // Cluster 341's entry is at byte 511 of the FAT: it spans sectors 0 and 1.
  disk d(4096);
  REQUIRE(format(d, {.sectors_per_cluster = 1}));
  fs f(d);
  REQUIRE(f.mount());
  const auto data = pattern(9, 400 * 512);
  REQUIRE(f.put("/span.bin", data));
  REQUIRE(f.unmount());
  fs g(d);
  REQUIRE(g.mount());
  CHECK(same(g.get("/span.bin"), data));
  expect_clean(g.check());
}

// --- directories ---------------------------------------------------------------------------

TEST_CASE("fat: directories: nesting, growth past a cluster, listing and removal") {
  for (int t = 0; t < 3; ++t) {
    disk d(t == 0 ? fat12_blocks : t == 1 ? fat16_blocks : fat32_blocks);
    REQUIRE(format(d, t == 2 ? fat32_options() : fat::format_options{}));
    fs f(d);
    REQUIRE(f.mount());
    REQUIRE(f.mkdir("/docs"));
    REQUIRE(f.mkdir("/docs/Deeper Directory"));
    CHECK(f.mkdir("/docs").error() == fat::error::exists);
    CHECK(f.mkdir("/nope/sub").error() == fat::error::not_found);
    // Enough long names to need several clusters of directory.
    constexpr int count = 80;
    for (int i = 0; i < count; ++i) {
      const std::string name = "/docs/Deeper Directory/file number " + std::to_string(i) + ".txt";
      REQUIRE(f.put(name, text(name.c_str())));
    }
    auto names = f.list("/docs/Deeper Directory");
    CHECK_EQ(names.size(), std::size_t{count});
    for (int i = 0; i < count; ++i) {
      const std::string name = "/docs/Deeper Directory/file number " + std::to_string(i) + ".txt";
      CHECK(same(f.get(name), text(name.c_str())));
    }
    expect_clean(f.check());
    CHECK(f.check().directories == 2);
    CHECK(f.remove("/docs/Deeper Directory").error() == fat::error::not_empty);
    CHECK(f.open("/docs/Deeper Directory/file number 1.txt/x").error() == fat::error::not_dir);
    for (int i = 0; i < count; ++i)
      REQUIRE(f.remove("/docs/Deeper Directory/file number " + std::to_string(i) + ".txt"));
    REQUIRE(f.remove("/docs/Deeper Directory"));
    REQUIRE(f.remove("/docs"));
    CHECK(f.list("/").empty());
    expect_clean(f.check());
    // Writes to a directory and reads of one are refused.
    REQUIRE(f.mkdir("/d"));
    auto dir = f.open("/d");
    REQUIRE(dir);
    CHECK(f.write(*dir, 0, text("x")).error() == fat::error::is_dir);
    CHECK(f.read(*dir, 0, 4).error() == fat::error::is_dir);
    CHECK(f.truncate(*dir, 0).error() == fat::error::is_dir);
    REQUIRE(f.unmount());
  }
}

TEST_CASE("fat: generated short names are unique and the root of FAT12 fills") {
  disk d(360);
  REQUIRE(format(d, {.root_entries = 16}));
  fs f(d);
  REQUIRE(f.mount());
  // Each long name takes two slots (one long-name, one short): seven fit with a label-free
  // root of 16 slots, the eighth needs 2 of the remaining 2.
  int made = 0;
  for (int i = 0; i < 20; ++i) {
    auto r = f.create("/Report " + std::to_string(i) + ".doc");
    if (!r) {
      CHECK(r.error() == fat::error::no_space);
      break;
    }
    ++made;
  }
  CHECK_EQ(made, 8);
  std::vector<std::string> shorts;
  for (int i = 0; i < made; ++i) {
    auto st = f.stat("/Report " + std::to_string(i) + ".doc");
    REQUIRE(st);
    shorts.emplace_back(reinterpret_cast<const char*>(st->sname.data()), 11);
  }
  CHECK(shorts[0] == "REPORT~1DOC");
  CHECK(shorts[1] == "REPORT~2DOC");
  for (std::size_t i = 0; i < shorts.size(); ++i)
    for (std::size_t j = i + 1; j < shorts.size(); ++j)
      CHECK(shorts[i] != shorts[j]);
  // An exact 8.3 name takes one slot and has no long name.
  REQUIRE(f.remove("/Report 0.doc"));
  REQUIRE(f.create("/PLAIN.TXT"));
  auto st = f.stat("/plain.txt");
  REQUIRE(st);
  CHECK(!st->has_long_name);
  CHECK_EQ(st->slot_count, std::uint8_t{1});
  CHECK(f.create("/bad|name").error() == fat::error::invalid_name);
  CHECK(f.create("/").has_value()); // the root itself
  CHECK(f.create("/.").error() == fat::error::invalid_name);
  expect_clean(f.check());
}

// --- errors ---------------------------------------------------------------------------------

TEST_CASE("fat: no space: a write that does not fit changes nothing") {
  disk d(360, true);
  REQUIRE(format(d, {.sectors_per_cluster = 1, .root_entries = 16}));
  fs f(d);
  REQUIRE(f.mount());
  const std::uint32_t total = f.vol.geometry().cluster_count;
  REQUIRE(f.put("/fill.bin", pattern(1, (total - 4) * 512)));
  REQUIRE(f.put("/small.bin", text("abc")));
  auto h = f.open("/small.bin");
  REQUIRE(h);
  CHECK(f.write(*h, 0, pattern(2, 10 * 512)).error() == fat::error::no_space);
  CHECK(same(f.get("/small.bin"), text("abc")));
  auto n = f.create("/new.bin");
  REQUIRE(n);
  CHECK(f.write(*n, 0, pattern(3, 10 * 512)).error() == fat::error::no_space);
  CHECK(same(f.get("/new.bin"), {}));
  CHECK(f.truncate(*n, 10 * 512).error() == fat::error::no_space);
  expect_clean(f.check());
  // What still fits does.
  REQUIRE(f.write(*n, 0, pattern(4, 3 * 512)));
  CHECK(f.write(*n, 0xffffffffull, text("x")).error() == fat::error::too_large);
  expect_clean(f.check());
}

TEST_CASE("fat: a failing device gives io, and a read-only mount refuses writes") {
  disk d(fat16_blocks);
  REQUIRE(format(d));
  {
    fs f(d);
    REQUIRE(f.mount());
    REQUIRE(f.put("/a.txt", text("data")));
    REQUIRE(f.unmount());
  }
  {
    fs f(d);
    REQUIRE(f.mount());
    d.dev.fail_next(1);
    // The next request (a directory read) fails.
    CHECK(f.get("/a.txt").error() == fat::error::io);
    CHECK(same(f.get("/a.txt"), text("data")));
    REQUIRE(f.put("/b.txt", text("more")));
    d.dev.fail_writes(0, fat16_blocks);
    CHECK(f.sync().error() == fat::error::io);
    d.dev.fail_writes(0, 0);
    REQUIRE(f.sync()); // still dirty, written now
    REQUIRE(f.unmount());
  }
  fs f(d);
  REQUIRE(f.mount({.read_only = true}));
  CHECK(same(f.get("/b.txt"), text("more")));
  CHECK(f.create("/c.txt").error() == fat::error::read_only);
  CHECK(f.mkdir("/c").error() == fat::error::read_only);
  CHECK(f.remove("/a.txt").error() == fat::error::read_only);
  auto h = f.open("/a.txt", {.write = false});
  REQUIRE(h);
  CHECK(f.write(*h, 0, text("x")).error() == fat::error::read_only);
  CHECK(f.truncate(*h, 0).error() == fat::error::read_only);
  REQUIRE(f.unmount());
}

// --- the checker ---------------------------------------------------------------------------

namespace {
// A FAT16 volume with a few files, unmounted, on a device without a cache (the test edits
// the media directly).
struct damaged {
  disk d{fat16_blocks, false};
  fat::layout l;
  damaged() {
    l = *format(d);
    fs f(d);
    REQUIRE(f.mount());
    REQUIRE(f.mkdir("/dir"));
    REQUIRE(f.put("/dir/Long name one.txt", pattern(1, 5000)));
    REQUIRE(f.put("/two.bin", pattern(2, 9000)));
    REQUIRE(f.unmount());
  }
  std::uint16_t fat_entry(std::uint32_t c) const {
    return load_le16(d.media.data() + l.reserved * 512 + c * 2);
  }
  void set_fat(std::uint32_t c, std::uint16_t v, bool both = true) {
    for (int k = 0; k < (both ? 2 : 1); ++k)
      store_le16(d.media.data() + (l.reserved + k * l.fat_sectors) * 512 + c * 2, v);
  }
  // The root directory's slot `i`.
  std::byte* root_slot(std::uint32_t i) { return d.media.data() + l.root_start * 512 + i * 32; }
  // The root holds "dir" (a long-name slot, then its short entry) and "two.bin" (the same).
  std::byte* dir_entry() { return root_slot(1); }
  std::byte* two_lfn() { return root_slot(2); }
  std::byte* two_entry() { return root_slot(3); }
  std::uint32_t dir_cluster() { return load_le16(dir_entry() + 26); }
  std::uint32_t two_cluster() { return load_le16(two_entry() + 26); }
  fat::check_report check() {
    fs f(d);
    REQUIRE(f.mount({.read_only = true}));
    return f.check();
  }
};
} // namespace

TEST_CASE("fat: the checker finds each kind of damage") {
  {
    damaged v;
    expect_clean(v.check());
  }
  { // A lost cluster: allocated, reached by nothing.
    damaged v;
    v.set_fat(v.l.cluster_count, 0xffff);
    CHECK_EQ(v.check().lost_clusters, 1u);
  }
  { // FAT copies differ.
    damaged v;
    v.set_fat(v.l.cluster_count, 0xffff, false);
    CHECK_EQ(v.check().fat_copy_mismatches, 1u);
  }
  { // A cross-link: the directory's chain joins the file's.
    damaged v;
    REQUIRE(v.two_cluster() != 0);
    REQUIRE(v.dir_cluster() != 0);
    v.set_fat(v.dir_cluster(), static_cast<std::uint16_t>(v.two_cluster()));
    const auto r = v.check();
    CHECK(r.cross_links >= 1u);
    CHECK(!r.clean());
  }
  { // A chain into a free cluster, and a size the chain cannot hold.
    damaged v;
    v.set_fat(v.two_cluster(), 0);
    CHECK(v.check().bad_chains >= 1u);
    damaged w;
    store_le32(w.two_entry() + 28, 100000);
    CHECK_EQ(w.check().size_mismatches, 1u);
  }
  { // An orphan long-name slot: its short entry deleted.
    damaged v;
    v.two_entry()[0] = std::byte{0xe5};
    CHECK(v.check().orphan_lfns >= 1u);
    damaged w;
    w.two_lfn()[13] ^= std::byte{1}; // a wrong checksum
    CHECK(w.check().orphan_lfns >= 1u);
    // The volume, too, ignores a long name whose checksum is wrong: the entry has its
    // short name only (a generated one: "two.bin" is not found by its long name).
    for (const bool damage : {false, true}) {
      damaged x;
      if (damage)
        x.two_lfn()[13] ^= std::byte{1};
      fs f(x.d);
      REQUIRE(f.mount({.read_only = true}));
      CHECK_EQ(f.stat("/two.bin").has_value(), !damage);
      auto e = f.stat("/TWO~1.BIN");
      REQUIRE(e);
      CHECK_EQ(e->has_long_name, !damage);
      CHECK_EQ(e->slot_count, damage ? 1u : 2u);
    }
  }
  { // A subdirectory whose ".." is wrong.
    damaged v;
    std::byte* dotdot = v.d.media.data() + v.l.cluster_sector(v.dir_cluster()) * 512 + 32;
    store_le16(dotdot + 26, 7);
    CHECK_EQ(v.check().bad_dot_entries, 1u);
  }
  { // A directory loop: the subdirectory's chain back into itself is a cross-link, and
    // the checker ends.
    damaged v;
    v.set_fat(v.dir_cluster(), static_cast<std::uint16_t>(v.dir_cluster()));
    CHECK(v.check().cross_links >= 1u);
  }
}

// P12S-2 (FAT's half): a power cut while a file grows may leave its chain running past its
// size into a cluster the FAT calls free. Reused by the next allocation, that cluster would
// be in two chains (the file's next append writes into the other file). A volume found
// dirty therefore refuses writes until repair() has ended such chains.
TEST_CASE("fat: a chain into a free cluster is repaired before the cluster can be reused") {
  damaged v;
  const std::uint32_t two = v.two_cluster();
  std::uint32_t last = two;
  while (v.fat_entry(last) < 0xfff8)
    last = v.fat_entry(last);
  const std::uint32_t loose = v.l.cluster_count; // free: the volume holds a few files only
  REQUIRE(v.fat_entry(loose) == 0);
  v.set_fat(last, static_cast<std::uint16_t>(loose)); // two.bin's chain runs on into it
  v.set_fat(1, static_cast<std::uint16_t>(v.fat_entry(1) & ~0x8000)); // and the volume is dirty
  fs f(v.d);
  REQUIRE(f.mount());
  CHECK(f.vol.needs_repair());
  {
    const auto r = f.put("/new.bin", pattern(7, 100));
    CHECK(!r && r.error() == fat::error::needs_repair);
    auto h = f.open("/two.bin");
    REQUIRE(h);
    const auto w = f.write(*h, 0, pattern(8, 10));
    CHECK(!w && w.error() == fat::error::needs_repair);
    CHECK(f.mkdir("/d").error() == fat::error::needs_repair);
    CHECK(f.remove("/two.bin").error() == fat::error::needs_repair);
  }
  CHECK(f.check().bad_chains >= 1);
  std::vector<std::uint64_t> bits(fat::repair_bitmap_words(f.vol.geometry()));
  fat::repair_report fixed;
  REQUIRE(wait(v.d.dev, fat::repair(f.vol, std::span(bits), &fixed)));
  CHECK_EQ(fixed.chains_cut, 1u);
  CHECK(!f.vol.needs_repair());
  expect_clean(f.check());
  // Every free cluster taken by a new file, then two.bin appended to: no cross-link, both
  // intact.
  const std::uint32_t cb = f.vol.geometry().cluster_bytes;
  const auto free = f.check().free_clusters;
  REQUIRE(f.put("/filler", pattern(9, std::size_t{free - 2} * cb)));
  auto h = f.open("/two.bin");
  REQUIRE(h);
  REQUIRE(f.write(*h, 9000, pattern(10, cb)));
  expect_clean(f.check());
  auto want = pattern(2, 9000);
  const auto more = pattern(10, cb);
  want.insert(want.end(), more.begin(), more.end());
  CHECK(same(f.get("/two.bin"), want));
  CHECK(same(f.get("/filler"), pattern(9, std::size_t{free - 2} * cb)));
  REQUIRE(f.unmount());
  fs g(v.d);
  REQUIRE(g.mount());
  CHECK(!g.vol.was_dirty()); // repaired and unmounted: clean again
}

// repair() on each kind of damage the checker finds: afterwards, check() finds it clean
// (but for a wrong "..", which power cuts never make and repair leaves).
TEST_CASE("fat: repair fixes each kind of damage the checker finds") {
  const auto repaired = [](damaged& v) {
    fs f(v.d);
    REQUIRE(f.mount());
    std::vector<std::uint64_t> bits(fat::repair_bitmap_words(f.vol.geometry()));
    fat::repair_report fixed;
    REQUIRE(wait(v.d.dev, fat::repair(f.vol, std::span(bits), &fixed)));
    REQUIRE(f.unmount());
    expect_clean(v.check()); // from a new mount: the repair is durable
    return fixed;
  };
  {
    damaged v;
    CHECK(!repaired(v).changed());
  }
  {
    damaged v;
    v.set_fat(v.l.cluster_count, 0xffff);
    CHECK_EQ(repaired(v).clusters_freed, 1u);
  }
  {
    damaged v; // the second copy only
    store_le16(v.d.media.data() + (std::uint64_t{v.l.reserved} + v.l.fat_sectors) * 512 +
                   std::uint64_t{v.l.cluster_count} * 2,
               0xffff);
    CHECK_EQ(repaired(v).fat_sectors_copied, 1u);
  }
  { // the file's chain joins the directory's: cut before the shared cluster, and the size
    // to what is left (the directory, walked first, keeps its cluster)
    damaged v;
    std::uint32_t c = v.two_cluster();
    for (int i = 0; i < 3; ++i)
      c = v.fat_entry(c);
    v.set_fat(c, static_cast<std::uint16_t>(v.dir_cluster()));
    const auto fixed = repaired(v);
    CHECK_EQ(fixed.chains_cut, 1u);
    CHECK_EQ(fixed.sizes_cut, 1u);
  }
  { // a chain into a free cluster: the size cut to the one cluster there is
    damaged v;
    v.set_fat(v.two_cluster(), 0);
    const auto fixed = repaired(v);
    CHECK(fixed.first_clusters_cleared + fixed.sizes_cut == 1u);
  }
  { // a size the chain cannot hold
    damaged v;
    store_le32(v.two_entry() + 28, 100000);
    CHECK_EQ(repaired(v).sizes_cut, 1u);
  }
  { // orphan long names
    damaged v;
    v.two_entry()[0] = std::byte{0xe5};
    CHECK(repaired(v).lfns_removed >= 1u);
    damaged w;
    w.two_lfn()[13] ^= std::byte{1};
    CHECK(repaired(w).lfns_removed >= 1u);
  }
  { // a directory loop: cut
    damaged v;
    v.set_fat(v.dir_cluster(), static_cast<std::uint16_t>(v.dir_cluster()));
    CHECK(repaired(v).chains_cut >= 1u);
  }
}

// P12S-21: truncating a file whose chain loops back to its first cluster used to free that
// cluster while the entry still named it.
TEST_CASE("fat: truncate of a chain that loops back is corrupt and frees nothing") {
  damaged v;
  std::uint32_t last = v.two_cluster();
  while (v.fat_entry(last) < 0xfff8)
    last = v.fat_entry(last);
  v.set_fat(last, static_cast<std::uint16_t>(v.two_cluster()));
  const std::vector<std::byte> before = v.d.media;
  fs f(v.d);
  REQUIRE(f.mount());
  auto h = f.open("/two.bin");
  REQUIRE(h);
  const auto r = f.truncate(*h, 100);
  CHECK(!r && r.error() == fat::error::corrupt);
  REQUIRE(f.unmount());
  CHECK(v.fat_entry(v.two_cluster()) != 0); // still allocated
  CHECK(v.d.media == before);
}

// P12S-36: a file whose size claims more clusters than the volume has, over a chain that
// loops: the walk's own bound (not the size) ends it, for reads and writes.
TEST_CASE("fat: a looping chain under a size past the volume ends with corrupt") {
  damaged v;
  v.set_fat(v.two_cluster(), static_cast<std::uint16_t>(v.two_cluster()));
  store_le32(v.two_entry() + 28, 0xfffffff0u);
  fs f(v.d);
  REQUIRE(f.mount({.read_only = true}));
  auto h = f.open("/two.bin", {.write = false});
  REQUIRE(h);
  const std::uint64_t past = (std::uint64_t{v.l.cluster_count} + 5) * v.l.cluster_bytes;
  const auto r = f.read(*h, past, 10);
  CHECK(!r && r.error() == fat::error::corrupt);
  fs g(v.d);
  REQUIRE(g.mount());
  auto w = g.open("/two.bin");
  REQUIRE(w);
  const auto x = g.write(*w, past, text("x"));
  CHECK(!x && x.error() == fat::error::corrupt);
}

// P12S-20: a FAT32 root chain that runs into a cluster the FAT calls free: the next file
// would take it (and mkdir zeroes what it takes). The writable mount asks for repair.
TEST_CASE("fat: a FAT32 root chain into a free cluster needs repair before writes") {
  disk d(fat32_blocks, false);
  const auto l = *format(d, fat32_options());
  {
    fs f(d);
    REQUIRE(f.mount());
    for (int i = 0; i < 40; ++i) // the root grows past its first cluster
      REQUIRE(f.put("/root file " + std::to_string(i), text("r")));
    REQUIRE(f.unmount());
  }
  const auto fat_at = [&](std::uint32_t c) {
    return d.media.data() + std::uint64_t{l.reserved} * 512 + std::uint64_t{c} * 4;
  };
  const std::uint32_t second = load_le32(fat_at(l.root_cluster)) & 0x0fffffff;
  REQUIRE(l.valid_cluster(second));
  for (std::uint32_t k = 0; k < l.num_fats; ++k)
    store_le32(fat_at(second) + std::uint64_t{k} * l.fat_sectors * 512, 0);
  const auto writes = d.dev.stats().writes;
  {
    fs f(d);
    REQUIRE(f.mount());
    CHECK(!f.vol.was_dirty());
    CHECK(f.vol.needs_repair());
    CHECK(f.mkdir("/new").error() == fat::error::needs_repair);
    CHECK_EQ(d.dev.stats().writes, writes); // not even that it is in use
    std::vector<std::uint64_t> bits(fat::repair_bitmap_words(f.vol.geometry()));
    fat::repair_report fixed;
    REQUIRE(wait(d.dev, fat::repair(f.vol, std::span(bits), &fixed)));
    CHECK_EQ(fixed.chains_cut, 1u);
    expect_clean(f.check());
    REQUIRE(f.mkdir("/new"));
    REQUIRE(f.unmount());
  }
  fs f(d);
  REQUIRE(f.mount());
  CHECK(!f.vol.needs_repair());
  expect_clean(f.check());
}

TEST_CASE("fat: reading a corrupt volume ends with corrupt, never a hang") {
  damaged v;
  v.set_fat(v.dir_cluster(), static_cast<std::uint16_t>(v.dir_cluster())); // a loop
  // The directory's free slots marked deleted, so a scan runs past its end marker into the
  // loop (slots 0 and 1 are "." and "..", 2 to 4 the long name's entries).
  {
    std::byte* dir = v.d.media.data() + v.l.cluster_sector(v.dir_cluster()) * 512;
    for (std::uint32_t i = 5; i < v.l.cluster_bytes / 32; ++i)
      dir[i * 32] = std::byte{0xe5};
  }
  fs f(v.d);
  REQUIRE(f.mount());
  auto r = f.stat("/dir/nothing here");
  CHECK(!r);
  if (!r)
    CHECK(r.error() == fat::error::corrupt);
  REQUIRE(f.unmount()); // else the next mount finds it dirty and refuses writes
  // A chain shorter than the size.
  v.set_fat(v.two_cluster(), 0xffff);
  fs g(v.d);
  REQUIRE(g.mount());
  CHECK(g.get("/two.bin").error() == fat::error::corrupt);
  auto h = g.open("/two.bin");
  REQUIRE(h);
  REQUIRE(g.truncate(*h, 100)); // within the chain that is there
  CHECK_EQ(g.get("/two.bin")->size(), std::size_t{100});
}

// --- the volume's bounds (phase 13h A5) -----------------------------------------------------
// A volume on a disk that holds more after it (another partition): `tail` blocks of 0xEE,
// whose reads and writes fail. Nothing the volume does may reach them.
namespace {
constexpr std::size_t tail_blocks = 64;
std::vector<std::byte> with_tail(const std::vector<std::byte>& volume) {
  std::vector<std::byte> img = volume;
  img.resize(volume.size() + tail_blocks * 512, std::byte{0xee});
  return img;
}
void fence(disk& d, std::uint64_t end) {
  d.dev.fail_reads(end, tail_blocks);
  d.dev.fail_writes(end, tail_blocks);
}
bool tail_intact(const disk& d, std::uint64_t end) {
  return std::all_of(d.media.begin() + static_cast<std::ptrdiff_t>(end * 512), d.media.end(),
                     [](std::byte b) { return b == std::byte{0xee}; });
}
bool not_io(fat::error e) { return e != fat::error::io; }
} // namespace

// exfat refused an LBA past the volume in sector() and fat did not (review AW-17): fat's
// layout checks keep every LBA it computes inside, but a caller's handle names its own.
TEST_CASE("fat: a handle naming a sector past the volume is refused, the disk after it untouched") {
  damaged v;
  const std::uint64_t end = v.l.total_sectors;
  disk big(with_tail(v.d.media), false);
  fence(big, end);
  fs f(big);
  REQUIRE(f.mount());
  auto h = f.open("/two.bin");
  REQUIRE(h);
  h->entry.lba = end;                             // the next partition's first sector
  const auto w = f.write(*h, h->size, text("x")); // grows the file: its entry is rewritten
  CHECK(!w && w.error() == fat::error::corrupt);
  (void)f.unmount();
  CHECK(tail_intact(big, end));
}

TEST_CASE("fat: chains and entries out of range never reach past the volume") {
  // Each damage names a cluster past the last one; every operation ends without touching
  // the disk after the volume (an io error would mean it tried).
  for (int damage = 0; damage < 3; ++damage) {
    damaged v;
    const std::uint32_t past = v.l.cluster_count + 2; // the first cluster number past the end
    if (damage == 0)
      v.set_fat(v.two_cluster(), static_cast<std::uint16_t>(past));
    else if (damage == 1)
      store_le16(v.two_entry() + 26, static_cast<std::uint16_t>(past));
    else
      store_le16(v.dir_entry() + 26, 0xfff5); // the largest value below "bad"
    const std::uint64_t end = v.l.total_sectors;
    disk big(with_tail(v.d.media), false);
    fence(big, end);
    {
      fs f(big);
      REQUIRE(f.mount());
      if (auto r = f.get("/two.bin"); !r)
        CHECK(not_io(r.error()));
      if (auto dir = f.open("/dir", {.write = false})) {
        fat::dir_cursor c = f.vol.list(*dir);
        for (int i = 0; i < 64; ++i) {
          auto e = wait(big.dev, f.vol.next(c));
          if (!e) {
            CHECK(not_io(e.error()));
            break;
          }
        }
      }
      if (auto h = f.open("/two.bin")) {
        if (auto w = f.write(*h, h->size, text("more")); !w)
          CHECK(not_io(w.error()));
        if (auto t = f.truncate(*h, 10); !t)
          CHECK(not_io(t.error()));
      }
      std::vector<std::uint64_t> bits(fat::repair_bitmap_words(f.vol.geometry()));
      if (auto r = wait(big.dev, fat::repair(f.vol, std::span(bits))); !r)
        CHECK(not_io(r.error()));
      (void)f.unmount();
    }
    CHECK(tail_intact(big, end));
  }
}

TEST_CASE("fat: a directory entry's cluster past the volume is a bad chain, not a bitmap read") {
  // The bitmap the checker is given ends at the volume's last cluster; the words after it
  // here are all ones, so a cluster number looked up past the end would read as reached
  // (a cross-link) instead of being counted as out of range.
  for (const bool fix : {false, true}) {
    damaged v;
    const std::uint32_t past = 0xfff5; // the largest FAT16 value below "bad"
    REQUIRE(past >= v.l.cluster_count + 2);
    store_le16(v.dir_entry() + 26, static_cast<std::uint16_t>(past));
    const std::size_t words = fix ? fat::repair_bitmap_words(v.l) : fat::check_bitmap_words(v.l);
    std::vector<std::uint64_t> bits(words + past / 64 + 1, ~std::uint64_t{0});
    REQUIRE(bits.size() > words);
    fs f(v.d);
    REQUIRE(f.mount({.read_only = !fix}));
    fat::repair_report fixed;
    auto r = fix ? wait(v.d.dev, fat::repair(f.vol, std::span(bits.data(), words), &fixed))
                 : wait(v.d.dev, fat::check(f.vol, std::span(bits.data(), words)));
    REQUIRE(r);
    CHECK_EQ(r->cross_links, 0u);
    CHECK_EQ(r->bad_chains, 1u);
    CHECK_EQ(fixed.entries_removed, fix ? 1u : 0u);
    for (std::size_t i = words; i < bits.size(); ++i)
      REQUIRE(bits[i] == ~std::uint64_t{0}); // nothing written past the span either
  }
}

// --- interop ------------------------------------------------------------------------------------

TEST_CASE("fat: interop with mkfs.fat, fsck.fat and mtools") {
  const std::string mkfs = tool("mkfs.fat"), fsck = tool("fsck.fat"), mcopy = tool("mcopy"),
                    mtype = tool("mtype"), mmd = tool("mmd");
  if (mkfs.empty() || fsck.empty() || mcopy.empty() || mtype.empty() || mmd.empty())
    SKIP("mkfs.fat, fsck.fat or mtools are not installed");
  struct size_case {
    const char* type;
    std::size_t kib;
    const char* extra;
  };
  const size_case cases[] = {{"12", 4096, ""}, {"16", 20480, ""}, {"32", 40960, "-s 1"}};
  for (const auto& c : cases) {
    temp_file img, payload;
    ::unlink(img.path.c_str());
    REQUIRE(sh(mkfs + " -C -F " + c.type + " " + c.extra + " " + img.path + " " +
               std::to_string(c.kib)) == 0);
    // Theirs, read by us.
    const auto theirs = pattern(7, 70000);
    payload.store(theirs);
    REQUIRE(sh(mmd + " -i " + img.path + " '::/Their Folder'") == 0);
    REQUIRE(sh(mcopy + " -i " + img.path + " " + payload.path +
               " '::/Their Folder/A file with a long name.bin'") == 0);
    disk d(img.load());
    {
      fs f(d);
      REQUIRE(f.mount());
      CHECK(same(f.get("/their folder/A file with a long name.bin"), theirs));
      expect_clean(f.check());
      // Ours, read by them.
      REQUIRE(f.mkdir("/Our Folder"));
      REQUIRE(f.put("/ours.txt.new", text("written by vtr\n")));
      REQUIRE(f.rename("/ours.txt.new", "/Our Folder/Ours with a long name.txt"));
      REQUIRE(f.put("/OURS.TXT", pattern(8, 12345)));
      REQUIRE(f.remove("/their folder/A file with a long name.bin"));
      REQUIRE(f.unmount());
    }
    img.store(d.media);
    CHECK_EQ(sh(fsck + " -n " + img.path), 0);
    CHECK(capture(mtype + " -i " + img.path + " '::/Our Folder/Ours with a long name.txt'") ==
          "written by vtr\n");
    const std::string ours = capture(mtype + " -i " + img.path + " ::/OURS.TXT");
    const auto want = pattern(8, 12345);
    CHECK(ours.size() == want.size() && std::memcmp(ours.data(), want.data(), want.size()) == 0);
  }
  // Our format, checked by fsck.fat.
  for (int t = 0; t < 3; ++t) {
    disk d(t == 0 ? fat12_blocks : t == 1 ? fat16_blocks : fat32_blocks);
    REQUIRE(format(d, t == 2 ? fat32_options() : fat::format_options{.label = "VTR TEST"}));
    {
      fs f(d);
      REQUIRE(f.mount());
      REQUIRE(f.put("/hello.txt", text("hi")));
      REQUIRE(f.unmount());
    }
    temp_file img;
    img.store(d.media);
    CHECK_EQ(sh(fsck + " -n " + img.path), 0);
    CHECK(capture(mtype + " -i " + img.path + " ::/hello.txt") == "hi");
  }
}

// --- write order --------------------------------------------------------------------------

TEST_CASE("fat: unmount writes metadata in order: data, FAT, directory") {
  // With flushes counted: a file write then sync makes three groups, each flushed, and the
  // directory's twice, the first time without the new file's size.
  disk d(fat16_blocks);
  REQUIRE(format(d));
  fs f(d);
  REQUIRE(f.mount());
  const auto flushes = d.dev.stats().flushes;
  REQUIRE(f.put("/ordered.bin", pattern(1, 3000)));
  REQUIRE(f.sync());
  CHECK_EQ(d.dev.stats().flushes - flushes, 4u);
  REQUIRE(f.sync()); // nothing dirty: no flush
  CHECK_EQ(d.dev.stats().flushes - flushes, 4u);
}

namespace {
void make_entries(fs<vol_t>& f, std::uint32_t first, std::uint32_t count) {
  char name[32];
  for (std::uint32_t i = first; i < first + count; ++i) {
    std::snprintf(name, sizeof name, "/d/E%04u.TXT", static_cast<unsigned>(i));
    if (!f.create(name))
      break; // the power is off
  }
}

// A FAT12 image whose only free clusters are those of `/reused` (written with nonzero
// bytes, then removed when `remove_it`), so the next allocation takes them; `/d` is a
// directory made before it, its first cluster full of entries (no end marker in it).
std::vector<std::byte> full_but_one_file(bool remove_it, std::size_t clusters) {
  disk d(fat12_blocks);
  REQUIRE(format(d));
  fs f(d);
  REQUIRE(f.mount());
  REQUIRE(f.mkdir("/d"));
  const std::uint32_t cb = f.vol.geometry().cluster_bytes;
  make_entries(f, 0, cb / 32 - 2);
  REQUIRE(f.list("/d").size() == cb / 32 - 2);
  REQUIRE(f.put("/reused", std::vector<std::byte>(clusters * cb, std::byte{'A'})));
  const auto free = f.check().free_clusters;
  REQUIRE(f.put("/filler", pattern(9, std::size_t{free} * cb)));
  CHECK_EQ(f.check().free_clusters, 0u);
  if (remove_it)
    REQUIRE(f.remove("/reused"));
  REQUIRE(f.unmount());
  return d.media;
}
} // namespace

// Write-through device, so a write is durable when issued and a cut after the n-th write
// shows exactly the issue order. `/d`'s first cluster is full, so a scan goes on through
// the FAT into the next one: with the FAT written before the data, a directory grown into
// a reused cluster would show that cluster's old bytes as entries.
TEST_CASE("fat: a directory grown into a reused cluster never shows its old bytes") {
  const auto base = full_but_one_file(true, 1);
  std::uint64_t total = 0;
  {
    disk d(base, false);
    fs f(d);
    REQUIRE(f.mount());
    const std::uint32_t entries = f.vol.geometry().cluster_bytes / 32;
    const auto before = d.dev.stats().writes;
    make_entries(f, 1000, 2); // into a second cluster
    REQUIRE(f.sync());
    total = d.dev.stats().writes - before;
    CHECK_EQ(f.list("/d").size(), std::size_t{entries});
  }
  REQUIRE(total > 2);
  for (std::uint64_t n = 1; n <= total; ++n) {
    disk d(base, false);
    {
      fs f(d);
      REQUIRE(f.mount());
      d.dev.cut_power_after_writes(n, {.seed = n});
      make_entries(f, 1000, 2);
      (void)f.sync();
    }
    d.dev.power_on();
    fs f(d);
    REQUIRE(f.mount({.read_only = true}));
    auto dir = f.open("/d", {.write = false});
    REQUIRE(dir);
    fat::dir_cursor c = f.vol.list(*dir);
    for (;;) {
      auto e = wait(d.dev, f.vol.next(c));
      if (!e)
        break;
      CHECK(e->name_view().starts_with("E"));
    }
    const auto r = f.check();
    CHECK_EQ(r.bad_chains, 0u);
    CHECK_EQ(r.cross_links, 0u);
  }
}

// A removed or truncated file's clusters, taken by a new file in the same sync: the
// removal (or the new size) must be durable first, or a cut between the FAT and the
// directory write leaves the old entry naming the new file's data.
TEST_CASE("fat: remove and truncate are durable before their clusters are reused") {
  const auto base = full_but_one_file(false, 3);
  for (const bool by_truncate : {false, true}) {
    const auto release = [by_truncate](fs<vol_t>& f) {
      if (!by_truncate)
        return f.remove("/reused").has_value();
      auto h = f.open("/reused");
      return h && f.truncate(*h, 0).has_value();
    };
    std::uint32_t cb = 0;
    std::uint64_t total = 0;
    {
      disk d(base, false);
      fs f(d);
      REQUIRE(f.mount());
      cb = f.vol.geometry().cluster_bytes;
      const auto before = d.dev.stats().writes;
      REQUIRE(release(f));
      REQUIRE(f.put("/new", pattern(5, 3 * cb)));
      REQUIRE(f.sync());
      total = d.dev.stats().writes - before;
      CHECK(same(f.get("/new"), pattern(5, 3 * cb)));
    }
    REQUIRE(total > 2);
    const std::vector<std::byte> old(3 * std::size_t{cb}, std::byte{'A'});
    for (std::uint64_t n = 1; n <= total; ++n) {
      disk d(base, false);
      {
        fs f(d);
        REQUIRE(f.mount());
        d.dev.cut_power_after_writes(n, {.seed = n});
        if (release(f) && f.put("/new", pattern(5, 3 * cb)))
          (void)f.sync();
      }
      d.dev.power_on();
      fs f(d);
      REQUIRE(f.mount({.read_only = true}));
      if (auto e = f.stat("/reused"); e && e->size != 0)
        CHECK(same(f.get("/reused"), old)); // still there: still its own bytes
      CHECK_EQ(f.check().cross_links, 0u);
    }
  }
}
