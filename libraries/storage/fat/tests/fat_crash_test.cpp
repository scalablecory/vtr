// fat crash consistency: a power cut at every write of a workload, with lost, torn and
// reordered unflushed writes, leaves a volume that mounts, has no cross-links, keeps every
// file not touched since the last sync, and keeps what a completed sync made durable;
// repair() then leaves it clean, and writes after the repair keep it so. Its own test
// (fat_crash_test) because the sweeps take most of the component's test time.
#include "harness.hpp"

#include <vtr/core/endian.hpp>

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

using namespace vtr;
using namespace vtr::fat::testing;

namespace {

// Files that the workload never touches.
const char* const keep_paths[] = {"/keep/Long kept name.bin", "/keep/K2.TXT", "/root kept.dat"};

// The image the workload starts from: kept files, and files the workload changes.
std::vector<std::byte> crash_base(std::size_t blocks, fat::format_options o) {
  disk d(blocks, false);
  REQUIRE(format(d, o));
  {
    fs f(d);
    REQUIRE(f.mount());
    const std::uint32_t cb = f.vol.geometry().cluster_bytes;
    REQUIRE(f.mkdir("/keep"));
    REQUIRE(f.mkdir("/work"));
    for (std::uint32_t i = 0; i < 3; ++i)
      REQUIRE(f.put(keep_paths[i], pattern(100 + i, (i + 1) * cb + 17)));
    REQUIRE(f.put("/work/old.txt", pattern(200, 3 * cb)));
    REQUIRE(f.put("/work/big.bin", pattern(201, 6 * cb)));
    REQUIRE(f.put("/work/mid.bin", pattern(202, 4 * cb)));
    REQUIRE(f.put("/work/grow.txt", pattern(203, 100)));
    REQUIRE(f.unmount());
  }
  // FAT copies that already differ, in the first FAT sector (which the workload rewrites):
  // the second copy marks the last free cluster of that sector as bad.
  const auto lay = *fat::parse_boot_sector(d.media, 512, blocks);
  const std::uint32_t c = lay.type == fat::fat_type::fat32   ? 127
                          : lay.type == fat::fat_type::fat16 ? 255
                                                             : 340;
  std::byte* copy1 = d.media.data() + (std::uint64_t{lay.reserved} + lay.fat_sectors) * 512;
  if (lay.type == fat::fat_type::fat32)
    store_le32(copy1 + 4 * c, lay.bad());
  else if (lay.type == fat::fat_type::fat16)
    store_le16(copy1 + 2 * c, static_cast<std::uint16_t>(lay.bad()));
  else // FAT12, an even entry: the low 12 bits of the pair at c * 3 / 2
    store_le16(copy1 + c * 3 / 2,
               static_cast<std::uint16_t>((load_le16(copy1 + c * 3 / 2) & 0xf000) | lay.bad()));
  return d.media;
}

const auto early_data = [] { return pattern(300, 2500); };

// What a file the workload changes may hold after a cut: a size of one of its versions
// (or, on FAT, whose size field a torn sector mixed, any size: then only the bytes within
// the longest version are compared), each byte from one of the versions (sectors written
// in place land whole, torn or not at all).
struct versions {
  std::string path;
  std::vector<std::vector<std::byte>> contents; // each version's bytes
  bool may_vanish = false;                      // the workload creates or removes it
};
std::vector<versions> workload_files(std::uint32_t cb) {
  std::vector<versions> out;
  out.push_back({"/work/early.txt", {{}, early_data()}, true});
  out.push_back({"/work/New file with a long name.dat", {{}, pattern(301, 2 * cb + 5)}, true});
  auto grown = pattern(203, 100);
  const auto more = pattern(302, 3 * cb);
  auto grown2 = grown;
  grown2.insert(grown2.end(), more.begin(), more.end());
  out.push_back({"/work/grow.txt", {grown, grown2}, false});
  for (int i = 0; i < 12; ++i)
    out.push_back(
        {"/work/sub/entry number " + std::to_string(i), {{}, pattern(310 + i, 40)}, true});
  const auto big = pattern(201, 6 * cb);
  out.push_back({"/work/big.bin", {big, {big.begin(), big.begin() + cb + 1}}, false});
  out.push_back({"/work/old.txt", {pattern(200, 3 * cb)}, true});
  auto mid = pattern(202, 4 * cb);
  auto mid2 = mid;
  const auto patch = pattern(303, 2 * cb);
  std::copy(patch.begin(), patch.end(), mid2.begin() + cb / 2);
  out.push_back({"/work/mid.bin", {mid, mid2}, false});
  return out;
}

// Whether `f` holds what `w` allows (see versions).
template <class F>
bool fits(F& f, const versions& w) {
  auto got = f.get(w.path);
  if (!got)
    return w.may_vanish && got.error() == fat::error::not_found;
  std::size_t longest = 0;
  for (const auto& v : w.contents)
    longest = std::max(longest, v.size());
  const std::size_t n = std::min(got->size(), longest);
  for (std::size_t i = 0; i < n; ++i) {
    bool ok = false;
    for (const auto& v : w.contents)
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
    synced_at = f.drive.dev.stats().writes;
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
      fsinfo = 0, dirty = 0, clean = 0, repaired = 0, metadata_syncs = 0;
  std::uint64_t writes_lost = 0, writes_torn = 0, writes_kept = 0;
  void print(const char* what) const {
    std::fprintf(stderr,
                 "  fat crash sweep (%s): %d cuts, %d mounted; unflushed writes kept %llu, lost "
                 "%llu, torn %llu; workloads that synced on a metadata eviction %d; volumes "
                 "clean %d, with lost clusters %d, FAT copies differing %d, size mismatches "
                 "%d, broken chains %d, orphan long names %d, stale FSInfo %d, dirty flag %d; "
                 "changed by repair %d\n",
                 what, cuts, runs, static_cast<unsigned long long>(writes_kept),
                 static_cast<unsigned long long>(writes_lost),
                 static_cast<unsigned long long>(writes_torn), metadata_syncs, clean, lost,
                 mismatched_copies, size, chains, orphans, fsinfo, dirty, repaired);
  }
};

// Seeded draws a cut: the default, times VTR_CRASH_DRAWS when set (a soak: e.g. 16).
int draws(int seeds) {
  const char* e = std::getenv("VTR_CRASH_DRAWS");
  const int k = e != nullptr ? std::atoi(e) : 1;
  return seeds * (k > 0 ? k : 1);
}

// A power cut at every `stride`-th write of the workload, `seeds` fault draws each (the
// outcome of every unflushed write: kept, lost, torn, order), through a volume with a
// cache of V's size. After each cut the volume must mount, and:
//   - before repair: the checker finds only what README "Crash consistency" allows; the
//     untouched files and what a completed sync wrote read back exactly; writes are
//     refused (needs_repair);
//   - repair() leaves a volume the checker finds clean, every file the workload touched
//     holds bytes of one of its versions, and the untouched ones are exact;
//   - writes after the repair (two removes, a new file that reuses what they freed, a new
//     entry) keep it so: no cross-link, every file still intact.
template <class V>
void crash_sweep(std::size_t blocks, fat::format_options o, int stride, int seeds, crash_tally& t) {
  const auto base = crash_base(blocks, o);
  // The dry run: how many writes the workload makes, and where its first sync ends.
  std::uint64_t total = 0, synced_at = 0;
  std::uint32_t cb = 0;
  {
    disk d(base);
    fs<V> f(d);
    REQUIRE(f.mount());
    cb = f.vol.geometry().cluster_bytes;
    const std::uint64_t before = d.dev.stats().writes;
    synced_at = workload(f, cb) - before;
    total = d.dev.stats().writes - before;
    t.metadata_syncs += f.vol.stats().metadata_evictions != 0;
    REQUIRE(synced_at > 0);
    // Without a cut: everything is there and the volume is clean but for the flag.
    expect_clean(f.check());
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
      CHECK(f.vol.was_dirty());
      CHECK(f.vol.needs_repair());
      const auto refused = f.remove("/work/old.txt");
      CHECK(!refused && refused.error() == fat::error::needs_repair);
      const auto r = f.check();
      // Never: a cross-link, a broken directory, damage to a file not touched.
      CHECK_EQ(r.cross_links, 0u);
      CHECK_EQ(r.bad_dot_entries, 0u);
      CHECK_EQ(r.too_deep, 0u);
      keep_intact(f);
      // What a sync that returned made durable stays.
      if (n > synced_at)
        CHECK(same(f.get("/work/early.txt"), early_data()));
      t.lost += r.lost_clusters != 0;
      t.mismatched_copies += r.fat_copy_mismatches != 0;
      t.size += r.size_mismatches != 0;
      t.chains += r.bad_chains != 0;
      t.orphans += r.orphan_lfns != 0;
      t.fsinfo += r.fsinfo_stale;
      t.dirty += r.dirty;
      t.clean += r.clean();
      // Repaired: clean, and every file the workload touched holds one of its versions.
      std::vector<std::uint64_t> bits(fat::repair_bitmap_words(f.vol.geometry()));
      fat::repair_report fixed;
      REQUIRE(wait(d.dev, fat::repair(f.vol, std::span(bits), &fixed)));
      CHECK_EQ(fixed.undecided, 0u); // no cut leaves two entries on one cluster
      t.repaired += fixed.changed();
      CHECK(!f.vol.needs_repair());
      expect_clean(f.check());
      keep_intact(f);
      for (const auto& w : files)
        CHECK(fits(f, w));
      // Writes after the cut: what is freed is reused, and nothing else changes.
      (void)f.remove("/work/old.txt");
      (void)f.remove("/work/big.bin");
      CHECK(f.put("/work/after.bin", pattern(400, 9 * cb)));
      if (f.stat("/work/sub"))
        CHECK(f.put("/work/sub/after", pattern(401, 10)));
      CHECK(f.sync());
      expect_clean(f.check());
      keep_intact(f);
      CHECK(same(f.get("/work/after.bin"), pattern(400, 9 * cb)));
      for (const auto& w : files)
        if (w.path != "/work/old.txt" && w.path != "/work/big.bin")
          CHECK(fits(f, w));
      CHECK(f.unmount());
    }
}

} // namespace

// Several draws a cut, both cache sizes (the four-sector one syncs in the middle of
// operations), writes after the cut, every file checked.
TEST_CASE("fat: crash consistency: a power cut at every write of a workload (FAT12, FAT16)") {
  crash_tally t;
  crash_sweep<small_vol>(fat12_blocks, {}, 1, 3, t);
  crash_sweep<vol_t>(fat16_blocks, {}, 1, 3, t);
  t.print("FAT12 with a four-sector cache, FAT16 with sixteen, three draws a cut");
  CHECK_EQ(t.runs, t.cuts); // every volume mounted
  CHECK(t.cuts > 100);
  CHECK(t.writes_lost > 0);
  CHECK(t.writes_torn > 0);
  CHECK(t.clean > 0);
  CHECK(t.metadata_syncs > 0); // the small cache synced in the middle of an operation
  CHECK(t.lost > 0);           // the injector reached the states the README names
  CHECK(t.mismatched_copies > 0);
  CHECK(t.repaired > 0);
}

TEST_CASE("fat: crash consistency on FAT32 with FSInfo (every second write)") {
  crash_tally t;
  crash_sweep<small_vol>(fat32_blocks, fat32_options(), 2, 1, t);
  t.print("FAT32, a four-sector cache");
  CHECK_EQ(t.runs, t.cuts);
  CHECK(t.cuts > 20);
  CHECK(t.writes_lost > 0);
  CHECK(t.fsinfo > 0); // a cut left FSInfo's count stale: repair recomputes it
}
