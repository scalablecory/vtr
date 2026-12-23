// fat's runs: whole neighbouring sectors that go between the device and the caller's buffer in
// one request. How many requests a file takes, what a cached sector inside a run does to it, a
// request that fails in the middle, buffers and devices a run does not fit, broken chains, and
// that a file's size never reaches the device before its data. Its own test so that fat_test
// stays below the size limit.
#include "harness.hpp"

#include <vtr/core/endian.hpp>

#include <cstring>
#include <initializer_list>
#include <vector>

using namespace vtr;
using namespace vtr::fat::testing;

namespace {

constexpr std::uint32_t file_sectors = 32;

// A volume whose /run.bin is `file_sectors` neighbouring sectors of pattern(1), all durable, in a
// new mount whose cache holds its chain and, of its sectors, a clean copy of the last.
struct run_file {
  explicit run_file(std::uint32_t bs = 512, block::memory_options o = {})
      : drive(bs == 4096 ? 8192 : fat16_blocks, with(o, bs)), ss(bs),
        bytes(pattern(1, std::size_t{file_sectors} * bs)), files(drive) {
    REQUIRE(format(drive));
    {
      fs made(drive);
      REQUIRE(made.mount());
      REQUIRE(made.put("/run.bin", bytes));
      REQUIRE(made.unmount());
    }
    REQUIRE(files.mount());
    auto opened = files.open("/run.bin");
    REQUIRE(opened);
    handle = *opened;
    REQUIRE(handle.first_cluster != 0);
    REQUIRE(files.read(handle, bytes.size() - 1, 1));
    first = files.vol.geometry().cluster_sector(handle.first_cluster);
  }
  static block::memory_options with(block::memory_options o, std::uint32_t bs) {
    o.block_size = bs;
    o.volatile_cache = false;
    return o;
  }
  // Writes one whole sector, which stays in the cache, and what the file then holds.
  void dirty(std::uint32_t sector) {
    const auto text = pattern(100 + sector, ss);
    const auto writes = drive.dev.stats().writes;
    REQUIRE(files.write(handle, std::uint64_t{sector} * ss, text));
    CHECK_EQ(drive.dev.stats().writes, writes);
    std::copy(text.begin(), text.end(), bytes.begin() + std::ptrdiff_t{sector} * ss);
  }
  std::span<std::byte> on_device(std::uint32_t sector) {
    return std::span(drive.media).subspan((first + sector) * ss, ss);
  }

  disk drive;
  std::uint32_t ss;             // bytes a sector
  std::vector<std::byte> bytes; // what the file holds
  fs<> files;
  fat::file handle;        // of /run.bin
  std::uint64_t first = 0; // the file's first sector on the device
};

// Reads the whole file and returns the requests that took.
std::uint64_t read_whole(run_file& v) {
  const auto before = v.drive.dev.stats().reads;
  CHECK(same(v.files.read(v.handle, 0, v.bytes.size()), v.bytes));
  return v.drive.dev.stats().reads - before;
}

std::vector<std::byte> copy_of(std::span<const std::byte> s) { return {s.begin(), s.end()}; }

} // namespace

TEST_CASE("fat: a contiguous file of 1 MiB takes one request for each device limit or FAT sector") {
  constexpr std::size_t size = std::size_t{1} << 20;
  const auto content = pattern(7, size);
  for (int t = 0; t < 4; ++t) {
    const std::uint32_t bs = t == 3 ? 4096 : 512;
    disk d(t == 0 ? fat12_blocks : t == 1 ? fat16_blocks : t == 2 ? fat32_blocks : 8192, false, bs);
    REQUIRE(format(d, t == 2 ? fat32_options() : fat::format_options{}));
    const std::uint32_t limit = d.dev.geometry().max_transfer_blocks;
    std::uint64_t per_fat_sector = 0;
    {
      fs f(d);
      REQUIRE(f.mount());
      const auto& lay = f.vol.geometry();
      const std::uint64_t bits = lay.type == fat::fat_type::fat12   ? 12
                                 : lay.type == fat::fat_type::fat16 ? 16
                                                                    : 32;
      per_fat_sector = bs * 8 / bits * lay.sectors_per_cluster;
      auto h = f.create("/m.bin");
      REQUIRE(h);
      const auto before = d.dev.stats().writes;
      REQUIRE(f.write(*h, 0, content));
      const std::uint64_t sectors = size / bs;
      // Runs, and on FAT32 the FAT sectors and their copies that the small cache writes back.
      const std::uint64_t fat_sectors = sectors / per_fat_sector + 2;
      CHECK(d.dev.stats().writes - before <= sectors / limit + 6 * fat_sectors);
      REQUIRE(f.unmount());
    }
    fs f(d); // a cold cache
    REQUIRE(f.mount());
    auto h = f.open("/m.bin");
    REQUIRE(h);
    const auto before = d.dev.stats().reads;
    CHECK(same(f.read(*h, 0, size), content));
    const std::uint64_t sectors = size / bs;
    const std::uint64_t fat_sectors = sectors / per_fat_sector + 2;
    CHECK(d.dev.stats().reads - before <= sectors / limit + 2 * fat_sectors + 1);
    expect_clean(f.check());
  }
}

TEST_CASE("fat: a dirty cached sector inside a read run is taken from the cache") {
  struct plan {
    std::initializer_list<std::uint32_t> sectors;
    std::uint64_t requests;
  };
  const plan plans[] = {{{0}, 1}, {{15}, 2}, {{31}, 1}, {{8, 20}, 3}, {{8, 9}, 2}, {{0, 31}, 1}};
  for (const std::uint32_t bs : {512u, 4096u})
    for (const plan& p : plans) {
      run_file v(bs);
      REQUIRE(read_whole(v) == 1);
      for (const std::uint32_t s : p.sectors)
        v.dirty(s);
      CHECK_EQ(read_whole(v), p.requests);
      REQUIRE(v.files.sync());
      for (const std::uint32_t s : p.sectors)
        CHECK(copy_of(v.on_device(s)) == pattern(100 + s, bs));
    }
}

TEST_CASE("fat: a write run replaces the cached copies of its sectors, clean and dirty") {
  run_file v;
  REQUIRE(v.files.read(v.handle, 5 * 512, 10)); // sector 5: a clean copy
  v.dirty(6);
  v.dirty(31);
  v.bytes = pattern(9, v.bytes.size());
  const auto writes = v.drive.dev.stats().writes;
  REQUIRE(v.files.write(v.handle, 0, v.bytes));
  CHECK_EQ(v.drive.dev.stats().writes - writes, 1u);
  for (const std::uint32_t s : {5u, 6u, 31u}) {
    const auto one =
        v.files.read(v.handle, std::uint64_t{s} * 512, 512); // a single sector: by the cache
    CHECK(same(one, std::span(v.bytes).subspan(std::size_t{s} * 512, 512)));
  }
  REQUIRE(v.files.sync());
  for (std::uint32_t s = 0; s < file_sectors; ++s)
    CHECK(std::memcmp(v.on_device(s).data(), v.bytes.data() + std::size_t{s} * 512, 512) == 0);
  expect_clean(v.files.check());
}

TEST_CASE("fat: a write run that fails drops clean copies of its sectors and keeps dirty ones") {
  run_file v;
  REQUIRE(v.files.read(v.handle, 5 * 512, 10)); // sector 5: a clean copy
  v.dirty(6);
  const auto kept = copy_of(std::span(v.bytes).subspan(6 * 512, 512));
  v.drive.dev.fail_writes(v.first + 20, 1);
  const auto wrote = v.files.write(v.handle, 0, pattern(9, v.bytes.size()));
  REQUIRE(!wrote);
  CHECK(wrote.error() == fat::error::io);
  CHECK_EQ(v.handle.size, v.bytes.size());
  // A failed write leaves any bytes on the device: what is read is what is there now.
  const auto unknown = pattern(77, 512);
  std::copy(unknown.begin(), unknown.end(), v.on_device(5).begin());
  CHECK(same(v.files.read(v.handle, 5 * 512, 512), unknown));
  CHECK(same(v.files.read(v.handle, 6 * 512, 512), kept)); // the earlier write is still to come
  v.drive.dev.fail_writes(0, 0);
  REQUIRE(v.files.sync());
  CHECK(copy_of(v.on_device(6)) == kept);
}

TEST_CASE("fat: a read that fails in a later run returns the bytes before it") {
  run_file v(512, {.max_transfer_blocks = 8});
  v.drive.dev.fail_reads(v.first + 20, 1); // in the third of four requests
  std::vector<std::byte> into(v.bytes.size());
  auto [n, l] = wait(v.drive.dev, v.files.vol.read(v.handle, 0, lease::borrow(into)));
  REQUIRE(!n);
  CHECK(n.error() == fat::error::io);
  REQUIRE(l.size() == 16 * 512);
  CHECK(std::memcmp(l.bytes().data(), v.bytes.data(), 16 * 512) == 0);
  v.drive.dev.fail_reads(0, 0);
  CHECK_EQ(read_whole(v), 4u);
}

TEST_CASE("fat: a write that fails in a later run changes no size, and can be made again") {
  run_file v(512, {.max_transfer_blocks = 8});
  auto h = v.files.create("/new.bin");
  REQUIRE(h);
  const auto content = pattern(11, std::size_t{file_sectors} * 512);
  v.drive.dev.fail_writes(v.first + file_sectors, 8192); // past the other file: the new one's
  const auto wrote = v.files.write(*h, 0, content);
  REQUIRE(!wrote);
  CHECK(wrote.error() == fat::error::io);
  CHECK_EQ(h->size, 0u);
  CHECK_EQ(v.files.stat("/new.bin")->size, 0u);
  v.drive.dev.fail_writes(0, 0);
  REQUIRE(v.files.write(*h, 0, content)); // into the clusters the handle already has
  REQUIRE(v.files.sync());
  CHECK(same(v.files.get("/new.bin"), content));
  expect_clean(v.files.check());
}

TEST_CASE("fat: a run is no longer than the device takes, and none for a device of one block") {
  struct plan {
    std::uint32_t limit;
    std::uint64_t requests;
  };
  for (const plan p : {plan{1, 32}, plan{3, 11}, plan{8, 4}, plan{32, 1}}) {
    run_file v(512, {.max_transfer_blocks = p.limit});
    CHECK(read_whole(v) <= p.requests);
    CHECK(p.limit == 1 || read_whole(v) >= p.requests);
    v.bytes = pattern(12, v.bytes.size());
    const auto writes = v.drive.dev.stats().writes;
    REQUIRE(v.files.write(v.handle, 0, v.bytes));
    REQUIRE(v.files.sync());
    CHECK(v.drive.dev.stats().writes - writes <= p.requests + 1); // and the entry
    CHECK(same(v.files.get("/run.bin"), v.bytes));
  }
}

TEST_CASE("fat: a buffer the device cannot take goes through the cache") {
  run_file v(512, {.buffer_alignment = 16});
  struct plan {
    std::size_t at;
    bool run;
  };
  for (const plan p : {plan{0, true}, plan{16, true}, plan{8, false}, plan{1, false}}) {
    std::vector<std::byte> room(v.bytes.size() + 16);
    const auto part = std::span(room).subspan(p.at, v.bytes.size());
    const auto reads = v.drive.dev.stats().reads;
    auto [n, l] = wait(v.drive.dev, v.files.vol.read(v.handle, 0, lease::borrow(part)));
    REQUIRE(n);
    CHECK(copy_of(l.bytes()) == v.bytes);
    CHECK_EQ(v.drive.dev.stats().reads - reads == 1, p.run);
    v.bytes = pattern(20 + static_cast<std::uint32_t>(p.at), v.bytes.size());
    std::copy(v.bytes.begin(), v.bytes.end(), part.begin());
    lease w = lease::borrow(part);
    w.commit(static_cast<std::uint32_t>(part.size()));
    const auto writes = v.drive.dev.stats().writes;
    REQUIRE(wait(v.drive.dev, v.files.vol.write(v.handle, 0, std::move(w))).first);
    CHECK_EQ(v.drive.dev.stats().writes - writes == 1, p.run);
    REQUIRE(v.files.sync());
    CHECK(same(v.files.get("/run.bin"), v.bytes));
  }
}

TEST_CASE("fat: a run ends where the chain breaks, leaves the volume or turns back") {
  for (int damage = 0; damage < 4; ++damage) {
    run_file made;
    REQUIRE(made.files.unmount());
    disk& d = made.drive;
    const auto lay = *fat::parse_boot_sector(d.media, 512, fat16_blocks);
    REQUIRE(lay.type == fat::fat_type::fat16);
    const std::uint32_t clusters = file_sectors / lay.sectors_per_cluster;
    REQUIRE(clusters >= 4);
    const std::uint32_t first = made.handle.first_cluster, last_good = first + clusters / 2;
    const std::uint32_t next = damage == 0   ? 0                     // a free cluster
                               : damage == 1 ? lay.cluster_count + 2 // past the volume
                               : damage == 2 ? lay.eoc()             // shorter than the size
                                             : first;                // a loop
    for (std::uint32_t copy = 0; copy < lay.num_fats; ++copy)
      store_le16(d.media.data() + (std::size_t{lay.reserved} + copy * lay.fat_sectors) * 512 +
                     std::size_t{last_good} * 2,
                 static_cast<std::uint16_t>(next));
    fs f(d);
    REQUIRE(f.mount());
    auto h = f.open("/run.bin");
    REQUIRE(h);
    std::vector<std::byte> into(made.bytes.size());
    auto [n, got] = wait(d.dev, f.vol.read(*h, 0, lease::borrow(into)));
    const std::size_t good = std::size_t{clusters / 2 + 1} * lay.cluster_bytes;
    if (damage < 3) {
      REQUIRE(!n);
      CHECK(n.error() == fat::error::corrupt);
      REQUIRE(got.size() == good);
    } else { // the size ends the walk
      REQUIRE(n);
      REQUIRE(*n == into.size());
      CHECK(std::memcmp(into.data() + good, made.bytes.data(), into.size() - good) == 0);
    }
    CHECK(std::memcmp(into.data(), made.bytes.data(), good) == 0);
  }
}

// Every free sector holds 0xEE, so a size that is on the device before its data shows them. A
// write-through device shows the order in which the writes are issued; one with a cache, which
// loses, keeps and reorders what was not flushed, shows a missing flush. A write that starts
// inside a sector leaves a part of its data to the cache; one of whole sectors has runs alone; and
// one inside the file's last cluster changes no FAT sector, whose flush would cover the data.
void cut_a_growing_write(std::size_t old_size, std::size_t more) {
  const auto old = pattern(1, old_size), grown = pattern(2, more);
  std::vector<std::byte> base;
  {
    disk d(fat12_blocks, false); // small: each cut copies it, and the order is one for every FAT
    std::fill(d.media.begin(), d.media.end(), std::byte{0xee});
    REQUIRE(format(d, {.sectors_per_cluster = 4}));
    fs f(d);
    REQUIRE(f.mount());
    REQUIRE(f.put("/a.bin", old));
    REQUIRE(f.unmount());
    base = d.media;
  }
  auto whole = old;
  whole.insert(whole.end(), grown.begin(), grown.end());
  int shown = 0, cuts = 0;
  for (const bool cached : {false, true})
    for (std::uint64_t n = 1; n < 24; ++n)
      for (std::uint64_t seed = 0; seed < (cached ? 8u : 1u); ++seed) {
        disk d(base, cached);
        {
          fs f(d);
          REQUIRE(f.mount());
          auto h = f.open("/a.bin");
          REQUIRE(h);
          d.dev.cut_power_after_writes(n, {.seed = n * 31 + seed});
          if (f.write(*h, old.size(), grown))
            (void)f.sync();
          if (d.dev.powered())
            continue; // fewer writes than n
        }
        ++cuts;
        d.dev.power_on();
        fs f(d);
        REQUIRE(f.mount({.read_only = true}));
        const auto e = f.stat("/a.bin");
        REQUIRE(e);
        if (e->size == whole.size()) {
          ++shown;
          CHECK(same(f.get("/a.bin"), whole));
        } else {
          CHECK_EQ(e->size, old.size());
          CHECK(same(f.get("/a.bin"), old));
        }
      }
  CHECK(cuts >= 18); // two writes at least, the data and the entry, each cut 9 times
  CHECK(shown > 0);
}

TEST_CASE("fat: a size never reaches the device before the data a run wrote") {
  cut_a_growing_write(700, std::size_t{64} * 512);
  cut_a_growing_write(1024, std::size_t{64} * 512);
  cut_a_growing_write(1024, std::size_t{2} * 512);
}
