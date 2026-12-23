// exfat's runs: whole neighbouring sectors that go between the device and the caller's buffer in
// one request. How many requests a file takes, with and without a FAT chain, what a cached
// sector inside a run does to it, a request that fails in the middle, buffers and devices a run
// does not fit, broken chains, the valid data length on both sides, and that a file's length
// never reaches the device before its data. Its own test so that exfat_test stays below the
// size limit.
#include "harness.hpp"

#include <vtr/core/endian.hpp>

#include <cstring>
#include <initializer_list>
#include <vector>

using namespace vtr;
using namespace vtr::exfat::testing;

namespace {

constexpr std::uint32_t file_sectors = 32;

// A volume whose /run.bin is `file_sectors` sectors of pattern(1), all durable, in a new mount
// whose cache holds a clean copy of its last sector. Its clusters are neighbours and it has no
// FAT chain, or with `chain` it is a chain whose second cluster is one further on, the others
// neighbours again.
struct run_file {
  explicit run_file(std::uint32_t bs = 512, block::memory_options o = {}, bool chain = false)
      : drive(small_blocks, with(o, bs)), ss(bs), bytes(pattern(1, std::size_t{file_sectors} * bs)),
        files(drive) {
    REQUIRE(format(drive, {.sectors_per_cluster = 4}));
    {
      fs made(drive);
      REQUIRE(made.mount());
      auto h = made.create("/run.bin");
      REQUIRE(h);
      if (chain) {
        REQUIRE(made.write(*h, 0, std::span(bytes).first(ss)));
        REQUIRE(made.put("/between.bin", pattern(2, 10)));
      }
      REQUIRE(made.write(*h, 0, bytes));
      REQUIRE(h->contiguous == !chain);
      REQUIRE(made.unmount());
    }
    REQUIRE(files.mount());
    auto opened = files.open("/run.bin");
    REQUIRE(opened);
    handle = *opened;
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
  // A sector of the file without a chain.
  std::span<std::byte> on_device(std::uint32_t sector) {
    return std::span(drive.media).subspan((first + sector) * ss, ss);
  }

  disk drive;
  std::uint32_t ss;             // bytes a sector
  std::vector<std::byte> bytes; // what the file holds
  fs<> files;
  exfat::file handle;      // of /run.bin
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

TEST_CASE("exfat: a file without a chain takes one request a device limit, and no FAT sector") {
  constexpr std::size_t size = std::size_t{1} << 20;
  const auto content = pattern(7, size);
  for (const std::uint32_t bs : {512u, 4096u}) {
    disk d(bs == 512 ? mid_blocks : small_blocks, false, bs);
    REQUIRE(format(d));
    const std::uint64_t requests = size / bs / d.dev.geometry().max_transfer_blocks;
    REQUIRE(requests >= 1);
    std::uint32_t first = 0, clusters = 0;
    exfat::layout lay;
    {
      fs f(d);
      REQUIRE(f.mount());
      lay = f.vol.geometry();
      auto h = f.create("/m.bin");
      REQUIRE(h);
      const auto before = d.dev.stats().writes;
      REQUIRE(f.write(*h, 0, content));
      CHECK_EQ(d.dev.stats().writes - before, requests);
      REQUIRE(h->contiguous);
      first = h->first_cluster;
      clusters = h->clusters;
      REQUIRE(f.unmount());
    }
    // What the FAT holds for such a file means nothing: a look-up there would end the run.
    std::memset(d.media.data() + std::size_t{lay.fat_offset} * bs + std::size_t{first} * 4, 0xff,
                std::size_t{clusters} * 4);
    fs f(d); // a cold cache
    REQUIRE(f.mount());
    auto h = f.open("/m.bin");
    REQUIRE(h);
    const auto before = d.dev.stats().reads;
    CHECK(same(f.read(*h, 0, size), content));
    CHECK_EQ(d.dev.stats().reads - before, requests);
    expect_clean(f.check());
  }
}

TEST_CASE("exfat: a run follows a chain while its clusters are neighbours") {
  run_file v(512, {}, true);
  CHECK_EQ(read_whole(v), 2u); // the first cluster, and the seven that follow each other
  v.bytes = pattern(9, v.bytes.size());
  const auto writes = v.drive.dev.stats().writes;
  REQUIRE(v.files.write(v.handle, 0, v.bytes));
  CHECK_EQ(v.drive.dev.stats().writes - writes, 2u);
  CHECK(same(v.files.get("/between.bin"), pattern(2, 10)));
  // Two files that grow in turn: no cluster of either has a neighbour.
  auto a = v.files.create("/a.bin");
  auto b = v.files.create("/b.bin");
  REQUIRE(a);
  REQUIRE(b);
  const auto left = pattern(3, std::size_t{8} * 2048), right = pattern(4, std::size_t{8} * 2048);
  for (std::size_t at = 0; at < left.size(); at += 2048) {
    REQUIRE(v.files.write(*a, at, std::span(left).subspan(at, 2048)));
    REQUIRE(v.files.write(*b, at, std::span(right).subspan(at, 2048)));
  }
  REQUIRE(!a->contiguous);
  const auto reads = v.drive.dev.stats().reads;
  CHECK(same(v.files.read(*a, 0, left.size()), left));
  CHECK_EQ(v.drive.dev.stats().reads - reads, 8u);
  CHECK(same(v.files.read(*b, 0, right.size()), right));
  CHECK(same(v.files.get("/run.bin"), v.bytes));
  expect_clean(v.files.check());
}

TEST_CASE("exfat: a dirty cached sector inside a read run is taken from the cache") {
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

TEST_CASE("exfat: a write run replaces the cached copies of its sectors, clean and dirty") {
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

TEST_CASE("exfat: a write run that fails drops clean copies of its sectors and keeps dirty ones") {
  run_file v;
  REQUIRE(v.files.read(v.handle, 5 * 512, 10)); // sector 5: a clean copy
  v.dirty(6);
  const auto kept = copy_of(std::span(v.bytes).subspan(6 * 512, 512));
  v.drive.dev.fail_writes(v.first + 20, 1);
  const auto wrote = v.files.write(v.handle, 0, pattern(9, v.bytes.size()));
  REQUIRE(!wrote);
  CHECK(wrote.error() == exfat::error::io);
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

TEST_CASE("exfat: a read that fails in a later run returns the bytes before it") {
  run_file v(512, {.max_transfer_blocks = 8});
  v.drive.dev.fail_reads(v.first + 20, 1); // in the third of four requests
  std::vector<std::byte> into(v.bytes.size());
  auto [n, l] = wait(v.drive.dev, v.files.vol.read(v.handle, 0, lease::borrow(into)));
  REQUIRE(!n);
  CHECK(n.error() == exfat::error::io);
  REQUIRE(l.size() == 16 * 512);
  CHECK(std::memcmp(l.bytes().data(), v.bytes.data(), 16 * 512) == 0);
  v.drive.dev.fail_reads(0, 0);
  CHECK_EQ(read_whole(v), 4u);
}

TEST_CASE("exfat: a write that fails in a later run changes no length, and can be made again") {
  run_file v(512, {.max_transfer_blocks = 8});
  auto h = v.files.create("/new.bin");
  REQUIRE(h);
  const auto content = pattern(11, std::size_t{file_sectors} * 512);
  // Past the other file is the new one: its first request succeeds.
  v.drive.dev.fail_writes(v.first + file_sectors + 8, small_blocks);
  const auto wrote = v.files.write(*h, 0, content);
  REQUIRE(!wrote);
  CHECK(wrote.error() == exfat::error::io);
  CHECK_EQ(h->size, 0u);
  CHECK_EQ(h->valid, 0u);
  CHECK_EQ(v.files.stat("/new.bin")->size, 0u);
  v.drive.dev.fail_writes(0, 0);
  REQUIRE(v.files.write(*h, 0, content)); // into the clusters the handle already has
  REQUIRE(v.files.sync());
  CHECK(same(v.files.get("/new.bin"), content));
  expect_clean(v.files.check());
}

TEST_CASE("exfat: a run is no longer than the device takes, and none for a device of one block") {
  struct plan {
    std::uint32_t limit;
    std::uint64_t requests;
  };
  for (const plan p : {plan{1, 32}, plan{3, 11}, plan{8, 4}, plan{32, 1}}) {
    run_file v(512, {.max_transfer_blocks = p.limit});
    CHECK_EQ(read_whole(v), p.requests);
    v.bytes = pattern(12, v.bytes.size());
    const auto writes = v.drive.dev.stats().writes;
    REQUIRE(v.files.write(v.handle, 0, v.bytes));
    REQUIRE(v.files.sync());
    CHECK_EQ(v.drive.dev.stats().writes - writes, p.requests + 1); // and the entry
    CHECK(same(v.files.get("/run.bin"), v.bytes));
  }
}

TEST_CASE("exfat: a buffer the device cannot take goes through the cache") {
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

TEST_CASE("exfat: a run ends where the chain breaks, leaves the volume or turns back") {
  for (int damage = 0; damage < 4; ++damage) {
    run_file made(512, {}, true);
    REQUIRE(made.files.unmount());
    disk& d = made.drive;
    const auto lay = *exfat::parse_boot_sector(d.media, 512, small_blocks);
    const std::uint32_t clusters = file_sectors / lay.sectors_per_cluster;
    const std::uint32_t first = made.handle.first_cluster;
    const std::uint32_t last_good = first + 1 + clusters / 2;        // the first is not a neighbour
    const std::uint32_t next = damage == 0   ? 0                     // a free cluster
                               : damage == 1 ? lay.cluster_count + 2 // past the volume
                               : damage == 2 ? exfat::fat_eoc        // shorter than the length
                                             : first;                // a loop
    store_le32(d.media.data() + std::size_t{lay.fat_offset} * 512 + std::size_t{last_good} * 4,
               next);
    fs f(d);
    REQUIRE(f.mount());
    auto h = f.open("/run.bin");
    REQUIRE(h);
    std::vector<std::byte> into(made.bytes.size());
    auto [n, got] = wait(d.dev, f.vol.read(*h, 0, lease::borrow(into)));
    const std::size_t good = std::size_t{clusters / 2 + 1} * lay.cluster_bytes;
    if (damage < 3) {
      REQUIRE(!n);
      CHECK(n.error() == exfat::error::corrupt);
      REQUIRE(got.size() == good);
    } else { // the length ends the walk
      REQUIRE(n);
      REQUIRE(*n == into.size());
      CHECK(std::memcmp(into.data() + good, made.bytes.data(), into.size() - good) == 0);
    }
    CHECK(std::memcmp(into.data(), made.bytes.data(), good) == 0);
  }
}

// An entry set can claim both: its checksum is right and nothing else says how far it may go.
TEST_CASE("exfat: a run of a file without a chain ends at the file's clusters and the volume's") {
  run_file v;
  exfat::file cut = v.handle;
  cut.clusters = 3; // fewer than its length needs
  std::vector<std::byte> into(v.bytes.size());
  auto [n, got] = wait(v.drive.dev, v.files.vol.read(cut, 0, lease::borrow(into)));
  REQUIRE(!n);
  CHECK(n.error() == exfat::error::corrupt);
  REQUIRE(got.size() == std::size_t{3} * 2048);
  CHECK(std::memcmp(into.data(), v.bytes.data(), got.size()) == 0);

  exfat::file past = v.handle;
  past.first_cluster = v.files.vol.geometry().cluster_count + 2 - 3; // five clusters too many
  const auto reads = v.drive.dev.stats().reads;
  auto [m, some] = wait(v.drive.dev, v.files.vol.read(past, 0, lease::borrow(into)));
  REQUIRE(!m);
  CHECK(m.error() == exfat::error::corrupt);
  CHECK_EQ(some.size(), std::size_t{3} * 2048);
  CHECK_EQ(v.drive.dev.stats().reads - reads, 1u);
}

namespace {

// A disk whose every free sector holds 0xEE, with /a.bin: `old`, all durable, and then a
// length of `length` (its valid data length stays old.size()) if that is more. With `wall`
// the cluster after the file's is another file's, so that the file grows into a chain.
std::vector<std::byte> marked_disk(std::span<const std::byte> old, std::size_t length,
                                   bool wall = false) {
  disk d(small_blocks, false);
  std::fill(d.media.begin(), d.media.end(), std::byte{0xee});
  REQUIRE(format(d, {.sectors_per_cluster = 4}));
  fs f(d);
  REQUIRE(f.mount());
  auto h = f.create("/a.bin");
  REQUIRE(h);
  if (!old.empty())
    REQUIRE(f.write(*h, 0, old));
  if (length > old.size())
    REQUIRE(f.truncate(*h, length));
  if (wall)
    REQUIRE(f.put("/wall.bin", pattern(5, 10)));
  REQUIRE(h->valid == old.size());
  REQUIRE(f.unmount());
  return d.media;
}

} // namespace

TEST_CASE("exfat: a run read past the valid data gives zeros, never what the disk holds") {
  constexpr std::size_t length = std::size_t{40} * 512 + 77;
  struct plan {
    std::size_t valid;
    std::uint64_t requests;
  };
  // Nothing; less than a sector; a run and a part of a sector; a run; and all but the end.
  for (const plan p :
       {plan{0, 0}, plan{100, 1}, plan{5 * 512 + 1, 2}, plan{8 * 512, 1}, plan{39 * 512 + 9, 2}}) {
    auto want = pattern(6, p.valid);
    disk d(marked_disk(want, length), false);
    want.resize(length);
    fs f(d);
    REQUIRE(f.mount());
    auto h = f.open("/a.bin");
    REQUIRE(h);
    CHECK_EQ(h->valid, p.valid);
    const auto before = d.dev.stats().reads;
    CHECK(same(f.read(*h, 0, length), want));
    CHECK_EQ(d.dev.stats().reads - before, p.requests);
    // From inside the valid data, and from past it.
    CHECK(same(f.read(*h, 512, length), std::span(want).subspan(512)));
    CHECK(same(f.read(*h, 20 * 512, length), std::span(want).subspan(20 * 512)));
  }
}

TEST_CASE("exfat: a run written past the valid data leaves zeros in the gap") {
  constexpr std::size_t length = std::size_t{60} * 512 + 77;
  struct plan {
    std::size_t valid, at;
  };
  // A gap from a sector's middle or start, of more sectors than the cache has, and of none.
  for (const plan p : {plan{700, 8 * 512}, plan{1024, 6 * 512}, plan{700, 40 * 512},
                       plan{0, 24 * 512}, plan{4 * 512, 4 * 512}}) {
    auto want = pattern(6, p.valid);
    disk d(marked_disk(want, length), false);
    want.resize(length);
    const auto more = pattern(8, std::size_t{8} * 512);
    std::copy(more.begin(), more.end(), want.begin() + static_cast<std::ptrdiff_t>(p.at));
    {
      fs f(d);
      REQUIRE(f.mount());
      auto h = f.open("/a.bin");
      REQUIRE(h);
      REQUIRE(f.write(*h, p.at, more));
      CHECK_EQ(h->valid, p.at + more.size());
      CHECK_EQ(h->size, length);
      CHECK(same(f.read(*h, 0, length), want));
      REQUIRE(f.unmount());
    }
    fs f(d);
    REQUIRE(f.mount());
    CHECK_EQ(f.stat("/a.bin")->valid, p.at + more.size());
    CHECK(same(f.get("/a.bin"), want));
    expect_clean(f.check());
  }
}

TEST_CASE("exfat: a run past the valid data that fails leaves the valid data length") {
  constexpr std::size_t length = std::size_t{40} * 512;
  auto want = pattern(6, 1024);
  disk d(marked_disk(want, length), false);
  want.resize(length);
  {
    fs f(d);
    REQUIRE(f.mount());
    auto h = f.open("/a.bin");
    REQUIRE(h);
    const auto first = f.vol.geometry().cluster_sector(h->first_cluster);
    d.dev.fail_writes(first + 10, 1); // in the run, past the gap
    const auto wrote = f.write(*h, 8 * 512, pattern(8, 8 * 512));
    REQUIRE(!wrote);
    CHECK(wrote.error() == exfat::error::io);
    CHECK_EQ(h->valid, 1024u);
    d.dev.fail_writes(0, 0);
    CHECK(same(f.read(*h, 0, length), want));
    REQUIRE(f.unmount());
  }
  fs f(d);
  REQUIRE(f.mount());
  CHECK_EQ(f.stat("/a.bin")->valid, 1024u);
  CHECK(same(f.get("/a.bin"), want));
}

namespace {

// A write of `more` bytes at `at` to /a.bin, whose valid data is `valid` bytes of `length`.
struct growing_write {
  std::size_t valid = 0, length = 0, at = 0, more = 0;
  bool wall = false; // the file becomes a chain
};

// The write and a sync with the power cut at each of its writes. A write-through device shows
// the order in which the writes are issued; one with a cache, which loses, keeps and reorders
// what was not flushed, shows a missing flush. The file is then what it was or what the write
// made, never 0xEE or another mixture, and no cluster of it is free or shared. (A block lands
// whole or not at all: a torn sector of the directory loses the entry set, README point 6.)
void cut_at_each_write(const growing_write& w) {
  const auto old = pattern(1, w.valid), added = pattern(2, w.more);
  const auto base = marked_disk(old, w.length, w.wall);
  auto before = old;
  before.resize(std::max(w.length, w.valid));
  auto after = old;
  after.resize(w.at);
  after.insert(after.end(), added.begin(), added.end());
  after.resize(std::max(after.size(), w.length));
  int shown = 0, cuts = 0, whole = 0;
  for (const bool cached : {false, true})
    for (std::uint64_t n = 1; n < 32; ++n)
      for (std::uint64_t seed = 0; seed < (cached ? 8u : 1u); ++seed) {
        disk d(base, cached);
        {
          fs f(d);
          REQUIRE(f.mount());
          auto h = f.open("/a.bin");
          REQUIRE(h);
          d.dev.cut_power_after_writes(n, {.seed = n * 31 + seed, .torn_blocks = false});
          if (f.write(*h, w.at, added))
            (void)f.sync();
          if (d.dev.powered()) { // fewer writes than n
            CHECK_EQ(h->contiguous, !w.wall);
            ++whole;
            continue;
          }
        }
        ++cuts;
        d.dev.power_on();
        fs f(d);
        REQUIRE(f.mount({.read_only = true}));
        const auto e = f.stat("/a.bin");
        REQUIRE(e);
        const bool made = e->valid != w.valid;
        shown += made;
        CHECK_EQ(e->valid, made ? w.at + w.more : w.valid);
        CHECK(same(f.get("/a.bin"), made ? after : before));
        const auto r = f.check();
        CHECK_EQ(r.unallocated_in_use, 0u);
        CHECK_EQ(r.bad_chains, 0u);
        CHECK_EQ(r.cross_links, 0u);
        CHECK_EQ(r.size_mismatches, 0u);
      }
  CHECK(cuts >= 18); // two writes at least, the data and the entry, each cut 9 times
  CHECK(shown > 0);
  CHECK(whole > 0); // no write came after the last cut
}

} // namespace

TEST_CASE("exfat: a length never reaches the device before the data a run wrote") {
  cut_at_each_write({.valid = 700, .at = 700, .more = std::size_t{64} * 512});
  cut_at_each_write({.valid = 1024, .at = 1024, .more = std::size_t{64} * 512});
  // Inside the last cluster: no bitmap sector changes, whose flush would cover the data.
  cut_at_each_write({.valid = 1024, .at = 1024, .more = std::size_t{2} * 512});
}

TEST_CASE("exfat: a file that becomes a chain names no cluster before its data and its FAT") {
  cut_at_each_write({.valid = 2048, .at = 2048, .more = std::size_t{32} * 512, .wall = true});
}

TEST_CASE("exfat: a valid data length never reaches the device before the gap's zeros") {
  constexpr std::size_t length = std::size_t{40} * 512;
  cut_at_each_write({.valid = 700, .length = length, .at = 8 * 512, .more = 8 * 512});
  cut_at_each_write({.valid = 1024, .length = length, .at = 24 * 512, .more = 8 * 512});
}
