// kept: what is there after the power went, at each step of a save, one to three times in a row,
// on flash whose half written cells keep a value until the next start, and on blocks with a
// cache. The value is right when it is the last one whose save returned, or a later one.
#include <array>
#include <cstdio>
#include <memory>
#include <vector>
#include <vtr/block/memory_device.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/flash/memory_device.hpp>
#include <vtr/kept/value.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;

namespace {

// A build without optimization, the component's own, does a quarter of the runs: all of them take
// it 55 s.
#ifdef __OPTIMIZE__
constexpr unsigned share = 1;
#else
constexpr unsigned share = 4;
#endif

struct counted {
  std::uint32_t number = 0;
  std::uint32_t twice = 0;
};

// One save; false when the power went during it. The object is new each time, as after a start.
template <class Kept>
task<bool> save(Kept& kept, std::uint32_t number) {
  try {
    co_await kept.save({.number = number, .twice = 2 * number});
  } catch (const io_failure&) {
    co_return false;
  }
  co_return true;
}

// The number that a program sees, or 0 for none that can be right.
template <class Kept>
task<std::uint32_t> load(Kept& kept) {
  try {
    const counted now = co_await kept.load_or(counted{});
    co_return now.twice == 2 * now.number ? now.number : 0;
  } catch (const failure&) {
    co_return 0;
  }
}

// What a sweep did and found.
struct tally {
  unsigned runs = 0, cuts = 0, lost = 0;
};

// --- flash -----------------------------------------------------------------------------------

constexpr std::uint32_t unit_bytes = 4096;
// Two confirming marks, an erase, the copy and its mark, each cut during it and after it.
constexpr unsigned flash_steps = 10;

// A chip, what a cut in one of its programs damages, and the page that `kept` is told.
struct part {
  std::uint32_t program_unit;
  flash::cut_damage damage = flash::cut_damage::whole_page; // of 256 bytes
  std::uint32_t page = 256;
};
constexpr part parts[] = {
    {.program_unit = 1},
    {.program_unit = 16},
    {.program_unit = 256},
    {.program_unit = 16, .damage = flash::cut_damage::own_range, .page = 32},
};

struct chip {
  chip(const part& what, std::uint64_t seed)
      : page(what.page), units(cells.size() / what.program_unit, flash::unit_state::erased),
        dev(ex, cells, units,
            {.program_unit = what.program_unit,
             .damage = what.damage,
             .unspecified = flash::unspecified_reads::settle_at_start,
             .seed = seed}) {}

  auto place() { return kept::value<counted>(dev, {.name = "power test", .page = page}); }
  bool save(std::uint32_t number) {
    auto kept = place();
    return exec::run(ex, ::save(kept, number), world);
  }
  std::uint32_t load() {
    auto kept = place();
    return exec::run(ex, ::load(kept), world);
  }

  std::uint32_t page;
  sim::world world;
  sim::virtual_clock clock{world};
  exec::executor ex{time::clock_ref(clock)};
  std::vector<std::byte> cells = std::vector(2 * unit_bytes, std::byte{0xff});
  std::vector<flash::unit_state> units;
  flash::memory_device dev;
};

// `deep` saves in a row are cut, at the steps that `at` says; then, `rounds` times, a save that
// ends, and the same again. Every second one of these saves the value that is there already,
// which may be older than one whose save was cut.
void flash_run(const part& what, unsigned deep, unsigned at, unsigned rounds, std::uint64_t seed,
               tally& all) {
  chip c(what, seed);
  std::uint32_t number = 1, safe = 1, later = 2; // a start may see `safe`, or from `later` on
  bool lost = !c.save(number);
  const auto look = [&] {
    c.dev.power_on();
    const std::uint32_t seen = c.load();
    lost |= seen != safe && (seen < later || seen > number);
    return seen;
  };
  for (unsigned round = 0; round < rounds; ++round) {
    unsigned steps = at;
    for (unsigned cut = 0; cut < deep; ++cut, steps /= flash_steps) {
      look();
      c.dev.cut_at(steps % flash_steps);
      if (c.save(++number)) // the last step is after the last piece: the power is gone all the same
        safe = number;
      else
        ++all.cuts;
    }
    look();
    look(); // the cells take other values at each start
    const std::uint32_t seen = look();
    if (round + 1 < rounds) {
      safe = (seed + round) % 2 == 0 ? seen : ++number;
      later = number + 1;
      lost |= !c.save(safe);
    }
  }
  ++all.runs;
  all.lost += lost;
}

tally flash_sweep(const part& what, unsigned deep, unsigned rounds, unsigned seeds) {
  tally all;
  unsigned ways = 1;
  for (unsigned i = 0; i < deep; ++i)
    ways *= flash_steps;
  for (unsigned at = 0; at < ways; ++at)
    for (unsigned seed = 0; seed < (seeds + share - 1) / share; ++seed)
      flash_run(what, deep, at, rounds, at * 1009ull + seed + 1, all);
  std::printf("  flash, programmed by %3u bytes, pages of %3u: %u runs, %u cuts, %u lost\n",
              what.program_unit, what.page, all.runs, all.cuts, all.lost);
  return all;
}

// --- blocks ----------------------------------------------------------------------------------

// A copy of four blocks, so that a cut can mix the blocks of two values.
struct long_counted {
  std::array<std::uint32_t, 400> numbers{};
};
void fill(counted& value, std::uint32_t number) { value = {.number = number, .twice = 2 * number}; }
void fill(long_counted& value, std::uint32_t number) { value.numbers.fill(number); }
std::uint32_t number_of(const counted& value) {
  return value.twice == 2 * value.number ? value.number : 0;
}
std::uint32_t number_of(const long_counted& value) {
  for (const std::uint32_t number : value.numbers)
    if (number != value.numbers[0])
      return 0;
  return value.numbers[0];
}

using memory_disk = block::memory_device<>;
// A disk whose n-th flush from now can fail: it then loses some of what it had in its cache,
// and goes on showing it.
struct flush_fails {
  [[nodiscard]] io::block_geometry geometry() const noexcept { return disk->geometry(); }
  auto read_blocks(std::uint64_t lba, std::uint32_t count, lease into, io::cancel_token stop) {
    return disk->read_blocks(lba, count, std::move(into), stop);
  }
  auto write_blocks(std::uint64_t lba, lease data, io::cancel_token stop,
                    io::block_write how = io::block_write::none) {
    return disk->write_blocks(lba, std::move(data), stop, how);
  }
  auto flush(io::cancel_token stop) {
    if (fail_at != 0 && --fail_at == 0)
      disk->fail_next(1);
    return disk->flush(stop);
  }
  memory_disk* disk;
  unsigned fail_at = 0;
};

// How one save goes wrong: it has two writes, each with its flush (confirming, and the copy).
enum class trouble : unsigned {
  cut_in_confirming,
  cut_in_copy,
  first_flush, // it fails, and the program saves again
  second_flush,
  first_flush_restart, // it fails, and another run of the program saves again: no power cut
  second_flush_restart,
  cut_afterwards,
  count_
};
constexpr unsigned block_troubles = static_cast<unsigned>(trouble::count_);

template <class T>
struct disk {
  explicit disk(std::uint64_t seed) : dev({.seed = seed}, media, cache, log) {
    std::ranges::fill(media, std::byte{0});
    start();
  }
  static task<bool> claim_place(auto& kept) {
    co_await kept.claim();
    co_return true;
  }
  static task<bool> save_number(auto& kept, std::uint32_t number) {
    T value;
    fill(value, number);
    try {
      co_await kept.save(value);
    } catch (const io_failure&) {
      co_return false;
    }
    co_return true;
  }
  static task<std::uint32_t> load_number(auto& kept) {
    try {
      const T now = co_await kept.load_or(T{});
      co_return number_of(now);
    } catch (const failure&) {
      co_return 0;
    }
  }

  static auto make(flush_fails& on) { return kept::value<T>(on, {.at = 3, .name = "power test"}); }
  using kept_type = kept::kept_value<T, kept::detail::block_medium<flush_fails>>;

  void start() { program.reset(new kept_type(make(faulty))); }
  bool claim() { return exec::run(ex, claim_place(*program), dev); }
  bool save(std::uint32_t number) { return exec::run(ex, save_number(*program, number), dev); }
  std::uint32_t load() { return exec::run(ex, load_number(*program), dev); }
  void power_on() {
    dev.power_on();
    start();
  }

  sim::world world;
  sim::virtual_clock clock{world};
  exec::executor ex{time::clock_ref(clock)};
  std::vector<std::byte> media = std::vector<std::byte>(32 * 512);
  std::vector<std::byte> cache = std::vector<std::byte>(32 * 512);
  std::vector<std::byte> log = std::vector<std::byte>(64 * 512);
  memory_disk dev;
  flush_fails faulty{.disk = &dev};
  std::unique_ptr<kept_type> program;
};

template <class T>
void block_run(unsigned deep, unsigned at, std::uint64_t seed, tally& all) {
  disk<T> d(seed);
  std::uint32_t number = 1, safe = 1;
  bool lost = !d.claim() || !d.save(number);
  d.start(); // so that the first save confirms too
  const auto look = [&] {
    const std::uint32_t seen = d.load();
    lost |= seen < safe || seen > number;
  };
  for (unsigned i = 0; i < deep; ++i, at /= block_troubles) {
    const auto what = static_cast<trouble>(at % block_troubles);
    const block::power_faults faults{.seed = seed * 31 + i};
    if (what == trouble::cut_in_confirming || what == trouble::cut_in_copy)
      d.dev.cut_power_after_writes(what == trouble::cut_in_copy ? 2 : 1, faults);
    else if (what != trouble::cut_afterwards)
      d.faulty.fail_at =
          what == trouble::first_flush || what == trouble::first_flush_restart ? 1 : 2;
    if (d.save(++number))
      safe = number;
    else
      ++all.cuts;
    d.faulty.fail_at = 0;
    if (what == trouble::cut_afterwards)
      d.dev.power_cut(faults);
    if (!d.dev.powered())
      d.power_on();
    else if (what == trouble::first_flush_restart || what == trouble::second_flush_restart)
      d.start();
    look();
  }
  // Until here the cache may have shown what the media does not hold.
  d.dev.power_cut({.seed = seed * 31 + deep});
  d.power_on();
  look();
  ++all.runs;
  all.lost += lost;
}

template <class T>
tally block_sweep(unsigned deep, unsigned seeds) {
  tally all;
  unsigned ways = 1;
  for (unsigned i = 0; i < deep; ++i)
    ways *= block_troubles;
  for (unsigned at = 0; at < ways; ++at)
    for (unsigned seed = 0; seed < (seeds + share - 1) / share; ++seed)
      block_run<T>(deep, at, at * 1009ull + seed + 1, all);
  std::printf("  blocks, %4zu bytes, %u in a row: %u runs, %u failed saves, %u lost\n", sizeof(T),
              deep, all.runs, all.cuts, all.lost);
  return all;
}

} // namespace

TEST_CASE("kept: on blocks no broken saves in a row lose the value, failed flushes among them") {
  for (const unsigned deep : {1u, 2u, 3u}) {
    const unsigned seeds = deep == 3 ? 12 : 60;
    for (const tally& all :
         {block_sweep<counted>(deep, seeds), block_sweep<long_counted>(deep, seeds)}) {
      CHECK_EQ(all.lost, 0u);
      // Each trouble but the last one broke its save.
      CHECK_EQ(all.cuts * block_troubles, all.runs * deep * (block_troubles - 1));
    }
  }
}

TEST_CASE("kept: in flash no two broken saves in a row lose the value") {
  for (const part& what : parts) {
    const tally all = flash_sweep(what, 2, 1, 20);
    CHECK_EQ(all.lost, 0u);
    CHECK(all.cuts >= all.runs);
  }
}

TEST_CASE("kept: in flash no three broken saves in a row lose the value") {
  for (const part& what : parts) {
    const tally all = flash_sweep(what, 3, 1, 4);
    CHECK_EQ(all.lost, 0u);
    CHECK(all.cuts >= 2 * all.runs);
  }
}

TEST_CASE("kept: in flash a save that returns starts the count of broken ones again") {
  for (const part& what : {parts[1], parts[3]}) {
    const tally all = flash_sweep(what, 3, 3, 2);
    CHECK_EQ(all.lost, 0u);
    CHECK(all.cuts >= 6 * all.runs);
  }
}

TEST_CASE("kept: a page that is told too small for the chip loses values, and this sweep sees it") {
  const tally all = flash_sweep({.program_unit = 16, .page = 32}, 1, 1, 100);
  CHECK(all.lost > 0);
}
