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

// A build without optimization, the component's own, or with AddressSanitizer does a quarter of the
// runs: all of them take it 55 to 76 s. Under an emulator (CMakeLists.txt) all take 350 s: there
// each place gets one run, and three broken saves in a row take every 11th of their places, which
// has each step of each save.
#ifdef KEPT_TESTS_EMULATED
constexpr unsigned share = 60, stride_of_three = 11;
#elif defined(__OPTIMIZE__) && !__has_feature(address_sanitizer)
constexpr unsigned share = 1, stride_of_three = 1;
#else
constexpr unsigned share = 4, stride_of_three = 1;
#endif
constexpr unsigned stride(unsigned deep) { return deep == 3 ? stride_of_three : 1; }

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
  unsigned alarms = 0; // loads after which may_be_older() was true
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
  bool can_fail = false; // a read of what a cut has damaged
};
constexpr part parts[] = {
    {.program_unit = 1},
    {.program_unit = 16},
    {.program_unit = 256},
    {.program_unit = 16, .damage = flash::cut_damage::own_range, .page = 32},
    {.program_unit = 16, .can_fail = true},
    {.program_unit = 256, .can_fail = true},
};

struct chip {
  chip(const part& what, std::uint64_t seed)
      : page(what.page), units(cells.size() / what.program_unit, flash::unit_state::erased),
        dev(ex, cells, units,
            {.program_unit = what.program_unit,
             .damage = what.damage,
             .unspecified = flash::unspecified_reads::settle_at_start,
             .unspecified_fails = what.can_fail,
             .seed = seed}) {}

  auto place() { return kept::value<counted>(dev, {.name = "power test", .page = page}); }
  bool save(std::uint32_t number) {
    auto kept = place();
    return exec::run(ex, ::save(kept, number), world);
  }
  std::uint32_t load() {
    auto kept = place();
    const std::uint32_t seen = exec::run(ex, ::load(kept), world);
    alarms += kept.may_be_older();
    return seen;
  }

  unsigned alarms = 0; // loads after which may_be_older() was true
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
  all.alarms += c.alarms;
}

tally flash_sweep(const part& what, unsigned deep, unsigned rounds, unsigned seeds) {
  tally all;
  unsigned ways = 1;
  for (unsigned i = 0; i < deep; ++i)
    ways *= flash_steps;
  for (unsigned at = 0; at < ways; at += stride(deep))
    for (unsigned seed = 0; seed < (seeds + share - 1) / share; ++seed)
      flash_run(what, deep, at, rounds, at * 1009ull + seed + 1, all);
  std::printf("  flash, programmed by %3u bytes, pages of %3u%s: %u runs, %u cuts, %u lost, "
              "%u alarms\n",
              what.program_unit, what.page, what.can_fail ? ", reads can fail" : "", all.runs,
              all.cuts, all.lost, all.alarms);
  // A cut is no loss of a finished save, and only a copy that cannot be read passes for one.
  CHECK_EQ(all.alarms != 0, what.can_fail);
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
// The program ended in the middle of a save, and the disk knows nothing of it.
struct killed {};
// A disk whose n-th flush from now can fail: it then loses some of what it had in its cache,
// and goes on showing it. Or the program is killed in its place.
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
    if (fail_at != 0 && --fail_at == 0) {
      if (kills)
        throw killed{};
      disk->fail_next(1);
    }
    return disk->flush(stop);
  }
  memory_disk* disk;
  unsigned fail_at = 0;
  bool kills = false;
};

// How one save goes wrong: it has two writes, the copy and its mark, each with its flush.
enum class trouble : unsigned {
  cut_in_copy,
  cut_in_mark,
  copy_flush, // it fails, and the program saves again
  mark_flush,
  copy_flush_restart, // it fails, and another run of the program saves again: no power cut
  mark_flush_restart,
  killed_before_copy_flush, // the same without a failure: the cache goes on
  killed_before_mark_flush,
  cut_afterwards,
  count_
};
constexpr unsigned block_troubles = static_cast<unsigned>(trouble::count_);

// What a sector that a cut has torn reads as: old and new bytes, or a failure, for a disk whose
// sectors have that many blocks of 512 bytes.
enum class torn : std::uint32_t { mixed = 0, unreadable = 1, unreadable_4096 = 8 };

template <class T>
struct disk {
  disk(torn how, std::uint64_t seed) : dev({.seed = seed}, media, cache, log) {
    std::ranges::fill(media, std::byte{0});
    if (how != torn::mixed)
      dev.torn_blocks_fail(health, static_cast<std::uint32_t>(how));
    start();
  }
  // A disk with these bytes, that says yes to a flush and does nothing.
  explicit disk(const std::vector<std::byte>& had)
      : media(had), cache(had), dev({.flush_lies = true}, media, cache, log) {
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
    } catch (const killed&) {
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

  static auto make(flush_fails& on) { return kept::value<T>(on, {.at = 8, .name = "power test"}); }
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
  std::vector<std::byte> media = std::vector<std::byte>(40 * 512);
  std::vector<block::block_health> health = std::vector<block::block_health>(40);
  std::vector<std::byte> cache = std::vector<std::byte>(40 * 512);
  std::vector<std::byte> log = std::vector<std::byte>(64 * 512);
  memory_disk dev;
  flush_fails faulty{.disk = &dev};
  std::unique_ptr<kept_type> program;
};

template <class T>
void block_run(torn how, unsigned deep, unsigned at, std::uint64_t seed, tally& all) {
  disk<T> d(how, seed);
  std::uint32_t number = 1, safe = 1;
  bool lost = !d.claim() || !d.save(number);
  if (seed % 2 == 0) // or the same run of the program goes on
    d.start();
  const auto look = [&] {
    const std::uint32_t seen = d.load();
    lost |= seen < safe || seen > number;
    all.alarms += d.program->may_be_older();
  };
  for (unsigned i = 0; i < deep; ++i, at /= block_troubles) {
    const auto what = static_cast<trouble>(at % block_troubles);
    const block::power_faults faults{.seed = seed * 31 + i};
    const bool is_killed =
        what == trouble::killed_before_copy_flush || what == trouble::killed_before_mark_flush;
    const bool in_copy = what == trouble::copy_flush || what == trouble::copy_flush_restart ||
                         what == trouble::killed_before_copy_flush;
    d.faulty.kills = is_killed;
    if (what == trouble::cut_in_copy || what == trouble::cut_in_mark)
      d.dev.cut_power_after_writes(what == trouble::cut_in_copy ? 1 : 2, faults);
    else if (what != trouble::cut_afterwards)
      d.faulty.fail_at = in_copy ? 1 : 2;
    if (d.save(++number))
      safe = number;
    else
      ++all.cuts;
    d.faulty.fail_at = 0;
    if (what == trouble::cut_afterwards)
      d.dev.power_cut(faults);
    if (!d.dev.powered())
      d.power_on();
    else if (is_killed || what == trouble::copy_flush_restart ||
             what == trouble::mark_flush_restart)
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
tally block_sweep(torn how, unsigned deep, unsigned seeds) {
  tally all;
  unsigned ways = 1;
  for (unsigned i = 0; i < deep; ++i)
    ways *= block_troubles;
  for (unsigned at = 0; at < ways; at += stride(deep))
    for (unsigned seed = 0; seed < (seeds + share - 1) / share; ++seed)
      block_run<T>(how, deep, at, at * 1009ull + seed + 1, all);
  std::printf("  blocks, %4zu bytes, torn sectors %s %u, %u in a row: %u runs, %u failed saves, "
              "%u lost, %u alarms\n",
              sizeof(T), how == torn::mixed ? "mixed" : "fail by", static_cast<unsigned>(how), deep,
              all.runs, all.cuts, all.lost, all.alarms);
  return all;
}

void no_value_is_lost(torn how) {
  for (const unsigned deep : {1u, 2u, 3u}) {
    const unsigned seeds = deep == 1 ? 60 : deep == 2 ? 24 : 6;
    for (const tally& all :
         {block_sweep<counted>(how, deep, seeds), block_sweep<long_counted>(how, deep, seeds)}) {
      CHECK_EQ(all.lost, 0u);
      if (deep == 1) // no save that ended was lost, and none is said to be
        CHECK_EQ(all.alarms, 0u);
      // Each trouble but the last one broke its save.
      if (stride(deep) == 1)
        CHECK_EQ(all.cuts * block_troubles, all.runs * deep * (block_troubles - 1));
      else
        CHECK(all.cuts >= 2 * all.runs);
    }
  }
}

// What is there after a cut on a disk whose flush lies: the number of that save, 0 for none, or -1
// for a refusal; and -2 for bytes that nobody saved.
template <class T>
task<int> found_by(auto& kept) {
  try {
    const std::optional<T> now = co_await kept.load();
    if (!now)
      co_return 0;
    const std::uint32_t number = number_of(*now);
    co_return number == 0 ? -2 : static_cast<int>(number);
  } catch (const failure&) {
    co_return -1;
  }
}

template <class T>
void lies_to_kept() {
  unsigned newest = 0, older = 0, none = 0, refused = 0;
  for (std::uint64_t seed = 1; seed <= 400; ++seed) {
    disk<T> honest(torn::mixed, seed);
    REQUIRE(honest.claim());
    REQUIRE(honest.save(1));
    disk<T> d(honest.media);
    const auto last = static_cast<int>(2 + seed % 5);
    for (int number = 2; number <= last; ++number)
      REQUIRE(d.save(static_cast<std::uint32_t>(number)));
    d.dev.power_cut({.seed = seed});
    d.power_on();
    const int seen = exec::run(d.ex, found_by<T>(*d.program), d.dev);
    CHECK(seen >= -1);
    CHECK(seen <= last);
    ++(seen == last ? newest : seen > 0 ? older : seen == 0 ? none : refused);
  }
  std::printf("  blocks, %4zu bytes, a flush that lies: %u newest, %u older, %u none, %u refused\n",
              sizeof(T), newest, older, none, refused);
  CHECK(newest != 0);
  CHECK(older != 0);
}

} // namespace

TEST_CASE("kept: a disk whose flush lies can lose values, and never gives one that nobody saved") {
  lies_to_kept<counted>();
  lies_to_kept<long_counted>();
}

TEST_CASE("kept: on blocks no broken saves in a row lose the value, failed flushes among them") {
  no_value_is_lost(torn::mixed);
}

TEST_CASE("kept: on blocks a torn sector that cannot be read loses no value either") {
  no_value_is_lost(torn::unreadable);
}

TEST_CASE("kept: on blocks a torn sector of 4096 bytes behind blocks of 512 loses no value") {
  no_value_is_lost(torn::unreadable_4096);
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
  for (const part& what : {parts[1], parts[3], parts[4]}) {
    const tally all = flash_sweep(what, 3, 3, 2);
    CHECK_EQ(all.lost, 0u);
    CHECK(all.cuts >= 6 * all.runs);
  }
}
