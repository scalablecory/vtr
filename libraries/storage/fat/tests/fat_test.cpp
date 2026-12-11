// fat: boot-sector parsing and refusals; format, mount and the file and directory
// operations on FAT12, FAT16 and FAT32 over the simulated block device; names (long names,
// generated short names, case-insensitive lookup); the error paths (no space with nothing
// changed, a failing device, read-only); the checker finding each kind of damage; interop
// with mkfs.fat, fsck.fat and mtools when installed; and crash consistency: a power cut at
// every write of a workload, with lost, torn and reordered unflushed writes, leaves a
// volume that mounts, has no cross-links, keeps every file not touched since the last
// sync, and keeps what a completed sync made durable.
#include <vtr/block/memory_device.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/fat/check.hpp>
#include <vtr/fat/fat.hpp>
#include <vtr/fat/format.hpp>
#include <vtr/testing/testing.hpp>

#include <cstdio>
#include <cstdlib>
#include <optional>
#include <string>
#include <unistd.h>
#include <vector>

using namespace vtr;

namespace {

using device = block::memory_device<8, 64>;
constexpr std::size_t cache_sectors = 16;
using vol_t = fat::volume<device, cache_sectors>;
using small_vol = fat::volume<device, 4>; // the smallest cache a volume takes

struct disk {
  explicit disk(std::size_t blocks, bool volatile_cache = true, std::uint32_t bs = 512)
      : media(blocks * bs), cache(volatile_cache ? blocks * bs : 0), log(512 * std::size_t{bs}),
        dev({.block_size = bs, .volatile_cache = volatile_cache}, media, cache, log) {}
  disk(const std::vector<std::byte>& image, bool volatile_cache = true, std::uint32_t bs = 512)
      : media(image), cache(volatile_cache ? image.size() : 0), log(512 * std::size_t{bs}),
        dev({.block_size = bs, .volatile_cache = volatile_cache}, media, cache, log) {
    if (volatile_cache) // into the storage the device already holds
      std::copy(media.begin(), media.end(), cache.begin());
  }
  std::vector<std::byte> media, cache, log;
  device dev;
};

template <class T>
task<void> store(task<T> t, std::optional<T>& out) {
  out.emplace(co_await std::move(t));
}

// Runs `t` to completion over the device's completions.
template <class T>
T wait(device& d, task<T> t) {
  std::optional<T> out;
  struct hook_t : detached_hook {
    bool done = false;
  } hook;
  hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
  start_detached(store(std::move(t), out), &hook);
  while (!hook.done && d.poll()) {
  }
  REQUIRE(hook.done);
  return std::move(*out);
}

std::vector<std::byte> pattern(std::uint32_t seed, std::size_t n) {
  std::vector<std::byte> v(n);
  std::uint32_t x = seed * 2654435761u + 1;
  for (auto& b : v) {
    x = x * 1664525u + 1013904223u;
    b = static_cast<std::byte>(x >> 24);
  }
  return v;
}

// A mounted volume with helpers that run each operation to completion.
template <class V = vol_t>
struct fs {
  explicit fs(disk& on) : d(on), mem(cache_sectors * 4096) {}
  disk& d;
  V v;
  std::vector<std::byte> mem;

  fat::result<void> mount(fat::mount_options o = {}) { return wait(d.dev, v.mount(d.dev, mem, o)); }
  fat::result<void> unmount() { return wait(d.dev, v.unmount()); }
  fat::result<void> sync() { return wait(d.dev, v.sync()); }
  fat::result<fat::file> open(std::string_view p, fat::open_mode m = {}) {
    return wait(d.dev, v.open(p, m));
  }
  fat::result<fat::file> create(std::string_view p) { return open(p, {.create = true}); }
  fat::result<fat::file> mkdir(std::string_view p) { return wait(d.dev, v.mkdir(p)); }
  fat::result<void> remove(std::string_view p) { return wait(d.dev, v.remove(p)); }
  fat::result<fat::entry_info> stat(std::string_view p) { return wait(d.dev, v.stat(p)); }
  fat::result<void> truncate(fat::file& f, std::uint64_t n) {
    return wait(d.dev, v.truncate(f, n));
  }

  fat::result<std::size_t> write(fat::file& f, std::uint64_t at, std::span<const std::byte> data) {
    std::vector<std::byte> copy(data.begin(), data.end());
    lease l = lease::borrow(copy);
    l.commit(static_cast<std::uint32_t>(copy.size()));
    auto r = wait(d.dev, v.write(f, at, std::move(l)));
    return r.first;
  }
  // Creates (or truncates) `p` and writes `data`.
  fat::result<void> put(std::string_view p, std::span<const std::byte> data) {
    auto f = open(p, {.create = true, .truncate = true});
    if (!f)
      return std::unexpected(f.error());
    if (data.empty())
      return {};
    auto w = write(*f, 0, data);
    if (!w)
      return std::unexpected(w.error());
    return {};
  }
  fat::result<std::vector<std::byte>> read(fat::file& f, std::uint64_t at, std::size_t n) {
    std::vector<std::byte> buf(n);
    lease l = lease::borrow(buf);
    auto r = wait(d.dev, v.read(f, at, std::move(l)));
    if (!r.first)
      return std::unexpected(r.first.error());
    buf.resize(*r.first);
    return buf;
  }
  fat::result<std::vector<std::byte>> get(std::string_view p) {
    auto f = open(p, {.write = false});
    if (!f)
      return std::unexpected(f.error());
    return read(*f, 0, f->size + 16);
  }
  // Names in a directory.
  std::vector<std::string> list(std::string_view p) {
    std::vector<std::string> out;
    auto dir = open(p, {.write = false});
    REQUIRE(dir);
    fat::dir_cursor c = v.list(*dir);
    for (;;) {
      auto e = wait(d.dev, v.next(c));
      if (!e) {
        CHECK(e.error() == fat::error::not_found);
        break;
      }
      out.emplace_back(e->name_view());
    }
    return out;
  }
  fat::check_report check() {
    std::vector<std::uint64_t> bits(fat::check_bitmap_words(v.geometry()));
    auto r = wait(d.dev, fat::check(v, std::span(bits)));
    REQUIRE(r);
    return *r;
  }
};

fat::result<fat::layout> format(disk& d, fat::format_options o = {}) {
  std::vector<std::byte> scratch(64 * 512);
  return wait(d.dev, fat::format(d.dev, std::span(scratch), o));
}

void expect_clean(const fat::check_report& r) {
  CHECK(r.clean());
  CHECK_EQ(r.bad_chains, 0u);
  CHECK_EQ(r.cross_links, 0u);
  CHECK_EQ(r.size_mismatches, 0u);
  CHECK_EQ(r.lost_clusters, 0u);
  CHECK_EQ(r.orphan_lfns, 0u);
  CHECK_EQ(r.fat_copy_mismatches, 0u);
  CHECK_EQ(r.bad_dot_entries, 0u);
  CHECK(!r.fsinfo_stale);
}

std::span<const std::byte> text(const char* s) {
  return std::as_bytes(std::span(s, std::strlen(s)));
}
bool same(const fat::result<std::vector<std::byte>>& got, std::span<const std::byte> want) {
  return got && got->size() == want.size() && std::equal(want.begin(), want.end(), got->begin());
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

constexpr std::size_t fat12_blocks = 8192;  // 4 MiB
constexpr std::size_t fat16_blocks = 40960; // 20 MiB
constexpr std::size_t fat32_blocks = 81920; // 40 MiB, one sector a cluster

fat::format_options fat32_options() {
  return {.type = fat::format_options::type_choice::fat32, .sectors_per_cluster = 1};
}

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
    CHECK(f.v.geometry().type == c.want);
    CHECK(!f.v.was_dirty());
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

TEST_CASE("fat: mount refuses what is not a FAT volume and a second mount") {
  disk d(fat12_blocks);
  fs f(d);
  CHECK(f.mount().error() == fat::error::not_fat); // all zeros
  CHECK(!f.v.mounted());
  REQUIRE(format(d));
  REQUIRE(f.mount());
  CHECK(f.mount().error() == fat::error::invalid_argument);
  REQUIRE(f.unmount());
  CHECK(f.unmount().error() == fat::error::invalid_argument);
  d.dev.fail_next(1);
  CHECK(f.mount().error() == fat::error::io);
  CHECK(!f.v.mounted());
}

TEST_CASE("fat: the dirty flag is set while mounted, cleared by unmount, kept once found") {
  for (bool f32 : {false, true}) {
    disk d(f32 ? fat32_blocks : fat16_blocks);
    REQUIRE(format(d, f32 ? fat32_options() : fat::format_options{}));
    {
      fs f(d);
      REQUIRE(f.mount());
      CHECK(!f.v.was_dirty());
      fs other(d); // what the disk says while the first is mounted
      REQUIRE(other.mount({.read_only = true}));
      CHECK(other.v.was_dirty());
      REQUIRE(f.unmount());
    }
    {
      fs f(d);
      REQUIRE(f.mount());
      CHECK(!f.v.was_dirty()); // the unmount cleared it
      REQUIRE(f.put("/a.txt", text("hello")));
      REQUIRE(f.sync()); // no unmount: a crash now
    }
    {
      fs f(d);
      REQUIRE(f.mount());
      CHECK(f.v.was_dirty());
      CHECK(f.check().dirty);
      REQUIRE(f.unmount());
    }
    // Found dirty, it stays so (unmount clears only the flag its own mount set): the
    // volume still needs fsck.
    fs f(d);
    REQUIRE(f.mount({.read_only = true}));
    CHECK(f.v.was_dirty());
    CHECK(same(f.get("/a.txt"), text("hello")));
  }
}

// --- files ------------------------------------------------------------------------------------

template <class V>
void file_operations(disk& d) {
  fs<V> f(d);
  REQUIRE(f.mount());
  const std::uint32_t cb = f.v.geometry().cluster_bytes;
  const std::uint32_t free0 = f.v.free_hint();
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
    CHECK_EQ(f.v.free_hint(), free0);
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
  const std::uint32_t total = f.v.geometry().cluster_count;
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
      REQUIRE(f.put("/Our Folder/Ours with a long name.txt", text("written by vtr\n")));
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

// --- crash consistency ------------------------------------------------------------------------

namespace {

// Files that the workload never touches.
const char* const keep_paths[] = {"/keep/Long kept name.bin", "/keep/K2.TXT", "/root kept.dat"};

// The image the workload starts from: kept files, and files the workload changes.
std::vector<std::byte> crash_base(std::size_t blocks, fat::format_options o) {
  disk d(blocks, false);
  REQUIRE(format(d, o));
  fs f(d);
  REQUIRE(f.mount());
  const std::uint32_t cb = f.v.geometry().cluster_bytes;
  REQUIRE(f.mkdir("/keep"));
  REQUIRE(f.mkdir("/work"));
  for (std::uint32_t i = 0; i < 3; ++i)
    REQUIRE(f.put(keep_paths[i], pattern(100 + i, (i + 1) * cb + 17)));
  REQUIRE(f.put("/work/old.txt", pattern(200, 3 * cb)));
  REQUIRE(f.put("/work/big.bin", pattern(201, 6 * cb)));
  REQUIRE(f.put("/work/mid.bin", pattern(202, 4 * cb)));
  REQUIRE(f.put("/work/grow.txt", pattern(203, 100)));
  REQUIRE(f.unmount());
  return d.media;
}

const auto early_data = [] { return pattern(300, 2500); };

// The workload. Returns the device's write count when the mid-way sync returned (0 if it
// failed).
std::uint64_t workload(fs<>& f, std::uint32_t cb) {
  std::uint64_t synced_at = 0;
  (void)f.put("/work/early.txt", early_data());
  if (f.sync())
    synced_at = f.d.dev.stats().writes;
  (void)f.put("/work/New file with a long name.dat", pattern(301, 2 * cb + 5));
  if (auto g = f.open("/work/grow.txt"))
    (void)f.write(*g, 100, pattern(302, 3 * cb));
  (void)f.mkdir("/work/sub");
  for (int i = 0; i < 12; ++i)
    (void)f.put("/work/sub/entry number " + std::to_string(i), pattern(310 + i, 40));
  if (auto b = f.open("/work/big.bin"))
    (void)f.truncate(*b, cb + 1);
  (void)f.remove("/work/old.txt");
  if (auto m = f.open("/work/mid.bin"))
    (void)f.write(*m, cb / 2, pattern(303, 2 * cb));
  (void)f.sync();
  return synced_at;
}

struct crash_tally {
  int cuts = 0, runs = 0, lost = 0, mismatched_copies = 0, size = 0, chains = 0, orphans = 0,
      dirty = 0, clean = 0;
  std::uint64_t writes_lost = 0, writes_torn = 0, writes_kept = 0;
  void print(const char* what) const {
    std::fprintf(stderr,
                 "  fat crash sweep (%s): %d cuts, %d mounted; unflushed writes kept %llu, lost "
                 "%llu, torn %llu; volumes clean %d, with lost clusters %d, FAT copies "
                 "differing %d, size mismatches %d, broken chains %d, orphan long names %d, "
                 "dirty flag %d\n",
                 what, cuts, runs, static_cast<unsigned long long>(writes_kept),
                 static_cast<unsigned long long>(writes_lost),
                 static_cast<unsigned long long>(writes_torn), clean, lost, mismatched_copies, size,
                 chains, orphans, dirty);
  }
};

// A power cut at every `stride`-th write of the workload, `seeds` fault seeds each.
void crash_sweep(std::size_t blocks, fat::format_options o, int stride, int seeds, crash_tally& t) {
  const auto base = crash_base(blocks, o);
  // The dry run: how many writes the workload makes, and where its first sync ends.
  std::uint64_t total = 0, synced_at = 0;
  std::uint32_t cb = 0;
  {
    disk d(base);
    fs f(d);
    REQUIRE(f.mount());
    cb = f.v.geometry().cluster_bytes;
    const std::uint64_t before = d.dev.stats().writes;
    synced_at = workload(f, cb) - before;
    total = d.dev.stats().writes - before;
    REQUIRE(synced_at > 0);
    // Without a cut: everything is there and the volume is clean but for the flag.
    expect_clean(f.check());
  }
  REQUIRE(total > 20);
  for (std::uint64_t n = 1; n <= total; n += static_cast<std::uint64_t>(stride))
    for (int seed = 0; seed < seeds; ++seed) {
      ++t.cuts;
      disk d(base);
      {
        fs f(d);
        REQUIRE(f.mount());
        d.dev.cut_power_after_writes(
            n, {.seed = n * 7919 + blocks * 31 + static_cast<std::uint64_t>(seed)});
        (void)workload(f, cb);
        REQUIRE(!d.dev.powered());
      }
      t.writes_lost += d.dev.stats().writes_lost;
      t.writes_torn += d.dev.stats().writes_torn;
      t.writes_kept += d.dev.stats().writes_kept;
      d.dev.power_on();
      fs f(d);
      const auto m = f.mount();
      CHECK(m.has_value()); // the volume always mounts
      if (!m)
        continue;
      const auto r = f.check();
      ++t.runs;
      // Never: a cross-link, a broken directory, damage to a file not touched.
      CHECK_EQ(r.cross_links, 0u);
      CHECK_EQ(r.bad_dot_entries, 0u);
      CHECK_EQ(r.too_deep, 0u);
      for (std::uint32_t i = 0; i < 3; ++i)
        CHECK(same(f.get(keep_paths[i]), pattern(100 + i, (i + 1) * cb + 17)));
      // What a sync that returned made durable stays.
      if (n > synced_at)
        CHECK(same(f.get("/work/early.txt"), early_data()));
      // A removed or truncated file's clusters are never reachable from two entries.
      t.lost += r.lost_clusters != 0;
      t.mismatched_copies += r.fat_copy_mismatches != 0;
      t.size += r.size_mismatches != 0;
      t.chains += r.bad_chains != 0;
      t.orphans += r.orphan_lfns != 0;
      t.dirty += r.dirty;
      t.clean += r.clean();
    }
}

} // namespace

TEST_CASE("fat: crash consistency: a power cut at every write of a workload (FAT12, FAT16)") {
  crash_tally t;
  crash_sweep(fat12_blocks, {}, 1, 4, t);
  crash_sweep(fat16_blocks, {}, 1, 4, t);
  t.print("FAT12 and FAT16, four seeds a cut");
  CHECK_EQ(t.runs, t.cuts); // every volume mounted
  CHECK(t.cuts > 100);
  CHECK(t.writes_lost > 0);
  CHECK(t.writes_torn > 0);
  CHECK(t.clean > 0);
  CHECK(t.lost > 0); // the injector reached the states the README names
}

TEST_CASE("fat: crash consistency on FAT32 (every third write)") {
  crash_tally t;
  crash_sweep(fat32_blocks, fat32_options(), 3, 1, t);
  t.print("FAT32");
  CHECK_EQ(t.runs, t.cuts);
  CHECK(t.cuts > 10);
  CHECK(t.writes_lost > 0);
}

TEST_CASE("fat: unmount writes metadata in order: data, FAT, directory") {
  // With flushes counted: a file write then sync makes three groups, each flushed.
  disk d(fat16_blocks);
  REQUIRE(format(d));
  fs f(d);
  REQUIRE(f.mount());
  const auto flushes = d.dev.stats().flushes;
  REQUIRE(f.put("/ordered.bin", pattern(1, 3000)));
  REQUIRE(f.sync());
  CHECK_EQ(d.dev.stats().flushes - flushes, 3u);
  REQUIRE(f.sync()); // nothing dirty: no flush
  CHECK_EQ(d.dev.stats().flushes - flushes, 3u);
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
  const std::uint32_t cb = f.v.geometry().cluster_bytes;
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
    const std::uint32_t entries = f.v.geometry().cluster_bytes / 32;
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
    fat::dir_cursor c = f.v.list(*dir);
    for (;;) {
      auto e = wait(d.dev, f.v.next(c));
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
      cb = f.v.geometry().cluster_bytes;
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
