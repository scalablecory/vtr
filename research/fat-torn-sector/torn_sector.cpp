// What a directory sector that a power cut tears does to `fat` (its README, "Crash
// consistency"): three cases on the simulated card. Not built by the tree.
//
//   tools/check.py build -p linux-gcc --lib coro
//   tools/probe.py research/fat-torn-sector/torn_sector.cpp --link coro \
//       --flags=hal/linux/allocators-hosted/src/system_chunks.cpp
//
// The card is memory_device with its volatile cache. The power goes at the write whose
// number the case names (counted from the mount), and `power_faults::seed` draws what the
// unflushed writes leave. A card that writes each sector whole or not at all
// (`torn_blocks = false`) shows none of the three.
//
//   case                                       write  shape       draws  bad  first seeds
//   lost: a log synced after each line            35  any         20000    1  17577
//                                                 35  new_prefix  20000   19  1447 2095 3142
//   blocked: a new file in a deleted one's slot    2  any          5000    9  178 1133 1609
//                                                  2  new_prefix   5000   86  5 48 56
//   mixed: a file's first cluster, past 255        5  any          5000    2  2473 4789
//                                                  5  new_prefix   5000    2  3089 3257
//
// lost     A size of 240 becomes 256; torn between its two low bytes it is 0. repair() cuts
//          the file to its size and frees the clusters: 15 synced lines are gone, and
//          nothing says so.
// blocked  The slot still held the deleted file's first cluster and size. Torn, it has the
//          new name with those, and another file has the cluster by now. Two sound entries
//          claim it, repair() gives up with `corrupt`, and the volume refuses every write
//          from then on.
// mixed    The two bytes of the first cluster mix, and the new file names another file's
//          cluster. repair() decides this one for the other file.
//
// Proposals, none of them tried:
// - `remove()` clears the slot's first cluster and size with its name. It syncs the slot
//   before the cluster is free, so nobody can have that cluster while the slot still names
//   it. Open: other systems usually change only the slot's first byte (not checked here),
//   so a card that was used elsewhere has old ones. Creating may have to clear the
//   slots it takes in a write and flush of its own, before the entry; that costs each new
//   file a write.
// - The same for `mixed`: the cluster of a file that had none could go out before its size,
//   or a repair could refuse to believe an entry whose size and chain do not agree with both.
// - `repair()` reports the files whose chain is longer than their size, and the bytes cut;
//   on request it leaves such a file or keeps the rest as a recovered one. A chain longer
//   than its size is also the usual trace of an append that was never synced, and the report
//   has to say that it cannot tell the two apart.
//
// `exfat` (from its README, not run here): its entry sets carry a 16-bit checksum, so a torn
// set is dropped whole and never read as another file's clusters: `blocked` and `mixed` do
// not carry over. `lost` does, worse and documented ("A torn directory sector loses the
// entry set being changed in it"): the file is not listed afterwards.
#include <cstdint>
#include <cstdio>
#include <expected>
#include <span>
#include <string>
#include <utility>
#include <vector>
#include <vtr/block/legacy.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/fat/check.hpp>
#include <vtr/fat/fat.hpp>
#include <vtr/fat/format.hpp>

namespace fat = vtr::fat;
using card_type = vtr::block::legacy::memory_device<>;
using volume_type = fat::volume<card_type>;
using vtr::block::tear_shape;

namespace {

constexpr std::size_t cache_bytes = 8 * 512;
constexpr const char* log_line = "a line, 16 bytes";

void run(card_type& card, vtr::task<void> work) {
  vtr::start_detached(std::move(work));
  while (card.poll()) {
  }
}

vtr::task<void> add(volume_type& volume, const std::string& path, std::string text) {
  fat::file file = (co_await volume.open(path, {.create = true})).value();
  vtr::lease bytes = vtr::lease::borrow(std::as_writable_bytes(std::span(text)));
  bytes.commit(static_cast<std::uint32_t>(text.size()));
  (co_await volume.write(file, file.size, std::move(bytes))).first.value();
}

// Each case: the card before, and the work that the power cut interrupts.

vtr::task<void> before_lost(volume_type& volume) {
  (co_await volume.open("/log.txt", {.create = true})).value();
}
int synced_lines = 0;
vtr::task<void> work_lost(volume_type& volume) {
  for (synced_lines = 0; synced_lines < 18; ++synced_lines) {
    co_await add(volume, "/log.txt", log_line);
    (co_await volume.sync()).value();
  }
}

vtr::task<void> before_blocked(volume_type& volume) {
  co_await add(volume, "/OLD.TXT", "old");                 // the first slot and cluster
  co_await add(volume, "/LOG.TXT", std::string(512, 'a')); // the second of each
  (co_await volume.remove("/OLD.TXT")).value();
}
vtr::task<void> then_blocked(volume_type& volume) { // a later mount, which starts at cluster 2
  co_await add(volume, "/LOG.TXT", std::string(512, 'b')); // takes OLD.TXT's cluster
}
vtr::task<void> work_blocked(volume_type& volume) {
  (co_await volume.open("/NEW.TXT", {.create = true})).value(); // takes OLD.TXT's slot
  (co_await volume.sync()).value();
}

vtr::task<void> before_mixed(volume_type& volume) {
  (co_await volume.mkdir("/d")).value();
  for (int i = 0; i < 270; ++i)
    co_await add(volume, "/d/" + std::to_string(i), "small");
  (co_await volume.open("/NEW.TXT", {.create = true})).value();
}
vtr::task<void> work_mixed(volume_type& volume) {
  co_await add(volume, "/NEW.TXT", "hello");
  (co_await volume.sync()).value();
}

using step = vtr::task<void> (*)(volume_type&);

// Mounts, works, unmounts. The power cut ends it early.
vtr::task<void> session(card_type& card, step work) {
  std::vector<std::byte> sectors(cache_bytes);
  volume_type volume;
  try {
    (co_await volume.mount(card, sectors)).value();
    co_await work(volume);
    (co_await volume.unmount()).value();
  } catch (const std::bad_expected_access<fat::error>&) {
  }
}

vtr::task<void> make(card_type& card) {
  std::vector<std::byte> sectors(cache_bytes);
  (co_await fat::format(card, sectors)).value();
}

struct verdict {
  std::uint32_t cross_links = 0;
  bool repaired = false;
  std::uint32_t log_bytes = 0;
};

vtr::task<void> judge(card_type& card, verdict& out) {
  std::vector<std::byte> sectors(cache_bytes);
  volume_type volume;
  (co_await volume.mount(card, sectors)).value();
  std::vector<std::uint64_t> bitmap(fat::repair_bitmap_words(volume.geometry()));
  out.cross_links = (co_await fat::check(volume, bitmap)).value().cross_links;
  out.repaired = (co_await fat::repair(volume, bitmap)).has_value();
  if (const auto log = co_await volume.stat("/log.txt"))
    out.log_bytes = log->size;
}

struct torn_case {
  const char* name;
  step before, then, work;
  std::uint64_t write;
  bool (*bad)(const verdict&);
};

void show(const torn_case& which, tear_shape shape, int draws) {
  std::vector<std::byte> base(1 << 20), log(65536);
  {
    card_type card({.volatile_cache = false}, base, {}, {});
    run(card, make(card));
    run(card, session(card, which.before));
    if (which.then != nullptr)
      run(card, session(card, which.then));
  }
  int bad = 0;
  std::string seeds;
  for (int seed = 0; seed < draws; ++seed) {
    std::vector<std::byte> memory = base, cache = base;
    card_type card({}, memory, cache, log);
    card.cut_power_after_writes(which.write,
                                {.seed = static_cast<std::uint64_t>(seed), .shape = shape});
    run(card, session(card, which.work));
    card.power_on();
    verdict seen;
    run(card, judge(card, seen));
    if (which.bad(seen) && ++bad <= 3)
      seeds += " " + std::to_string(seed);
  }
  std::printf("%-8s write %2d  %-10s  %d draws, %d bad, first seeds%s\n", which.name,
              static_cast<int>(which.write), shape == tear_shape::any ? "any" : "new_prefix",
              draws, bad, seeds.c_str());
}

} // namespace

int main() {
  const torn_case cases[] = {
      {"lost", before_lost, nullptr, work_lost, 35,
       [](const verdict& seen) {
         return seen.log_bytes < static_cast<std::uint32_t>(synced_lines) * 16;
       }},
      {"blocked", before_blocked, then_blocked, work_blocked, 2,
       [](const verdict& seen) { return !seen.repaired; }},
      {"mixed", before_mixed, nullptr, work_mixed, 5,
       [](const verdict& seen) { return seen.cross_links != 0; }},
  };
  for (const torn_case& which : cases)
    for (const tear_shape shape : {tear_shape::any, tear_shape::new_prefix})
      show(which, shape, which.write == 35 ? 20000 : 5000);
}
