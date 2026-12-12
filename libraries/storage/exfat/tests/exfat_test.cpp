// exfat: names, hashes and checksums; boot-sector parsing and refusals; format, mount and
// the file and directory operations over the simulated block device (contiguous files,
// FAT chains and the conversion between them, valid data length, rename); the up-case
// table (mkfs.exfat's, decompressed; ours); the error paths (no space with nothing
// changed, a failing device, read-only); the checker finding each kind of damage; interop
// with mkfs.exfat and fsck.exfat when installed; and crash consistency: a power cut at
// every write of a workload, with lost, torn and reordered unflushed writes, leaves a
// volume that mounts, has no cross-links and no cluster in use that the bitmap calls
// free, keeps every file not touched since the last sync, and keeps what a completed sync
// made durable.
#include <vtr/block/memory_device.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/exfat/check.hpp>
#include <vtr/exfat/exfat.hpp>
#include <vtr/exfat/format.hpp>
#include <vtr/testing/testing.hpp>

#include <algorithm>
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
using vol_t = exfat::volume<device, cache_sectors>;
using small_vol = exfat::volume<device, 4>; // the smallest cache a volume takes

struct disk {
  explicit disk(std::size_t blocks, bool volatile_cache = true, std::uint32_t bs = 512)
      : media(blocks * bs), cache(volatile_cache ? blocks * bs : 0), log(512 * std::size_t{bs}),
        dev({.block_size = bs, .volatile_cache = volatile_cache}, media, cache, log) {}
  disk(const std::vector<std::byte>& image, bool volatile_cache = true, std::uint32_t bs = 512)
      : media(image), cache(volatile_cache ? image.size() : 0), log(512 * std::size_t{bs}),
        dev({.block_size = bs, .volatile_cache = volatile_cache}, media, cache, log) {
    if (volatile_cache)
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
  explicit fs(disk& on) : d(on), mem(cache_sectors * 4096), room(exfat::upcase_room) {}
  disk& d;
  V v;
  std::vector<std::byte> mem;
  std::vector<std::uint32_t> room;

  exfat::result<void> mount(exfat::mount_options o = {}) {
    return wait(d.dev, v.mount(d.dev, mem, room, o));
  }
  exfat::result<void> unmount() { return wait(d.dev, v.unmount()); }
  exfat::result<void> sync() { return wait(d.dev, v.sync()); }
  exfat::result<exfat::file> open(std::string_view p, exfat::open_mode m = {}) {
    return wait(d.dev, v.open(p, m));
  }
  exfat::result<exfat::file> create(std::string_view p) { return open(p, {.create = true}); }
  exfat::result<exfat::file> mkdir(std::string_view p) { return wait(d.dev, v.mkdir(p)); }
  exfat::result<void> remove(std::string_view p) { return wait(d.dev, v.remove(p)); }
  exfat::result<void> rename(std::string_view a, std::string_view b) {
    return wait(d.dev, v.rename(a, b));
  }
  exfat::result<exfat::entry_info> stat(std::string_view p) { return wait(d.dev, v.stat(p)); }
  exfat::result<void> truncate(exfat::file& f, std::uint64_t n) {
    return wait(d.dev, v.truncate(f, n));
  }
  exfat::result<std::size_t> write(exfat::file& f, std::uint64_t at,
                                   std::span<const std::byte> data) {
    std::vector<std::byte> copy(data.begin(), data.end());
    lease l = lease::borrow(copy);
    l.commit(static_cast<std::uint32_t>(copy.size()));
    auto r = wait(d.dev, v.write(f, at, std::move(l)));
    return r.first;
  }
  // Creates (or truncates) `p` and writes `data`.
  exfat::result<void> put(std::string_view p, std::span<const std::byte> data) {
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
  exfat::result<std::vector<std::byte>> read(exfat::file& f, std::uint64_t at, std::size_t n) {
    std::vector<std::byte> buf(n);
    lease l = lease::borrow(buf);
    auto r = wait(d.dev, v.read(f, at, std::move(l)));
    if (!r.first)
      return std::unexpected(r.first.error());
    buf.resize(*r.first);
    return buf;
  }
  exfat::result<std::vector<std::byte>> get(std::string_view p) {
    auto f = open(p, {.write = false});
    if (!f)
      return std::unexpected(f.error());
    return read(*f, 0, static_cast<std::size_t>(f->size) + 16);
  }
  std::vector<std::string> list(std::string_view p) {
    std::vector<std::string> out;
    auto dir = open(p, {.write = false});
    REQUIRE(dir);
    exfat::dir_cursor c = v.list(*dir);
    for (;;) {
      auto e = wait(d.dev, v.next(c));
      if (!e) {
        CHECK(e.error() == exfat::error::not_found);
        break;
      }
      out.emplace_back(e->name_view());
    }
    return out;
  }
  exfat::check_report check() {
    std::vector<std::uint64_t> bits(exfat::check_bitmap_words(v.geometry()));
    auto r = wait(d.dev, exfat::check(v, std::span(bits)));
    REQUIRE(r);
    return *r;
  }
};

exfat::result<exfat::layout> format(disk& d, exfat::format_options o = {}) {
  std::vector<std::byte> scratch(64 * 512);
  return wait(d.dev, exfat::format(d.dev, std::span(scratch), o));
}

void expect_clean(const exfat::check_report& r) {
  CHECK(r.clean());
  CHECK_EQ(r.bad_boot_regions, 0u);
  CHECK_EQ(r.bad_sets, 0u);
  CHECK_EQ(r.orphan_entries, 0u);
  CHECK_EQ(r.bad_hashes, 0u);
  CHECK_EQ(r.bad_chains, 0u);
  CHECK_EQ(r.cross_links, 0u);
  CHECK_EQ(r.size_mismatches, 0u);
  CHECK_EQ(r.unallocated_in_use, 0u);
  CHECK_EQ(r.lost_clusters, 0u);
}

std::span<const std::byte> text(const char* s) {
  return std::as_bytes(std::span(s, std::strlen(s)));
}
bool same(const exfat::result<std::vector<std::byte>>& got, std::span<const std::byte> want) {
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
  const int s = std::system((cmd + " >/dev/null 2>&1").c_str());
  return WIFEXITED(s) ? WEXITSTATUS(s) : -1;
}
std::string capture(const std::string& cmd) {
  std::string out;
  FILE* p = ::popen((cmd + " 2>&1").c_str(), "r");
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
    char name[] = "exfat_test.XXXXXX";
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

constexpr std::size_t small_blocks = 4096; // 2 MiB
constexpr std::size_t mid_blocks = 16384;  // 8 MiB

exfat::format_options tiny_clusters() { return {.sectors_per_cluster = 1}; }

// Byte offset of a file's first entry set's file entry in the media.
std::size_t entry_offset(const exfat::entry_info& e, std::size_t k = 0) {
  return static_cast<std::size_t>(e.slots[k].lba) * 512 + e.slots[k].offset;
}

} // namespace

// --- names, hashes, checksums ----------------------------------------------------------------

TEST_CASE("exfat: names: UTF-8 and UTF-16, validity, the name hash and the checksums") {
  exfat::name16 n;
  CHECK(exfat::to_utf16("Grüße 😀", n));
  CHECK_EQ(n.size, 8u); // the emoji is a surrogate pair
  std::array<char, 64> back{};
  CHECK_EQ(exfat::to_utf8(n.view(), back), std::strlen("Grüße 😀"));
  CHECK(std::string_view(back.data(), std::strlen("Grüße 😀")) == "Grüße 😀");
  CHECK(!exfat::to_utf16("\xc0\xaf", n));         // overlong
  CHECK(!exfat::to_utf16("\xed\xa0\x80", n));     // a surrogate
  CHECK(!exfat::to_utf16("\xf4\x90\x80\x80", n)); // past U+10FFFF
  CHECK(!exfat::to_utf16("\xe2\x82", n));         // truncated
  CHECK(exfat::valid_name(u"a name.txt"));
  CHECK(!exfat::valid_name(u""));
  CHECK(!exfat::valid_name(u"."));
  CHECK(!exfat::valid_name(u".."));
  for (char16_t bad : u"\"*/:<>?\\|\x01\x1f")
    if (bad != 0) {
      const char16_t s[2] = {bad, 0};
      CHECK(!exfat::valid_name(std::u16string_view(s, 1)));
    }
  // The hash of "A" (7.6.4): 0x41 then 0x00 through the rotate-and-add.
  CHECK_EQ(exfat::name_hash(u"A"), 0x8020u);
  // The set checksum skips its own field; the boot checksum skips VolumeFlags and
  // PercentInUse in sector 0 only.
  std::array<std::byte, 64> set{};
  set[0] = std::byte{0x85};
  const std::uint16_t c0 = exfat::set_checksum(set);
  set[2] = std::byte{0x12};
  set[3] = std::byte{0x34};
  CHECK_EQ(exfat::set_checksum(set), c0);
  set[4] = std::byte{1};
  CHECK(exfat::set_checksum(set) != c0);
  std::array<std::byte, 512> sec{};
  const std::uint32_t b0 = exfat::boot_checksum(0, sec, 0);
  sec[106] = sec[107] = sec[112] = std::byte{0xff};
  CHECK_EQ(exfat::boot_checksum(0, sec, 0), b0);
  CHECK(exfat::boot_checksum(0, sec, 1) != b0);
  sec[105] = std::byte{1};
  CHECK(exfat::boot_checksum(0, sec, 0) != b0);
}

TEST_CASE("exfat: the up-case table: compressed runs, the map, overflow") {
  std::array<std::uint32_t, 64> room{};
  exfat::upcase_map m(room);
  exfat::upcase_reader rd;
  rd.map = &m;
  std::array<std::byte, sizeof exfat::detail::format_upcase> bytes{};
  for (std::size_t i = 0; i < std::size(exfat::detail::format_upcase); ++i)
    store_le16(bytes.data() + 2 * i, exfat::detail::format_upcase[i]);
  rd.feed(std::span(bytes).first(30)); // in two parts, split inside a run
  rd.feed(std::span(bytes).subspan(30));
  CHECK(!rd.overflow);
  CHECK(!rd.too_long);
  CHECK_EQ(rd.index, 0x10000u);
  CHECK_EQ(rd.checksum, exfat::detail::format_upcase_checksum());
  CHECK_EQ(m.up(u'a'), u'A');
  CHECK_EQ(m.up(u'z'), u'Z');
  CHECK_EQ(m.up(u'A'), u'A');
  CHECK_EQ(m.up(u'{'), u'{');
  CHECK_EQ(m.up(u'é'), u'É');
  CHECK_EQ(m.up(u'÷'), u'÷');
  CHECK_EQ(m.up(u'ÿ'), u'Ÿ');
  CHECK_EQ(m.up(u'ā'), u'ā');
  CHECK_EQ(m.size(), 26u + 30u + 1u);
  // Too little room.
  std::array<std::uint32_t, 8> few{};
  exfat::upcase_map small(few);
  exfat::upcase_reader r2;
  r2.map = &small;
  r2.feed(bytes);
  CHECK(r2.overflow);
}

// --- boot sector ------------------------------------------------------------------------------

namespace {
std::vector<std::byte> formatted(std::size_t blocks, exfat::format_options o = {}) {
  disk d(blocks, false);
  REQUIRE(format(d, o));
  return d.media;
}
} // namespace

TEST_CASE("exfat: a boot sector with a field out of range is refused") {
  const auto img = formatted(small_blocks);
  const std::span<const std::byte> s0(img.data(), 512);
  REQUIRE(exfat::parse_boot_sector(s0, 512, small_blocks));
  struct mutation {
    std::size_t at;
    std::uint8_t value;
    exfat::error want;
  };
  const mutation cases[] = {
      {0, 0xe9, exfat::error::not_exfat},  // jump
      {3, 'F', exfat::error::not_exfat},   // file system name
      {20, 1, exfat::error::not_exfat},    // MustBeZero
      {108, 8, exfat::error::not_exfat},   // sector shift under 9
      {108, 13, exfat::error::not_exfat},  // over 12
      {109, 17, exfat::error::not_exfat},  // cluster over 32 MiB
      {110, 0, exfat::error::not_exfat},   // no FAT
      {110, 3, exfat::error::not_exfat},   // three
      {106, 1, exfat::error::not_exfat},   // active FAT 1 of 1
      {80, 10, exfat::error::not_exfat},   // FAT offset under 24
      {92, 0xff, exfat::error::not_exfat}, // clusters past the volume
      {96, 0, exfat::error::not_exfat},    // root cluster 0
      {105, 2, exfat::error::unsupported}, // revision 2.x
      {510, 0, exfat::error::not_exfat},   // signature
      {79, 1, exfat::error::not_exfat},    // a volume longer than the device
  };
  for (const auto& m : cases) {
    std::vector<std::byte> s(s0.begin(), s0.end());
    s[m.at] = std::byte{m.value};
    auto r = exfat::parse_boot_sector(s, 512, small_blocks);
    CHECK(!r);
    if (!r)
      CHECK(r.error() == m.want);
  }
  CHECK(exfat::parse_boot_sector(s0, 4096, small_blocks).error() == exfat::error::unsupported);
  CHECK(exfat::parse_boot_sector(s0.first(100), 512, small_blocks).error() ==
        exfat::error::not_exfat);
}

TEST_CASE("exfat: format by size and mount clean, with the label") {
  for (std::size_t blocks : {small_blocks, mid_blocks}) {
    disk d(blocks);
    auto l = format(d, {.label = "Données"});
    REQUIRE(l);
    CHECK_EQ(l->cluster_bytes, 4096u);
    fs f(d);
    REQUIRE(f.mount());
    CHECK(f.v.label() == "Données");
    CHECK_EQ(f.v.geometry().cluster_count, l->cluster_count);
    CHECK(!f.v.was_dirty());
    const auto r = f.check();
    expect_clean(r);
    CHECK_EQ(r.used_clusters, 3u); // bitmap, up-case table, root
    CHECK_EQ(r.files, 0u);
    REQUIRE(f.unmount());
  }
  disk tiny(1024);
  CHECK(format(tiny).error() == exfat::error::invalid_argument); // under 1 MiB
  disk four_k(small_blocks, true, 4096);
  REQUIRE(format(four_k));
  fs f(four_k);
  REQUIRE(f.mount());
  REQUIRE(f.put("/a file in 4 KiB sectors", pattern(1, 10000)));
  CHECK(same(f.get("/A FILE IN 4 KIB SECTORS"), pattern(1, 10000)));
  expect_clean(f.check());
}

TEST_CASE("exfat: mount refuses what is not exFAT, a second mount, and damaged tables") {
  {
    disk d(small_blocks);
    fs f(d);
    CHECK(f.mount().error() == exfat::error::not_exfat);
  }
  disk d(small_blocks);
  REQUIRE(format(d));
  {
    fs f(d);
    REQUIRE(f.mount());
    CHECK(f.mount().error() == exfat::error::invalid_argument);
  }
  // The up-case table's checksum.
  {
    disk bad(d.media);
    fs probe(bad);
    REQUIRE(probe.mount({.read_only = true}));
    const std::uint64_t lba = probe.v.geometry().cluster_sector(3); // after a one-cluster bitmap
    bad.media[lba * 512 + 2] ^= std::byte{1};
    disk again(bad.media);
    fs f(again);
    CHECK(f.mount().error() == exfat::error::corrupt);
  }
  // Room for fewer mappings than the table has.
  {
    disk again(d.media);
    fs f(again);
    f.room.resize(10);
    CHECK(f.mount().error() == exfat::error::unsupported);
  }
}

TEST_CASE("exfat: a damaged main boot region mounts from the backup; both damaged do not") {
  disk d(small_blocks);
  REQUIRE(format(d));
  {
    fs f(d);
    REQUIRE(f.mount());
    REQUIRE(f.put("/x", text("data")));
    REQUIRE(f.unmount());
  }
  auto img = d.media;
  img[3 * 512 + 7] ^= std::byte{0x10}; // an extended boot sector: the main checksum fails
  {
    disk one(img);
    fs f(one);
    REQUIRE(f.mount());
    CHECK(f.v.geometry().from_backup);
    CHECK(same(f.get("/x"), text("data")));
    const auto r = f.check();
    CHECK_EQ(r.bad_boot_regions, 1u);
    REQUIRE(f.unmount());
    // Nothing was written into the damaged main region.
    CHECK(one.media[3 * 512 + 7] == img[3 * 512 + 7]);
  }
  img[15 * 512 + 7] ^= std::byte{0x10}; // and the backup
  disk both(img);
  fs f(both);
  CHECK(f.mount().error() == exfat::error::not_exfat);
}

TEST_CASE("exfat: VolumeDirty is set while mounted, cleared by unmount, kept once found") {
  disk d(small_blocks);
  REQUIRE(format(d));
  const auto flags = [&] { return load_le16(d.media.data() + 106); };
  {
    fs f(d);
    REQUIRE(f.mount());
    CHECK((flags() & exfat::volume_flag::dirty) != 0); // durable at once (flushed)
    REQUIRE(f.unmount());
    CHECK((flags() & exfat::volume_flag::dirty) == 0);
  }
  {
    fs f(d);
    REQUIRE(f.mount({.read_only = true}));
    CHECK((flags() & exfat::volume_flag::dirty) == 0); // read-only: untouched
    REQUIRE(f.unmount());
  }
  {
    fs f(d);
    REQUIRE(f.mount());
    // Not unmounted: dropped. The next mount finds it dirty and leaves it so.
  }
  fs f(d);
  REQUIRE(f.mount());
  CHECK(f.v.was_dirty());
  CHECK(f.check().dirty);
  REQUIRE(f.unmount());
  CHECK((flags() & exfat::volume_flag::dirty) != 0);
  // The boot checksum does not cover the flag: the volume still mounts.
  fs again(d);
  REQUIRE(again.mount());
}

// --- files --------------------------------------------------------------------------------------

namespace {
template <class V>
void file_operations(disk& d) {
  fs<V> f(d);
  REQUIRE(f.mount());
  const std::uint32_t cb = f.v.geometry().cluster_bytes;
  // Create, write, read back; a long name, case-insensitive lookup (ASCII and Latin-1).
  const auto a = pattern(1, 3 * cb + 100);
  REQUIRE(f.put("/A file with a fairly long name, été.txt", a));
  CHECK(same(f.get("/a FILE with a fairly long NAME, ÉTÉ.TXT"), a));
  auto e = f.stat("/A file with a fairly long name, été.txt");
  REQUIRE(e);
  CHECK(e->contiguous); // written in one go into a fresh volume
  CHECK_EQ(e->size, a.size());
  CHECK_EQ(e->valid, a.size());
  // Reads at offsets.
  auto h = f.open("/A file with a fairly long name, été.txt");
  REQUIRE(h);
  auto part = f.read(*h, cb - 10, 30);
  REQUIRE(part);
  CHECK(std::equal(part->begin(), part->end(), a.begin() + cb - 10));
  auto past = f.read(*h, a.size(), 30);
  REQUIRE(past);
  CHECK(past->empty());
  // Overwrite in the middle, append, a gap that reads as zeros.
  auto want = a;
  const auto mid = pattern(2, 600);
  REQUIRE(f.write(*h, 900, mid));
  std::copy(mid.begin(), mid.end(), want.begin() + 900);
  const auto tail = pattern(3, 2 * cb);
  REQUIRE(f.write(*h, want.size(), tail));
  want.insert(want.end(), tail.begin(), tail.end());
  REQUIRE(f.write(*h, want.size() + 5000, text("end")));
  want.resize(want.size() + 5000);
  want.insert(want.end(), {std::byte{'e'}, std::byte{'n'}, std::byte{'d'}});
  CHECK(same(f.get("/A file with a fairly long name, été.txt"), want));
  // Truncate down, to a cluster boundary, up (the new bytes are zeros, past the valid
  // data length) and to zero.
  REQUIRE(f.truncate(*h, cb + 7));
  want.resize(cb + 7);
  CHECK(same(f.get("/A file with a fairly long name, été.txt"), want));
  REQUIRE(f.truncate(*h, cb));
  want.resize(cb);
  REQUIRE(f.truncate(*h, 3 * cb + 1));
  want.resize(3 * cb + 1);
  e = f.stat("/A file with a fairly long name, été.txt");
  REQUIRE(e);
  CHECK_EQ(e->size, 3u * cb + 1);
  CHECK_EQ(e->valid, cb);
  CHECK(same(f.get("/A file with a fairly long name, été.txt"), want));
  REQUIRE(f.write(*h, 2 * cb, text("xy"))); // inside the zeros: the gap is zero-filled
  want[2 * cb] = std::byte{'x'};
  want[2 * cb + 1] = std::byte{'y'};
  CHECK(same(f.get("/A file with a fairly long name, été.txt"), want));
  expect_clean(f.check());
  REQUIRE(f.truncate(*h, 0));
  CHECK(same(f.get("/A file with a fairly long name, été.txt"), {}));
  // Open modes.
  CHECK(f.open("/missing").error() == exfat::error::not_found);
  CHECK(f.open("/A FILE WITH A FAIRLY LONG NAME, ÉTÉ.TXT", {.create = true, .exclusive = true})
            .error() == exfat::error::exists);
  auto ro = f.open("/A file with a fairly long name, été.txt", {.write = false});
  REQUIRE(ro);
  CHECK(f.write(*ro, 0, text("no")).error() == exfat::error::read_only);
  REQUIRE(f.put("/short", text("x")));
  auto t = f.open("/short", {.truncate = true});
  REQUIRE(t);
  CHECK_EQ(t->size, 0u);
  // Names the volume refuses.
  CHECK(f.create("/bad:name").error() == exfat::error::invalid_name);
  CHECK(f.create("/..").error() == exfat::error::invalid_name);
  CHECK(f.create(std::string(256, 'n')).error() == exfat::error::invalid_name);
  REQUIRE(f.put("/" + std::string(255, 'n'), text("longest")));
  CHECK(same(f.get("/" + std::string(255, 'N')), text("longest")));
  // Remove gives the clusters back (the entry made first: the directory may grow for it).
  REQUIRE(f.create("/big"));
  const auto before = f.check();
  REQUIRE(f.put("/big", pattern(4, 5 * cb)));
  CHECK_EQ(f.check().used_clusters, before.used_clusters + 5);
  REQUIRE(f.remove("/BIG"));
  CHECK(f.stat("/big").error() == exfat::error::not_found);
  const auto after = f.check();
  CHECK_EQ(after.used_clusters, before.used_clusters);
  expect_clean(after);
  REQUIRE(f.unmount());
}
} // namespace

TEST_CASE("exfat: files: write, read, overwrite, gaps, truncate, open modes, remove") {
  disk d(small_blocks);
  REQUIRE(format(d, tiny_clusters()));
  file_operations<vol_t>(d);
  disk d2(mid_blocks);
  REQUIRE(format(d2));
  file_operations<vol_t>(d2);
}

TEST_CASE("exfat: a four-sector cache: every eviction path, the same results") {
  disk d(small_blocks);
  REQUIRE(format(d, tiny_clusters()));
  file_operations<small_vol>(d);
  disk d2(mid_blocks);
  REQUIRE(format(d2));
  file_operations<small_vol>(d2);
}

TEST_CASE("exfat: contiguous files become FAT chains when they cannot grow in place") {
  disk d(small_blocks);
  REQUIRE(format(d, tiny_clusters()));
  fs f(d);
  REQUIRE(f.mount());
  const std::uint32_t cb = f.v.geometry().cluster_bytes;
  {
    // Appends with the next clusters free grow the run in place: no chain, even when the
    // allocator's next pick is elsewhere (the cluster after /c was taken and given back).
    auto c = f.create("/c");
    REQUIRE(c);
    std::vector<std::byte> wc = pattern(29, cb);
    REQUIRE(f.write(*c, 0, wc));
    REQUIRE(f.put("/y", pattern(28, 2 * cb)));
    REQUIRE(f.put("/z", pattern(27, cb)));
    REQUIRE(f.remove("/y"));
    for (std::uint32_t i = 0; i < 2; ++i) {
      const auto p = pattern(30 + i, i == 0 ? cb : 5); // into /y's two clusters
      REQUIRE(f.write(*c, wc.size(), p));
      wc.insert(wc.end(), p.begin(), p.end());
    }
    CHECK_EQ(f.v.stats().conversions, 0u);
    CHECK(f.stat("/c")->contiguous);
    CHECK(same(f.get("/c"), wc));
    REQUIRE(f.remove("/c"));
    REQUIRE(f.remove("/z"));
  }
  auto a = f.create("/a");
  auto b = f.create("/b");
  REQUIRE(a);
  REQUIRE(b);
  std::vector<std::byte> wa, wb;
  for (std::uint32_t i = 0; i < 6; ++i) { // interleaved: each append lands after the other's
    const auto pa = pattern(10 + i, cb);
    const auto pb = pattern(20 + i, cb + 3);
    REQUIRE(f.write(*a, wa.size(), pa));
    REQUIRE(f.write(*b, wb.size(), pb));
    wa.insert(wa.end(), pa.begin(), pa.end());
    wb.insert(wb.end(), pb.begin(), pb.end());
  }
  CHECK(f.v.stats().conversions >= 2);
  CHECK(!f.stat("/a")->contiguous);
  CHECK(!f.stat("/b")->contiguous);
  CHECK(same(f.get("/a"), wa));
  CHECK(same(f.get("/b"), wb));
  expect_clean(f.check());
  // A chain truncated in the middle ends there; the rest goes back to the bitmap.
  const auto used = f.check().used_clusters;
  REQUIRE(f.truncate(*a, 2 * cb + 1));
  wa.resize(2 * cb + 1);
  CHECK(same(f.get("/a"), wa));
  const auto r = f.check();
  expect_clean(r);
  CHECK_EQ(r.used_clusters, used - 3);
  // Read back after a remount, from the media.
  REQUIRE(f.unmount());
  fs g(d);
  REQUIRE(g.mount());
  CHECK(same(g.get("/a"), wa));
  CHECK(same(g.get("/b"), wb));
}

TEST_CASE("exfat: entry sets this library writes stay within one sector") {
  disk d(small_blocks);
  REQUIRE(format(d, tiny_clusters()));
  fs f(d);
  REQUIRE(f.mount());
  for (int i = 0; i < 40; ++i) {
    const std::string name =
        "/" + std::string(static_cast<std::size_t>(5 + (i * 37) % 90), 'q') + std::to_string(i);
    REQUIRE(f.put(name, text("s")));
    auto e = f.stat(name);
    REQUIRE(e);
    for (std::uint8_t k = 1; k < e->slot_count; ++k)
      CHECK_EQ(e->slots[k].lba, e->slots[0].lba);
  }
  expect_clean(f.check());
}

TEST_CASE("exfat: directories: nesting, growth past a cluster, listing, removal") {
  disk d(small_blocks);
  REQUIRE(format(d, tiny_clusters()));
  fs f(d);
  REQUIRE(f.mount());
  REQUIRE(f.mkdir("/a"));
  REQUIRE(f.mkdir("/a/b"));
  REQUIRE(f.mkdir("/a/b/c"));
  REQUIRE(f.put("/a/b/c/deep.txt", text("deep")));
  CHECK(same(f.get("/A/B/C/DEEP.TXT"), text("deep")));
  CHECK(f.mkdir("/a").error() == exfat::error::exists);
  CHECK(f.mkdir("/missing/x").error() == exfat::error::not_found);
  CHECK(f.open("/a/b/c/deep.txt/x").error() == exfat::error::not_dir);
  CHECK(f.remove("/a/b").error() == exfat::error::not_empty);
  auto dir = f.open("/a");
  REQUIRE(dir);
  std::vector<std::byte> buf(10);
  CHECK(f.read(*dir, 0, 10).error() == exfat::error::is_dir);
  // Growth: 512-byte clusters hold 16 entries, so a directory of 40 three-entry sets takes
  // eight clusters (one set a sector... no: sets do not cross sectors, five a sector).
  std::vector<std::string> names;
  for (int i = 0; i < 40; ++i) {
    names.push_back("entry " + std::to_string(i));
    REQUIRE(f.put("/a/" + names.back(), pattern(static_cast<std::uint32_t>(i), 10)));
  }
  auto listed = f.list("/a");
  CHECK_EQ(listed.size(), 41u); // and "b"
  for (const auto& n : names)
    CHECK(std::find(listed.begin(), listed.end(), n) != listed.end());
  auto st = f.stat("/a");
  REQUIRE(st);
  CHECK(st->size > f.v.geometry().cluster_bytes);
  expect_clean(f.check());
  // The root grows too.
  for (int i = 0; i < 40; ++i)
    REQUIRE(f.put("/root entry " + std::to_string(i), text("r")));
  CHECK_EQ(f.list("/").size(), 41u);
  expect_clean(f.check());
  REQUIRE(f.unmount());
  fs g(d);
  REQUIRE(g.mount());
  CHECK_EQ(g.list("/").size(), 41u);
  CHECK(same(g.get("/a/entry 39"), pattern(39, 10)));
  // Emptied, then removed.
  for (const auto& n : names)
    REQUIRE(g.remove("/a/" + n));
  REQUIRE(g.remove("/a/b/c/deep.txt"));
  REQUIRE(g.remove("/a/b/c"));
  REQUIRE(g.remove("/a/b"));
  REQUIRE(g.remove("/a"));
  expect_clean(g.check());
}

// A directory's set lives in its parent's cluster; when that cluster has no free run (and
// the parent is not the root), growing the directory updates its set in place.
TEST_CASE("exfat: a directory grows when its parent has no room for a copy of its set") {
  disk d(small_blocks);
  REQUIRE(format(d, tiny_clusters()));
  fs f(d);
  REQUIRE(f.mount());
  const std::uint32_t cb = f.v.geometry().cluster_bytes;
  REQUIRE(cb == 512u);
  REQUIRE(f.mkdir("/p"));
  REQUIRE(f.mkdir("/p/q"));
  for (int i = 0; i < 4; ++i) // five three-entry sets: /p's one cluster has one free entry
    REQUIRE(f.put("/p/f" + std::to_string(i), text("p")));
  const auto p_before = f.stat("/p");
  REQUIRE(p_before);
  std::vector<std::string> names;
  for (int i = 0; i < 12; ++i) { // past /q's first cluster
    names.push_back("g" + std::to_string(i));
    REQUIRE(f.put("/p/q/" + names.back(), pattern(static_cast<std::uint32_t>(i), 9)));
  }
  CHECK_EQ(f.stat("/p")->size, p_before->size); // /p did not grow
  CHECK(f.stat("/p/q")->size > cb);
  CHECK_EQ(f.list("/p/q").size(), names.size());
  expect_clean(f.check());
  REQUIRE(f.unmount());
  fs g(d);
  REQUIRE(g.mount());
  CHECK_EQ(g.list("/p/q").size(), names.size());
  CHECK(same(g.get("/p/q/g11"), pattern(11, 9)));
  expect_clean(g.check());
}

TEST_CASE("exfat: rename within and across directories") {
  disk d(small_blocks);
  REQUIRE(format(d, tiny_clusters()));
  fs f(d);
  REQUIRE(f.mount());
  REQUIRE(f.put("/old name.txt", pattern(1, 3000)));
  REQUIRE(f.rename("/old name.txt", "/new name.txt"));
  CHECK(f.stat("/old name.txt").error() == exfat::error::not_found);
  CHECK(same(f.get("/new name.txt"), pattern(1, 3000)));
  // A change of case only.
  REQUIRE(f.rename("/new name.txt", "/NEW NAME.TXT"));
  CHECK(f.list("/") == std::vector<std::string>{"NEW NAME.TXT"});
  // Across directories, with a directory and its contents.
  REQUIRE(f.mkdir("/d1"));
  REQUIRE(f.mkdir("/d1/inner"));
  REQUIRE(f.put("/d1/inner/f", text("inside")));
  REQUIRE(f.mkdir("/d2"));
  REQUIRE(f.rename("/NEW NAME.TXT", "/d2/moved.txt"));
  REQUIRE(f.rename("/d1/inner", "/d2/inner moved"));
  CHECK(same(f.get("/d2/inner moved/f"), text("inside")));
  CHECK(same(f.get("/d2/moved.txt"), pattern(1, 3000)));
  CHECK(f.list("/d1").empty());
  // Refused: onto an existing name, a directory into itself or below it, a missing source.
  REQUIRE(f.put("/d2/other", text("o")));
  CHECK(f.rename("/d2/other", "/d2/moved.txt").error() == exfat::error::exists);
  CHECK(f.rename("/d2", "/d2/inner moved/d2").error() == exfat::error::invalid_argument);
  CHECK(f.rename("/missing", "/x").error() == exfat::error::not_found);
  expect_clean(f.check());
}

TEST_CASE("exfat: no space: a write that does not fit changes nothing") {
  disk d(small_blocks);
  REQUIRE(format(d, tiny_clusters()));
  fs f(d);
  REQUIRE(f.mount());
  const std::uint32_t cb = f.v.geometry().cluster_bytes;
  REQUIRE(f.put("/a", pattern(1, 2 * cb)));
  REQUIRE(f.put("/spacer", pattern(2, cb))); // so /a cannot grow in place
  const auto before = f.check();
  auto a = f.open("/a");
  REQUIRE(a);
  const std::size_t too_much = (std::size_t{before.free_clusters} + 1) * cb;
  CHECK(f.write(*a, a->size, pattern(3, too_much)).error() == exfat::error::no_space);
  CHECK_EQ(a->size, 2u * cb);
  CHECK(a->contiguous); // the conversion was undone with the clusters
  const auto after = f.check();
  CHECK_EQ(after.free_clusters, before.free_clusters);
  expect_clean(after);
  CHECK(same(f.get("/a"), pattern(1, 2 * cb)));
  // A truncate that does not fit, and one past the volume.
  CHECK(f.truncate(*a, too_much + 2 * cb).error() == exfat::error::no_space);
  CHECK(f.truncate(*a, std::uint64_t{1} << 40).error() == exfat::error::no_space);
  CHECK_EQ(f.check().free_clusters, before.free_clusters);
  // What fits, fits exactly.
  REQUIRE(f.write(*a, a->size, pattern(3, std::size_t{before.free_clusters} * cb)));
  CHECK_EQ(f.check().free_clusters, 0u);
  expect_clean(f.check());
  CHECK(f.mkdir("/nowhere").error() == exfat::error::no_space);
  expect_clean(f.check());
}

TEST_CASE("exfat: a failing device gives io, and a read-only mount refuses writes") {
  disk d(small_blocks);
  REQUIRE(format(d));
  {
    fs f(d);
    REQUIRE(f.mount());
    REQUIRE(f.put("/x", pattern(1, 9000)));
    REQUIRE(f.unmount());
  }
  {
    fs f(d);
    d.dev.fail_next(1);
    CHECK(f.mount().error() == exfat::error::io);
  }
  {
    fs f(d);
    REQUIRE(f.mount());
    d.dev.fail_reads(0, small_blocks);
    CHECK(f.get("/x").error() == exfat::error::io);
    d.dev.fail_reads(0, 0);
    auto h = f.open("/x");
    REQUIRE(h);
    d.dev.fail_writes(0, small_blocks);
    CHECK(!f.write(*h, 0, pattern(2, 9000)) || !f.sync());
    d.dev.fail_writes(0, 0);
  }
  fs f(d);
  REQUIRE(f.mount({.read_only = true}));
  CHECK(f.create("/new").error() == exfat::error::read_only);
  CHECK(f.mkdir("/new").error() == exfat::error::read_only);
  CHECK(f.remove("/x").error() == exfat::error::read_only);
  CHECK(f.rename("/x", "/y").error() == exfat::error::read_only);
  auto h = f.open("/x");
  REQUIRE(h);
  CHECK(f.write(*h, 0, text("no")).error() == exfat::error::read_only);
  CHECK(f.truncate(*h, 0).error() == exfat::error::read_only);
  CHECK(same(f.get("/x"), pattern(1, 9000)));
}

// --- the checker --------------------------------------------------------------------------------

namespace {
// A volume with a contiguous file, a chained file and a directory, unmounted.
struct damaged {
  damaged() : d(small_blocks) {
    REQUIRE(format(d, tiny_clusters()));
    fs f(d);
    REQUIRE(f.mount());
    cb = f.v.geometry().cluster_bytes;
    l = f.v.geometry();
    REQUIRE(f.put("/contig", pattern(1, 3 * cb)));
    auto a = f.create("/chain");
    REQUIRE(a);
    REQUIRE(f.write(*a, 0, pattern(2, cb)));
    REQUIRE(f.put("/spacer", pattern(3, cb)));
    REQUIRE(f.write(*a, cb, pattern(4, 2 * cb))); // now a chain
    REQUIRE(f.mkdir("/dir"));
    REQUIRE(f.put("/dir/inner", text("i")));
    contig = *f.stat("/contig");
    chain = *f.stat("/chain");
    REQUIRE(!chain.contiguous);
    expect_clean(f.check());
    REQUIRE(f.unmount());
  }
  exfat::check_report check() {
    disk copy(d.media);
    fs f(copy);
    REQUIRE(f.mount({.read_only = true}));
    return f.check();
  }
  // Repairs a copy, then checks it again from a new mount (what the repair made durable).
  exfat::check_report repaired(exfat::repair_report* out = nullptr) {
    disk copy(d.media);
    {
      fs f(copy);
      REQUIRE(f.mount());
      std::vector<std::uint64_t> bits(exfat::check_bitmap_words(f.v.geometry()));
      REQUIRE(wait(copy.dev, exfat::repair(f.v, std::span(bits), out)));
      REQUIRE(f.unmount());
    }
    fs f(copy);
    REQUIRE(f.mount({.read_only = true}));
    return f.check();
  }
  std::size_t bitmap_byte(std::uint32_t c) const {
    return static_cast<std::size_t>(l.cluster_sector(2)) * 512 + (c - 2) / 8;
  }
  void set_bit(std::uint32_t c, bool on) {
    auto& b = d.media[bitmap_byte(c)];
    const auto m = std::byte{static_cast<std::uint8_t>(1u << ((c - 2) % 8))};
    b = on ? (b | m) : (b & ~m);
  }
  void reseal(const exfat::entry_info& e) { // recompute the set checksum after a patch
    std::vector<std::byte> set(std::size_t{e.slot_count} * 32);
    for (std::uint8_t k = 0; k < e.slot_count; ++k)
      std::memcpy(set.data() + 32 * k, d.media.data() + entry_offset(e, k), 32);
    store_le16(d.media.data() + entry_offset(e) + 2, exfat::set_checksum(set));
  }
  disk d;
  std::uint32_t cb = 0;
  exfat::layout l;
  exfat::entry_info contig, chain;
};
} // namespace

// Each kind of damage: what check() counts, and that repair() leaves a volume check() finds
// clean (from a new mount: the repair is durable).
TEST_CASE("exfat: the checker finds each kind of damage, and repair fixes it") {
  {
    damaged v;
    expect_clean(v.check());
    exfat::repair_report fixed;
    expect_clean(v.repaired(&fixed));
    CHECK(!fixed.changed()); // nothing to do on a clean volume
  }
  { // a cluster the bitmap marks that nothing uses
    damaged v;
    v.set_bit(v.l.cluster_count, true);
    CHECK_EQ(v.check().lost_clusters, 1u);
    exfat::repair_report fixed;
    expect_clean(v.repaired(&fixed));
    CHECK_EQ(fixed.clusters_freed, 1u);
  }
  { // a file's cluster the bitmap calls free
    damaged v;
    v.set_bit(v.contig.first_cluster + 1, false);
    CHECK_EQ(v.check().unallocated_in_use, 1u);
    exfat::repair_report fixed;
    expect_clean(v.repaired(&fixed));
    CHECK_EQ(fixed.bits_set, 1u);
  }
  { // a set checksum that does not match
    damaged v;
    v.d.media[entry_offset(v.contig, 2) + 2] ^= std::byte{1};
    const auto r = v.check();
    CHECK_EQ(r.bad_sets, 1u);
    CHECK_EQ(r.lost_clusters, 3u); // its clusters are reached by nothing now
    exfat::repair_report fixed;
    expect_clean(v.repaired(&fixed));
    CHECK_EQ(fixed.broken_removed, 1u);
    CHECK_EQ(fixed.clusters_freed, 3u);
  }
  { // a name hash that does not match
    damaged v;
    v.d.media[entry_offset(v.contig, 1) + 4] ^= std::byte{1};
    v.reseal(v.contig);
    CHECK_EQ(v.check().bad_hashes, 1u);
    expect_clean(v.repaired());
  }
  { // two files sharing clusters
    damaged v;
    store_le32(v.d.media.data() + entry_offset(v.chain, 1) + 20, v.contig.first_cluster + 1);
    v.d.media[entry_offset(v.chain, 1) + 1] = std::byte{3}; // NoFatChain
    v.reseal(v.chain);
    const auto r = v.check();
    CHECK(r.cross_links >= 1);
    expect_clean(v.repaired());
  }
  { // P12S-3: two sets with the same first cluster, as a cut rename leaves them (one file,
    // two names) or as two files sharing their clusters: the structures cannot tell them
    // apart, and removing either frees what the other uses, so it is a cross-link.
    damaged v;
    store_le32(v.d.media.data() + entry_offset(v.chain, 1) + 20, v.contig.first_cluster);
    v.d.media[entry_offset(v.chain, 1) + 1] = std::byte{3};
    v.reseal(v.chain);
    CHECK_EQ(v.check().cross_links, 1u);
    exfat::repair_report fixed;
    expect_clean(v.repaired(&fixed));
    CHECK_EQ(fixed.sets_removed, 1u); // the second set goes; the first keeps the clusters
  }
  { // a chain longer than the data length
    damaged v;
    store_le64(v.d.media.data() + entry_offset(v.chain, 1) + 24, v.cb + 1);
    store_le64(v.d.media.data() + entry_offset(v.chain, 1) + 8, v.cb + 1);
    v.reseal(v.chain);
    CHECK_EQ(v.check().size_mismatches, 1u);
    exfat::repair_report fixed;
    expect_clean(v.repaired(&fixed));
    CHECK_EQ(fixed.chains_cut, 1u);
  }
  { // a chain that runs into a cluster out of range
    damaged v;
    const std::size_t fat = static_cast<std::size_t>(v.l.fat_offset) * 512;
    store_le32(v.d.media.data() + fat + 4 * std::size_t{v.chain.first_cluster}, 0xfffffff0u);
    CHECK_EQ(v.check().bad_chains, 1u);
    exfat::repair_report fixed;
    expect_clean(v.repaired(&fixed));
    CHECK_EQ(fixed.sets_rewritten, 1u); // the length cut to the one cluster there is
  }
  { // a valid data length past the data length
    damaged v;
    store_le64(v.d.media.data() + entry_offset(v.contig, 1) + 8, 4 * v.cb);
    v.reseal(v.contig);
    CHECK_EQ(v.check().size_mismatches, 1u);
    expect_clean(v.repaired());
  }
  { // a secondary entry outside any set
    damaged v;
    v.d.media[entry_offset(v.contig, 0)] = std::byte{0x05}; // the file entry deleted
    const auto r = v.check();
    CHECK(r.orphan_entries >= 2);
    expect_clean(v.repaired());
  }
}

// P12S-20: a system cluster (here the root's) whose bitmap bit is clear would go to the
// next allocation, and mkdir zeroes what it takes. The writable mount asks for repair.
TEST_CASE("exfat: a system cluster the bitmap calls free needs repair before writes") {
  damaged v;
  v.set_bit(v.l.root_cluster, false);
  disk d(v.d.media); // a fresh device: the edit is what it reads
  {
    fs f(d);
    REQUIRE(f.mount());
    CHECK(!f.v.was_dirty());
    CHECK(f.v.needs_repair());
    CHECK(f.mkdir("/new").error() == exfat::error::needs_repair);
    std::vector<std::uint64_t> bits(exfat::check_bitmap_words(f.v.geometry()));
    exfat::repair_report fixed;
    REQUIRE(wait(d.dev, exfat::repair(f.v, std::span(bits), &fixed)));
    CHECK_EQ(fixed.bits_set, 1u);
    REQUIRE(f.mkdir("/new"));
    REQUIRE(f.unmount());
  }
  fs f(d);
  REQUIRE(f.mount());
  CHECK(!f.v.needs_repair());
  expect_clean(f.check());
  CHECK(same(f.get("/contig"), pattern(1, 3 * v.cb)));
}

// P12S-22: an entry may claim a length up to 2^64 - 1; a read past 2^(32 + cluster shift)
// used to wrap its cluster index to a low one and return the file's first bytes.
TEST_CASE("exfat: a read past 2^32 clusters is corrupt, not a wrapped cluster") {
  damaged v;
  const std::uint64_t huge = std::uint64_t{1} << 42;
  store_le64(v.d.media.data() + entry_offset(v.chain, 1) + 8, huge);
  store_le64(v.d.media.data() + entry_offset(v.chain, 1) + 24, huge);
  v.reseal(v.chain);
  disk d(v.d.media);
  fs f(d);
  REQUIRE(f.mount({.read_only = true}));
  auto h = f.open("/chain", {.write = false});
  REQUIRE(h);
  const std::uint64_t wrap = std::uint64_t{1} << (32 + v.l.cluster_shift);
  CHECK_EQ(h->size, huge);
  const auto r = f.read(*h, wrap, 10);
  CHECK(!r && r.error() == exfat::error::corrupt);
}

TEST_CASE("exfat: reading a corrupt volume ends with corrupt, never a hang") {
  damaged v;
  // The chain's second link points back at its first: a loop.
  const std::size_t fat = static_cast<std::size_t>(v.l.fat_offset) * 512;
  const std::uint32_t c0 = v.chain.first_cluster;
  const std::uint32_t c1 = load_le32(v.d.media.data() + fat + 4 * std::size_t{c0});
  store_le32(v.d.media.data() + fat + 4 * std::size_t{c1}, c0);
  disk copy(v.d.media);
  fs f(copy);
  REQUIRE(f.mount());
  const auto got = f.get("/chain"); // reads three clusters along a two-cluster loop
  CHECK(got.has_value());           // bounded by the size: the loop is read, not followed forever
  const auto r = f.check();
  CHECK(r.cross_links >= 1);
  // A contiguous file running off the end of the volume.
  store_le32(v.d.media.data() + entry_offset(v.contig, 1) + 20, v.l.cluster_count);
  v.reseal(v.contig);
  disk off(v.d.media);
  fs g(off);
  REQUIRE(g.mount());
  auto c = g.get("/contig");
  REQUIRE(!c);
  CHECK(c.error() == exfat::error::corrupt);
  CHECK(g.check().bad_chains >= 1);
}

TEST_CASE("exfat: a sync writes data, then bitmap and FAT, then directories, each flushed") {
  disk d(mid_blocks);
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

// --- interop -------------------------------------------------------------------------------------

TEST_CASE("exfat: interop with mkfs.exfat and fsck.exfat") {
  const std::string mkfs = tool("mkfs.exfat"), fsck = tool("fsck.exfat");
  if (mkfs.empty() || fsck.empty())
    SKIP("mkfs.exfat or fsck.exfat (exfatprogs) is not installed");
  struct size_case {
    std::size_t mib;
    const char* extra;
  };
  const size_case cases[] = {
      {8, "-L 'Their label'"}, {8, "-c 512 -U 0123456789abcdef0123456789abcdef"}, {40, "-c 1K"}};
  for (const auto& c : cases) {
    temp_file img;
    {
      std::vector<std::byte> blank(c.mib << 20);
      img.store(blank);
    }
    REQUIRE(sh(mkfs + " " + c.extra + " " + img.path) == 0);
    disk d(img.load());
    {
      fs f(d);
      REQUIRE(f.mount());
      CHECK_EQ(f.v.upcase().size(), 874u); // the full recommended table, decompressed
      if (std::string_view(c.extra).starts_with("-L"))
        CHECK(f.v.label() == "Their label");
      expect_clean(f.check());
      const std::uint32_t cb = f.v.geometry().cluster_bytes;
      // Non-ASCII case folding through their table: Greek and Cyrillic.
      REQUIRE(f.put("/Ωμέγα и Жук.txt", text("unicode")));
      CHECK(same(f.get("/ΩΜΈΓΑ И ЖУК.TXT"), text("unicode")));
      REQUIRE(f.mkdir("/Our Folder"));
      REQUIRE(f.put("/Our Folder/Ours with a long name.txt", text("written by vtr\n")));
      REQUIRE(f.put("/OURS.BIN", pattern(8, 12345)));
      // A chain, a gap, a grown file with valid data short of its length, a rename.
      auto a = f.create("/chained");
      REQUIRE(f.write(*a, 0, pattern(9, cb)));
      REQUIRE(f.put("/spacer", pattern(10, cb)));
      REQUIRE(f.write(*a, cb + 100, pattern(11, 2 * cb)));
      auto g = f.create("/grown");
      REQUIRE(f.write(*g, 0, text("start")));
      REQUIRE(f.truncate(*g, 5 * cb));
      REQUIRE(f.rename("/OURS.BIN", "/Our Folder/renamed.bin"));
      for (int i = 0; i < 30; ++i) // the root grows past its cluster
        REQUIRE(f.put("/many " + std::to_string(i), text("m")));
      REQUIRE(f.remove("/spacer"));
      expect_clean(f.check());
      REQUIRE(f.unmount());
    }
    img.store(d.media);
    const std::string out = capture(fsck + " -n " + img.path);
    CHECK(out.find("clean") != std::string::npos);
    if (out.find("clean") == std::string::npos)
      std::fprintf(stderr, "fsck.exfat: %s\n", out.c_str());
    CHECK_EQ(sh(fsck + " -n " + img.path), 0);
    // Theirs again: the repaired-nothing image still mounts and reads.
    disk again(img.load());
    fs f(again);
    REQUIRE(f.mount());
    CHECK(same(f.get("/our folder/RENAMED.BIN"), pattern(8, 12345)));
  }
  // Our format, checked by fsck.exfat.
  for (const auto o :
       {exfat::format_options{}, tiny_clusters(), exfat::format_options{.label = "VTR TEST"}}) {
    disk d(mid_blocks);
    REQUIRE(format(d, o));
    {
      fs f(d);
      REQUIRE(f.mount());
      REQUIRE(f.put("/hello.txt", text("hi")));
      REQUIRE(f.mkdir("/sub"));
      REQUIRE(f.unmount());
    }
    temp_file img;
    img.store(d.media);
    const std::string out = capture(fsck + " -n " + img.path);
    CHECK(out.find("clean") != std::string::npos);
    if (out.find("clean") == std::string::npos)
      std::fprintf(stderr, "fsck.exfat: %s\n", out.c_str());
    CHECK(out.find("files 1") != std::string::npos);
  }
}

// --- crash consistency ------------------------------------------------------------------------

namespace {

// Files that the workload never touches.
const char* const keep_paths[] = {"/keep/Long kept name.bin", "/keep/K2.TXT", "/root kept.dat"};

std::vector<std::byte> crash_base(std::size_t blocks, exfat::format_options o) {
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

const char* const long_name = "/work/New file with a long name.dat";
const char* const moved_name = "/work/sub/moved.dat";

// What a file the workload changes may hold after a cut and a repair: nothing (when the
// workload creates, removes or renames it, or when a cut tore its entry set, which repair
// removes), or a size of one of its versions, each byte from one of them or zero (beyond
// the valid data length of a set whose stream entry was written before the data).
struct versions {
  std::string path;
  std::vector<std::vector<std::byte>> v;
};
std::vector<versions> workload_files(std::uint32_t cb) {
  std::vector<versions> out;
  out.push_back({"/work/early.txt", {{}, early_data()}});
  out.push_back({long_name, {{}, pattern(301, 2 * cb + 5)}});
  out.push_back({moved_name, {pattern(301, 2 * cb + 5)}});
  auto grown = pattern(203, 100);
  const auto more = pattern(302, 3 * cb);
  auto grown2 = grown;
  grown2.insert(grown2.end(), more.begin(), more.end());
  auto grown3 = grown2;
  const auto more2 = pattern(304, cb);
  grown3.insert(grown3.end(), more2.begin(), more2.end());
  out.push_back({"/work/grow.txt", {grown, grown2, grown3}});
  for (int i = 0; i < 12; ++i)
    out.push_back({"/work/sub/entry number " + std::to_string(i), {{}, pattern(310 + i, 40)}});
  const auto big = pattern(201, 6 * cb);
  out.push_back({"/work/big.bin", {big, {big.begin(), big.begin() + cb + 1}}});
  out.push_back({"/work/old.txt", {pattern(200, 3 * cb)}});
  auto mid = pattern(202, 4 * cb);
  auto mid2 = mid;
  const auto patch = pattern(303, 2 * cb);
  std::copy(patch.begin(), patch.end(), mid2.begin() + cb / 2);
  out.push_back({"/work/mid.bin", {mid, mid2}});
  return out;
}

// Whether `f` holds what `w` allows (see versions).
template <class F>
bool fits(F& f, const versions& w) {
  auto got = f.get(w.path);
  if (!got)
    return got.error() == exfat::error::not_found;
  bool sized = false;
  for (const auto& v : w.v)
    sized |= v.size() == got->size();
  if (!sized)
    return false;
  for (std::size_t i = 0; i < got->size(); ++i) {
    bool ok = (*got)[i] == std::byte{0};
    for (const auto& v : w.v)
      ok |= i < v.size() && v[i] == (*got)[i];
    if (!ok)
      return false;
  }
  return true;
}

// The workload. Returns the device's write count when the mid-way sync returned (0 if it
// failed).
template <class F>
std::uint64_t workload(F& f, std::uint32_t cb) {
  std::uint64_t synced_at = 0;
  (void)f.put("/work/early.txt", early_data());
  if (f.sync())
    synced_at = f.d.dev.stats().writes;
  (void)f.put("/work/New file with a long name.dat", pattern(301, 2 * cb + 5));
  if (auto g = f.open("/work/grow.txt")) // grows in place, then as a chain
    (void)f.write(*g, 100, pattern(302, 3 * cb));
  (void)f.mkdir("/work/sub");
  for (int i = 0; i < 12; ++i)
    (void)f.put("/work/sub/entry number " + std::to_string(i), pattern(310 + i, 40));
  if (auto g = f.open("/work/grow.txt"))
    (void)f.write(*g, 100 + 3 * cb, pattern(304, cb));
  if (auto b = f.open("/work/big.bin"))
    (void)f.truncate(*b, cb + 1);
  (void)f.remove("/work/old.txt");
  if (auto m = f.open("/work/mid.bin"))
    (void)f.write(*m, cb / 2, pattern(303, 2 * cb));
  (void)f.rename(long_name, moved_name); // a cut here may leave both names (P12S-2)
  (void)f.sync();
  return synced_at;
}

struct crash_tally {
  int cuts = 0, runs = 0, lost = 0, size = 0, sets = 0, orphans = 0, twins = 0, dup_sets = 0,
      dirty = 0, clean = 0, repaired = 0, metadata_syncs = 0;
  std::uint64_t writes_lost = 0, writes_torn = 0, writes_kept = 0;
  void print(const char* what) const {
    std::fprintf(stderr,
                 "  exfat crash sweep (%s): %d cuts, %d mounted; unflushed writes kept %llu, "
                 "lost %llu, torn %llu; workloads that synced on a metadata eviction %d; "
                 "volumes clean %d, with lost clusters %d, size mismatches %d, bad entry sets "
                 "%d, orphan entries %d, two sets naming one chain %d (of them a renamed "
                 "file under both names %d), dirty %d; changed by repair %d\n",
                 what, cuts, runs, static_cast<unsigned long long>(writes_kept),
                 static_cast<unsigned long long>(writes_lost),
                 static_cast<unsigned long long>(writes_torn), metadata_syncs, clean, lost, size,
                 sets, orphans, dup_sets, twins, dirty, repaired);
  }
};

// Seeded draws a cut: the default, times VTR_CRASH_DRAWS when set (a soak: e.g. 16).
int draws(int seeds) {
  const char* e = std::getenv("VTR_CRASH_DRAWS");
  const int k = e != nullptr ? std::atoi(e) : 1;
  return seeds * (k > 0 ? k : 1);
}

// A power cut at every `stride`-th write of the workload, `seeds` fault draws each (the
// outcome of every unflushed write), through a volume with a cache of V's size. After
// each cut the volume must mount, and:
//   - before repair: the checker finds only what README "Crash consistency" allows (a
//     cross-link only as the two names of the renamed file); the untouched files and what
//     a completed sync wrote read back exactly; writes are refused (needs_repair);
//   - repair() leaves a volume the checker finds clean, every file the workload touched
//     holds bytes of one of its versions, and the untouched ones are exact;
//   - writes after the repair (the renamed file's other name and two files removed, a new
//     file that reuses what they freed) keep it so: what P12S-2 broke.
template <class V>
void crash_sweep(std::size_t blocks, exfat::format_options o, int stride, int seeds,
                 crash_tally& t) {
  const auto base = crash_base(blocks, o);
  std::uint64_t total = 0, synced_at = 0;
  std::uint32_t cb = 0;
  {
    disk d(base);
    fs<V> f(d);
    REQUIRE(f.mount());
    cb = f.v.geometry().cluster_bytes;
    const std::uint64_t before = d.dev.stats().writes;
    synced_at = workload(f, cb) - before;
    total = d.dev.stats().writes - before;
    t.metadata_syncs += f.v.stats().metadata_evictions != 0;
    REQUIRE(synced_at > 0);
    expect_clean(f.check());
    CHECK(f.v.stats().conversions > 0); // the workload reaches a chain
  }
  REQUIRE(total > 20);
  const auto files = workload_files(cb);
  const auto keep_intact = [cb](fs<V>& f) {
    for (std::uint32_t i = 0; i < 3; ++i)
      CHECK(same(f.get(keep_paths[i]), pattern(100 + i, (i + 1) * cb + 17)));
  };
  const int k = draws(seeds);
  for (std::uint64_t n = 1; n <= total; n += static_cast<std::uint64_t>(stride))
    for (int seed = 0; seed < k; ++seed) {
      ++t.cuts;
      disk d(base);
      {
        fs<V> f(d);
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
      fs<V> f(d);
      const auto m = f.mount();
      CHECK(m.has_value()); // the volume always mounts
      if (!m)
        continue;
      ++t.runs;
      CHECK(f.v.needs_repair());
      const auto refused = f.remove("/work/old.txt");
      CHECK(!refused && refused.error() == exfat::error::needs_repair);
      const auto r = f.check();
      // Never: a cluster in use the bitmap calls free, a broken chain, a bad boot region,
      // damage to a file not touched; a cross-link only as two sets naming one chain (the
      // renamed file's two names, or a growing directory's two sets: point 3), one at most.
      const bool twins = f.stat(long_name) && f.stat(moved_name);
      t.twins += twins;
      t.dup_sets += r.cross_links != 0;
      CHECK(r.cross_links <= 1u);
      if (twins)
        CHECK_EQ(r.cross_links, 1u);
      CHECK_EQ(r.unallocated_in_use, 0u);
      CHECK_EQ(r.bad_chains, 0u);
      CHECK_EQ(r.bad_boot_regions, 0u);
      CHECK_EQ(r.bad_hashes, 0u);
      CHECK_EQ(r.too_deep, 0u);
      keep_intact(f);
      // What a sync that returned made durable stays.
      if (n > synced_at)
        CHECK(same(f.get("/work/early.txt"), early_data()));
      t.lost += r.lost_clusters != 0;
      t.size += r.size_mismatches != 0;
      t.sets += r.bad_sets != 0;
      t.orphans += r.orphan_entries != 0;
      t.dirty += r.dirty;
      t.clean += r.clean();
      // Repaired: clean, every file the workload touched holds one of its versions.
      std::vector<std::uint64_t> bits(exfat::check_bitmap_words(f.v.geometry()));
      exfat::repair_report fixed;
      REQUIRE(wait(d.dev, exfat::repair(f.v, std::span(bits), &fixed)));
      t.repaired += fixed.changed();
      CHECK(!f.v.needs_repair());
      expect_clean(f.check());
      CHECK(!(f.stat(long_name) && f.stat(moved_name)));
      keep_intact(f);
      for (const auto& w : files)
        CHECK(fits(f, w));
      // Writes after the cut: the renamed file's first name goes (as an application
      // finishing the rename would), what is freed is reused, and nothing else changes.
      if (f.stat(moved_name))
        (void)f.remove(long_name);
      (void)f.remove("/work/old.txt");
      (void)f.remove("/work/big.bin");
      CHECK(f.put("/work/after.bin", std::vector<std::byte>(9 * cb, std::byte{0xee})));
      CHECK(f.sync());
      expect_clean(f.check());
      keep_intact(f);
      CHECK(same(f.get("/work/after.bin"), std::vector<std::byte>(9 * cb, std::byte{0xee})));
      for (const auto& w : files)
        if (w.path != "/work/old.txt" && w.path != "/work/big.bin")
          CHECK(fits(f, w));
      CHECK(f.unmount());
    }
}

} // namespace

// P12S-30: several draws a cut, both cache sizes (the four-sector one syncs in the middle
// of operations), writes after the cut, every file checked.
TEST_CASE("exfat: crash consistency: a power cut at every write of a workload") {
  crash_tally t;
  crash_sweep<small_vol>(small_blocks, tiny_clusters(), 1, 3, t);
  crash_sweep<vol_t>(small_blocks, tiny_clusters(), 1, 2, t);
  t.print("512-byte clusters, four- and sixteen-sector caches, 3 and 2 draws a cut");
  CHECK_EQ(t.runs, t.cuts); // every volume mounted
  CHECK(t.cuts > 100);
  CHECK(t.writes_lost > 0);
  CHECK(t.writes_torn > 0);
  CHECK(t.clean > 0);
  CHECK(t.metadata_syncs > 0);
  CHECK(t.lost > 0); // the injector reached the states the README names
  CHECK(t.twins > 0);
  CHECK(t.repaired > 0);
}

TEST_CASE("exfat: crash consistency with 4 KiB clusters (every second write)") {
  crash_tally t;
  crash_sweep<small_vol>(mid_blocks, {}, 2, 1, t);
  t.print("4 KiB clusters, a four-sector cache");
  CHECK_EQ(t.runs, t.cuts);
  CHECK(t.cuts > 10);
  CHECK(t.writes_lost > 0);
}

// A rename cut at every write: the file keeps at least one of its names, with its bytes.
// With both, the volume refuses writes until repair() has removed one; then the review's
// P12S-2 sequence (remove the other name, write a new file into what that freed) leaves
// the file intact: before, removing one name freed clusters the other still used.
TEST_CASE("exfat: a rename cut by power loss leaves one name or both, never neither") {
  disk d0(small_blocks, false);
  REQUIRE(format(d0, tiny_clusters()));
  std::uint32_t cb = 0;
  {
    fs f(d0);
    REQUIRE(f.mount());
    cb = f.v.geometry().cluster_bytes;
    REQUIRE(f.mkdir("/to"));
    REQUIRE(f.put("/from name.bin", pattern(5, 3 * cb)));
    REQUIRE(f.unmount());
  }
  const auto base = d0.media;
  std::uint64_t total = 0;
  {
    disk d(base);
    fs f(d);
    REQUIRE(f.mount());
    const auto before = d.dev.stats().writes;
    REQUIRE(f.rename("/from name.bin", "/to/to name.bin"));
    REQUIRE(f.sync());
    total = d.dev.stats().writes - before;
  }
  REQUIRE(total >= 2);
  int both = 0;
  for (std::uint64_t n = 1; n <= total; ++n)
    for (std::uint64_t seed = 0; seed < 8; ++seed) {
      disk d(base);
      {
        fs f(d);
        REQUIRE(f.mount());
        d.dev.cut_power_after_writes(n, {.seed = n * 31 + seed});
        if (f.rename("/from name.bin", "/to/to name.bin"))
          (void)f.sync();
      }
      d.dev.power_on();
      fs f(d);
      REQUIRE(f.mount());
      const auto old_name = f.get("/from name.bin");
      const auto new_name = f.get("/to/to name.bin");
      CHECK(old_name || new_name);
      if (old_name)
        CHECK(same(old_name, pattern(5, 3 * cb)));
      if (new_name)
        CHECK(same(new_name, pattern(5, 3 * cb)));
      const auto r = f.check();
      both += old_name && new_name;
      // Two names for one file is the duplicate a rename may leave, and only then.
      CHECK_EQ(r.cross_links, old_name && new_name ? 1u : 0u);
      CHECK_EQ(r.unallocated_in_use, 0u);
      CHECK(f.v.needs_repair());
      const auto refused = f.remove("/from name.bin");
      CHECK(!refused && refused.error() == exfat::error::needs_repair);
      std::vector<std::uint64_t> bits(exfat::check_bitmap_words(f.v.geometry()));
      exfat::repair_report fixed;
      REQUIRE(wait(d.dev, exfat::repair(f.v, std::span(bits), &fixed)));
      CHECK_EQ(fixed.sets_removed, old_name && new_name ? 1u : 0u);
      expect_clean(f.check());
      // The application finishes its rename: whichever name is left is the file.
      const bool to = f.stat("/to/to name.bin").has_value();
      if (to)
        (void)f.remove("/from name.bin");
      const char* const kept = to ? "/to/to name.bin" : "/from name.bin";
      CHECK(f.put("/new.bin", std::vector<std::byte>(3 * cb, std::byte{0xee})));
      CHECK(f.sync());
      CHECK(same(f.get(kept), pattern(5, 3 * cb)));
      expect_clean(f.check());
    }
  std::fprintf(stderr, "  exfat rename sweep: %llu writes, %d cuts left both names\n",
               static_cast<unsigned long long>(total), both);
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

// A volume whose only free clusters are those of `/reused` (written with nonzero bytes,
// then removed when `remove_it`), so the next allocation takes them; `/d` is a directory
// made before it, its first cluster full of entry sets.
std::vector<std::byte> full_but_one_file(bool remove_it, std::size_t clusters) {
  disk d(small_blocks);
  REQUIRE(format(d, tiny_clusters()));
  fs f(d);
  REQUIRE(f.mount());
  // A free run before /d's set in the root: when /d grows, the copy of its set lands
  // there, ahead of the old one, so lookups see the new length as soon as it is written.
  REQUIRE(f.put("/hole", text("h")));
  REQUIRE(f.mkdir("/d"));
  REQUIRE(f.remove("/hole"));
  const std::uint32_t cb = f.v.geometry().cluster_bytes;
  make_entries(f, 0, cb / 96); // three-entry sets, five to a 512-byte sector
  REQUIRE(f.list("/d").size() == cb / 96);
  REQUIRE(f.put("/reused", std::vector<std::byte>(clusters * cb, std::byte{0x85})));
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
// shows exactly the issue order. The reused cluster is full of 0x85 bytes (file entries):
// with the directory's new length written before its zeroed cluster, a scan would see them.
TEST_CASE("exfat: a directory grown into a reused cluster never shows its old bytes") {
  const auto base = full_but_one_file(true, 1);
  std::uint64_t total = 0;
  {
    disk d(base, false);
    fs f(d);
    REQUIRE(f.mount());
    const auto before = d.dev.stats().writes;
    make_entries(f, 1000, 2); // into a second cluster
    REQUIRE(f.sync());
    total = d.dev.stats().writes - before;
    CHECK_EQ(f.list("/d").size(), std::size_t{f.v.geometry().cluster_bytes / 96 + 2});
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
    for (const auto& name : f.list("/d"))
      CHECK(name.starts_with("E"));
    const auto r = f.check();
    CHECK_EQ(r.bad_sets, 0u);
    CHECK_EQ(r.orphan_entries, 0u);
    CHECK(r.cross_links <= 1u);         // at most the directory's two sets (README point 3)
    CHECK_EQ(r.bad_chains, 0u);         // the FAT went out before the set naming it
    CHECK_EQ(r.unallocated_in_use, 0u); // and the bitmap
  }
}

// A removed or truncated file's clusters, taken by a new file in the same sync: the
// removal (or the new size) must be durable first, or a cut between the bitmap and the
// directory write leaves the old entry naming the new file's data.
TEST_CASE("exfat: remove and truncate are durable before their clusters are reused") {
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
    const std::vector<std::byte> old(3 * std::size_t{cb}, std::byte{0x85});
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
      const auto r = f.check();
      CHECK_EQ(r.cross_links, 0u);
      CHECK_EQ(r.unallocated_in_use, 0u);
    }
  }
}
