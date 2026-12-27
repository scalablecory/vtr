// drive: what is on a card (list(), read(), free_bytes()), make_directory() and remove() with the
// power cut at each write, the dates that a clock gives, and coroutines that take turns.
#include "kit.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <functional>
#include <vtr/io/cancel.hpp>
#include <vtr/testing/panics.hpp>

using namespace drive_tests;
using drive_error = vtr::drive::error;

namespace {

constexpr std::string_view ours = "/log.csv";

struct rig {
  explicit rig(card& one, drive::options how = {.ours = ours}) : on(in, how) { in.put(one); }
  slot in;
  test_drive on;
};

// A sound card with /log.csv "one\n", /Notes on the garden.txt "roses" and /logs/2026/may.txt
// "may".
const std::vector<std::byte>& prepared() {
  static const std::vector<std::byte> bytes = [] {
    card one(4096);
    rig r(one);
    REQUIRE(run(r.in, r.on.erase_and_format()).ok());
    REQUIRE(run(r.in, r.on.append(ours, "one\n")).ok());
    REQUIRE(run(r.in, r.on.append("/Notes on the garden.txt", "roses")).ok());
    REQUIRE(run(r.in, r.on.make_directory("/logs/2026")).ok());
    REQUIRE(run(r.in, r.on.append("/logs/2026/may.txt", "may")).ok());
    return one.bytes();
  }();
  return bytes;
}

// The names in a directory, sorted, a directory's with a slash behind it.
std::vector<std::string> names_in(rig& r, std::string_view path) {
  auto files = run(r.in, r.on.list(path));
  REQUIRE(files.ok());
  std::vector<std::string> names;
  for (const drive::entry& one : *files.value)
    names.push_back(std::string(one.name) + (one.is_directory ? "/" : ""));
  std::ranges::sort(names);
  return names;
}
using names = std::vector<std::string>;

} // namespace

TEST_CASE("list() gives the files and directories of a directory, and writes nothing") {
  card one(prepared());
  rig r(one);
  for (const bool open : {false, true}) {
    if (open)
      REQUIRE(run(r.in, r.on.open({.read_only = true})).ok());
    CHECK(names_in(r, "/") == names{"Notes on the garden.txt", "log.csv", "logs/"});
    CHECK(names_in(r, "") == names_in(r, "/"));
    CHECK(names_in(r, "/logs") == names{"2026/"});
    CHECK(names_in(r, "/LOGS/2026/") == names{"may.txt"});
    CHECK(names_in(r, "/none").empty());
    CHECK(names_in(r, "/none/more").empty());
    CHECK(run(r.in, r.on.list("/log.csv")).is(kit::error::not_dir));
    auto files = run(r.in, r.on.list("/"));
    REQUIRE(files.ok());
    drive::listing& all = *files.value;
    CHECK(all.is_whole());
    CHECK_EQ(all.size(), std::size_t{3});
    std::ranges::sort(all, {}, &drive::entry::name);
    CHECK_EQ(all[0].size, 5u);
    CHECK(!all[0].is_directory);
    CHECK(all[0].changed == drive::date_time{});
    CHECK_EQ(all[2].size, 0u);
    CHECK_EQ(r.on.is_open(), open);
  }
  CHECK_EQ(r.in.changes(), 0u);
}

TEST_CASE("a listing holds more names than its first pages, and stays when the card has gone") {
  card one(prepared());
  rig r(one);
  REQUIRE(run(r.in, r.on.make_directory("/many")).ok());
  REQUIRE(run(r.in, r.on.open()).ok());
  names expected;
  std::size_t bytes = 0;
  for (int i = 0; i < 180; ++i) {
    expected.push_back("file " + std::to_string(1000 + i) + std::string(i % 40, 'n'));
    bytes += expected.back().size();
    REQUIRE(run(r.in, r.on.append("/many/" + expected.back(), "x")).ok());
  }
  CHECK(bytes > 4096); // more than the first page of names, and the first of entries
  CHECK(expected.size() * sizeof(drive::entry) > 4096);
  drive::listing kept;
  {
    auto files = run(r.in, r.on.list("/many"));
    REQUIRE(files.ok());
    kept = std::move(*files.value);
  }
  r.in.put(nullptr);
  r.on.forget();
  REQUIRE(kept.size() == expected.size());
  std::ranges::sort(kept, {}, &drive::entry::name);
  for (std::size_t i = 0; i < expected.size(); ++i)
    CHECK(kept[i].name == expected[i]);
  drive::listing moved(std::move(kept));
  CHECK(moved[7].name == expected[7]);
  CHECK(moved.is_whole());

  r.in.put(one);
  const auto some = run(r.in, r.on.list("/many", {.at_most = 10}));
  REQUIRE(some.ok());
  CHECK_EQ(some.value->size(), std::size_t{10});
  CHECK(!some.value->is_whole());
  const auto exact = run(r.in, r.on.list("/many", {.at_most = 180}));
  CHECK(exact.value->is_whole());
  CHECK(run(r.in, r.on.list("/none", {.at_most = 0})).value->is_whole());
}

#if defined(DRIVE_TESTS_EXFAT) // FAT has no checksum by which an entry could be damaged
TEST_CASE("a listing leaves out an entry that is damaged, and is not whole then") {
  std::vector<std::byte> bytes = prepared();
  const std::array<std::byte, 6> name{std::byte{'m'}, {}, std::byte{'a'}, {}, std::byte{'y'}, {}};
  const auto at = std::ranges::search(bytes, name);
  REQUIRE(!at.empty());
  at.front() = std::byte{'M'};
  card one(std::move(bytes));
  rig r(one);
  auto files = run(r.in, r.on.list("/logs/2026"));
  REQUIRE(files.ok());
  CHECK(files.value->empty());
  CHECK(!files.value->is_whole());
}
#endif

TEST_CASE("read() gives a file in parts of the memory's size, and nothing at its end") {
  card one(prepared());
  rig r(one);
  std::string film;
  for (int i = 0; film.size() < 10'000; ++i)
    film += std::to_string(i) + ' ';
  REQUIRE(run(r.in, r.on.append("/film", film)).ok());
  const unsigned written = r.in.changes();
  for (const std::size_t size : {1000uz, 777uz, 10'000uz, 20'000uz}) {
    std::vector<char> memory(size);
    std::string all;
    unsigned parts = 0;
    for (;; ++parts) {
      const auto part = run(r.in, r.on.read("/film", all.size(), std::span(memory)));
      REQUIRE(part.ok());
      if (!*part.value)
        break;
      CHECK_EQ((*part.value)->size(), std::min(size, film.size() - all.size()));
      all += **part.value;
    }
    CHECK(all == film);
    CHECK_EQ(parts, (film.size() + size - 1) / size);
  }
  std::array<char, 8> memory;
  CHECK(!*run(r.in, r.on.read("/none", 0, memory)).value);
  CHECK(!*run(r.in, r.on.read("/film", film.size() + 1, memory)).value);
  CHECK(!*run(r.in, r.on.read("/film", ~std::uint64_t{0}, memory)).value);
  CHECK(run(r.in, r.on.read("/logs", 0, memory)).is(kit::error::is_dir));
  CHECK_EQ(r.in.changes(), written);
  CHECK(vtr::testing::panics([&] { (void)run(r.in, r.on.read("/film", 0, std::span<char>{})); }));
}

TEST_CASE("read() takes the whole file beside a name that a cut keep() emptied, as load() does") {
  card start(prepared());
  bare_volume v(start);
  REQUIRE(v.mount());
  const std::string text = "the new settings, kept";
  char beside[40];
  std::snprintf(beside, sizeof beside, "/set.txt.%08X.new",
                static_cast<unsigned>(crc32(std::as_bytes(std::span(text)))));
  v.put("/set.txt", "");
  v.put(beside, text);
  REQUIRE(v.unmount());
  card one(v.bytes);
  rig r(one);
  std::array<char, 8> memory;
  CHECK(text_of(*run(r.in, r.on.read("/set.txt", 4, memory)).value) == text.substr(4, 8));
  CHECK_EQ(r.in.changes(), 0u);
  // What is beside it does not have the checksum of its name: the empty file counts.
  REQUIRE(v.mount());
  v.put(beside, "THE new settings, kept");
  REQUIRE(v.unmount());
  card other(v.bytes);
  rig wrong(other);
  CHECK(!*run(wrong.in, wrong.on.read("/set.txt", 0, memory)).value);
}

TEST_CASE("free_bytes() is what is left for files, and writes nothing") {
  card one(prepared());
  rig r(one);
  const auto before = run(r.in, r.on.free_bytes());
  REQUIRE(before.ok());
  CHECK(*before.value > 1'500'000);
  CHECK(*before.value < 4096 * 512);
  CHECK_EQ(r.in.changes(), 0u);
  const std::string film(300'000, 'f');
  REQUIRE(run(r.in, r.on.append("/film", film)).ok());
  const std::uint64_t after = *run(r.in, r.on.free_bytes()).value;
  CHECK(*before.value - after >= film.size());
  CHECK(*before.value - after < film.size() + 8192);
  REQUIRE(run(r.in, r.on.append("/rest", std::string(after, 'r'))).ok()); // it is really there
  CHECK_EQ(*run(r.in, r.on.free_bytes()).value, 0u);
  CHECK(run(r.in, r.on.remove("/film")).ok());
  CHECK(*run(r.in, r.on.free_bytes()).value >= film.size());
}

TEST_CASE("make_directory() makes those above it too, and does nothing when it is there") {
  card one(prepared());
  rig r(one);
  REQUIRE(run(r.in, r.on.make_directory("/a/b c d e f g h i j/C")).ok());
  REQUIRE(run(r.in, r.on.make_directory("//a//B C D E F G H I J//d/")).ok());
  REQUIRE(run(r.in, r.on.make_directory("/logs")).ok());
  REQUIRE(run(r.in, r.on.make_directory("/")).ok());
  CHECK(names_in(r, "/") == names{"Notes on the garden.txt", "a/", "log.csv", "logs/"});
  CHECK(names_in(r, "/a") == names{"b c d e f g h i j/"});
  CHECK(names_in(r, "/a/b c d e f g h i j") == names{"C/", "d/"});
  CHECK(names_in(r, "/logs") == names{"2026/"});
  CHECK(run(r.in, r.on.make_directory("/log.csv")).is(kit::error::not_dir));
  CHECK(run(r.in, r.on.make_directory("/log.csv/more")).is(kit::error::not_dir));
  CHECK(run(r.in, r.on.make_directory("/x:y")).is(kit::error::invalid_name));
  REQUIRE(run(r.in, r.on.append("/a/b c d e f g h i j/d/file", "text")).ok());
  CHECK(loaded(one, "/a/b c d e f g h i j/d/file") == "text");
}

TEST_CASE("remove() removes a file or an empty directory, and says whether there was one") {
  card one(prepared());
  rig r(one);
  CHECK(*run(r.in, r.on.remove("/NOTES on the garden.txt")).value);
  CHECK(!*run(r.in, r.on.remove("/Notes on the garden.txt")).value);
  CHECK(!*run(r.in, r.on.remove("/none/more")).value);
  CHECK(run(r.in, r.on.remove("/logs")).is(kit::error::not_empty));
  CHECK(run(r.in, r.on.remove("/logs/2026")).is(kit::error::not_empty));
  CHECK(!run(r.in, r.on.remove("/")).ok());
  CHECK(*run(r.in, r.on.remove("/logs/2026/may.txt")).value);
  CHECK(*run(r.in, r.on.remove("/logs/2026")).value);
  CHECK(*run(r.in, r.on.remove("/logs")).value);
  CHECK(names_in(r, "/") == names{"log.csv"});
  bare_volume v(one);
  REQUIRE(v.mount(true));
  CHECK_EQ(v.faults(), 0u);
}

TEST_CASE("remove() takes what a cut keep() left beside the file with it") {
  card start(prepared());
  bare_volume v(start);
  REQUIRE(v.mount());
  v.put("/set.txt", "");
  v.put("/set.txt.1A2B3C4D.new", "a part");
  v.put("/set.txt.00000001.new", "another");
  REQUIRE(v.unmount());
  card one(v.bytes);
  rig r(one);
  CHECK(*run(r.in, r.on.remove("/set.txt")).value);
  CHECK(names_in(r, "/") == names{"Notes on the garden.txt", "log.csv", "logs/"});
}

TEST_CASE("make_directory() and remove() fail once at each write or flush, and it costs nothing") {
  unsigned failures = 0;
  for (const bool removes : {false, true})
    for (unsigned at = 1;; ++at) {
      card one(prepared());
      rig r(one);
      REQUIRE(run(r.in, r.on.open()).ok());
      r.in.fail_at = at;
      if (removes)
        CHECK(*run(r.in, r.on.remove("/Notes on the garden.txt")).value);
      else
        CHECK(run(r.in, r.on.make_directory("/logs/2027/a long name of a month")).ok());
      if (!r.in.failed)
        break;
      ++failures;
      r.in.fail_at = 0;
      rig next(one);
      const names all = names_in(next, "/");
      CHECK_EQ(std::ranges::contains(all, "Notes on the garden.txt"), !removes);
      CHECK_EQ(names_in(next, "/logs").size(), removes ? 1u : 2u);
      CHECK_EQ(names_in(next, "/logs/2027").size(), removes ? 0u : 1u);
      REQUIRE(run(r.in, r.on.close()).ok());
      bare_volume v(one);
      REQUIRE(v.mount(true));
      CHECK_EQ(v.faults(), 0u);
    }
  CHECK(failures > 10);
}

namespace {

// Cuts the power at each write of `change`, and in the next try once more. After each cut the next
// start's repair runs, and `check(r, done)` looks at the card; `done`: the call had returned.
unsigned cut_everywhere(const std::vector<std::byte>& start, block::tear_shape shape,
                        unsigned seeds, auto change, auto check) {
  unsigned cuts = 0;
  for (unsigned at = 1, whole = 0; whole == 0; ++at)
    for (unsigned seed = 0; seed < seeds; ++seed) {
      card one(start);
      {
        rig r(one);
        one.dev.cut_power_after_writes(at, {.seed = seed, .shape = shape});
        const bool done = change(r);
        if (done && one.dev.powered()) {
          ++whole;
          break;
        }
        ++cuts;
        one.dev.power_on();
        CHECK(loaded(one, ours) == "one\n"); // of a file that has nothing to do with it
        rig after(one);
        REQUIRE(run(after.in, after.on.open()).ok());
        check(after, done);
        REQUIRE(run(after.in, after.on.close()).ok());
      }
      {
        rig again(one);
        one.dev.cut_power_after_writes(1 + seed % 25, {.seed = seed + 1000, .shape = shape});
        const bool done = change(again);
        one.dev.power_on();
        rig after(one);
        REQUIRE(run(after.in, after.on.open()).ok());
        check(after, done);
        REQUIRE(run(after.in, after.on.close()).ok());
      }
      rig last(one);
      CHECK(change(last));
      check(last, true);
      CHECK(loaded(one, ours) == "one\n");
      CHECK(loaded(one, "/logs/2026/may.txt") == "may");
      bare_volume v(one);
      REQUIRE(v.mount(true));
      CHECK_EQ(v.faults(), 0u);
    }
  return cuts;
}

} // namespace

TEST_CASE("a power cut in make_directory() leaves whole directories that are empty, or none") {
  const std::string first = "a year of the garden", second = "its first month";
  const std::string path = "/" + first + "/" + second;
  for (const auto shape : {block::tear_shape::any, block::tear_shape::new_prefix}) {
    unsigned none = 0, one = 0, both = 0;
    const unsigned cuts = cut_everywhere(
        prepared(), shape, 60, [&](rig& r) { return run(r.in, r.on.make_directory(path)).ok(); },
        [&](rig& r, bool done) {
          names all = names_in(r, "/");
          const bool there = std::erase(all, first + "/") != 0;
          CHECK(all == names{"Notes on the garden.txt", "log.csv", "logs/"}); // no part of a name
          const names inside = names_in(r, "/" + first);
          if (!inside.empty())
            CHECK_EQ(inside[0], second + "/");
          CHECK(inside.size() < 2);
          CHECK(names_in(r, path).empty());
          if (done)
            CHECK(!inside.empty());
          none += !there;
          one += there && inside.empty();
          both += !inside.empty();
        });
    std::printf("%u cuts: none %u, one %u, both %u\n", cuts, none, one, both);
    CHECK(cuts > 500);
    CHECK(none > 50);
    CHECK(one > 50);
    CHECK(both > 50);
  }
}

TEST_CASE("a power cut in remove() leaves the file with all its bytes, or no file") {
  // As a cut in a keep() can leave it: the new bytes beside an empty file, and some of an older
  // try.
  const std::string text(1500, 'n');
  const std::string_view name = "/settings of the garden.txt";
  card start(prepared());
  bare_volume v(start);
  REQUIRE(v.mount());
  char beside[60];
  std::snprintf(beside, sizeof beside, "%s.%08X.new", name.data(),
                static_cast<unsigned>(crc32(std::as_bytes(std::span(text)))));
  v.put(name, "");
  v.put(beside, text);
  v.put("/settings of the garden.txt.1A2B3C4D.new", "a part");
  REQUIRE(v.unmount());
  for (const auto shape : {block::tear_shape::any, block::tear_shape::new_prefix}) {
    unsigned there = 0, gone = 0;
    const unsigned cuts = cut_everywhere(
        v.bytes, shape, 60, [&](rig& r) { return run(r.in, r.on.remove(name)).ok(); },
        [&](rig& r, bool done) {
          std::vector<char> memory(2000);
          const auto found = run(r.in, r.on.load(name, std::span(memory)));
          REQUIRE(found.ok());
          if (*found.value)
            CHECK(!done && **found.value == text);
          else
            CHECK(names_in(r, "/") == names{"Notes on the garden.txt", "log.csv", "logs/"});
          there += found.value->has_value();
          gone += !*found.value;
        });
    std::printf("%u cuts: there %u, gone %u\n", cuts, there, gone);
    CHECK(cuts > 500);
    CHECK(there > 100);
    CHECK(gone > 100);
  }
}

TEST_CASE("a clock dates each file that a call makes or changes, in the time of the place") {
  card one(prepared());
  slot in;
  in.put(one);
  set_clock clock;
  dated_drive on(in, clock, {.ours = ours, .minutes_east = 60});
  const auto date_of = [&](std::string_view directory, std::string_view name) {
    const auto files = run(in, on.list(directory));
    REQUIRE(files.ok());
    for (const drive::entry& each : *files.value)
      if (each.name == name)
        return each.changed;
    REQUIRE(false);
    return drive::date_time{};
  };
  constexpr drive::date_time morning{
      .year = 2026, .month = 12, .day = 26, .hour = 9, .minute = 30, .second = 10};
  REQUIRE(run(in, on.append(ours, "two\n")).ok());
  REQUIRE(run(in, on.keep("/set.txt", "20")).ok());
  REQUIRE(run(in, on.make_directory("/new")).ok());
  CHECK(date_of("/", "log.csv") == morning);
  CHECK(date_of("/", "set.txt") == morning);
  CHECK(date_of("/", "new") == morning);
  CHECK(date_of("/", "Notes on the garden.txt") == drive::date_time{}); // not touched

  REQUIRE(run(in, on.open()).ok()); // on a drive that stays open each call asks the clock again
  clock.now += 24 * 3600 * 1000 * std::uint64_t{6}; // the new year's first day
  REQUIRE(run(in, on.append(ours, "three\n")).ok());
  CHECK(
      date_of("/", "log.csv") ==
      drive::date_time{.year = 2027, .month = 1, .day = 1, .hour = 9, .minute = 30, .second = 10});
  CHECK(date_of("/", "set.txt") == morning);
  REQUIRE(run(in, on.close()).ok());

  // A clock that nobody has set.
  clock.now = 5000;
  dated_drive later(in, clock, {.ours = ours});
  REQUIRE(run(in, later.append("/x", "x")).ok());
  CHECK(date_of("/", "x") == drive::date_time{});
}

TEST_CASE("a time is a date of the place, at the ends of days, years and what a card can hold") {
  using drive::date_time, drive::detail::date_at, drive::detail::date_of;
  constexpr std::uint64_t new_year = 1'798'761'600'000; // the start of 2027, UTC
  CHECK(date_at(new_year, 0) == date_time{.year = 2027});
  CHECK(date_at(new_year - 1, 0) ==
        date_time{.year = 2026, .month = 12, .day = 31, .hour = 23, .minute = 59, .second = 59});
  CHECK(date_at(new_year, -300) == date_time{.year = 2026, .month = 12, .day = 31, .hour = 19});
  CHECK(date_at(new_year - 1, 330) ==
        date_time{.year = 2027, .hour = 5, .minute = 29, .second = 59});
  CHECK(date_at(0, -60) == date_time{.year = 1969, .month = 12, .day = 31, .hour = 23});
  CHECK(date_of(0x00210000) == date_time{});
  CHECK(date_of(0xff9fbf7d) ==
        date_time{.year = 2107, .month = 12, .day = 31, .hour = 23, .minute = 59, .second = 58});
}

TEST_CASE("a name in another spelling is the same file in any alphabet, for every call") {
  card one(prepared());
  rig r(one);
  REQUIRE(run(r.in, r.on.keep("/Été.txt", "sun")).ok());
  REQUIRE(run(r.in, r.on.keep("/ÉTÉ.TXT", "rain")).ok());
  CHECK(loaded(one, "/été.txt") == "rain");
  CHECK_EQ(names_in(r, "/").size(), std::size_t{4});
  // What a cut left beside it, under a third spelling.
  bare_volume v(one);
  REQUIRE(v.mount());
  v.put("/été.TXT.1A2B3C4D.new", "a part");
  REQUIRE(v.unmount());
  card cut(v.bytes);
  rig next(cut);
  REQUIRE(run(next.in, next.on.append("/éTÉ.txt", "!")).ok());
  CHECK(loaded(cut, "/été.txt") == "rain!");
  CHECK_EQ(names_in(next, "/").size(), std::size_t{4});
}

TEST_CASE("calls of several coroutines on one drive run one after another, in their order") {
  card one(prepared());
  for (const bool open : {false, true}) {
    rig r(one);
    if (open)
      REQUIRE(run(r.in, r.on.open()).ok());
    std::array<outcome<nothing>, 6> out;
    std::array<bool, 6> done{};
    const std::string before = open ? "" : loaded(one, "/turns");
    for (int i = 0; i < 6; ++i) {
      static constexpr std::string_view lines[] = {"0", "1", "2", "3", "4", "5"};
      const auto at = static_cast<std::size_t>(i);
      REQUIRE(start_detached(watch(r.on.append("/turns", lines[at]), out[at], done[at])));
    }
    while (!std::ranges::all_of(done, std::identity{}) && r.in.poll()) {
    }
    for (std::size_t i = 0; i < 6; ++i)
      CHECK(done[i] && out[i].ok());
    if (open)
      REQUIRE(run(r.in, r.on.close()).ok());
  }
  CHECK(loaded(one, "/turns") == "012345012345");
}

TEST_CASE("a call whose turn comes after one that failed works") {
  card one(prepared());
  rig r(one);
  std::array<outcome<nothing>, 2> out;
  std::array<bool, 2> done{};
  REQUIRE(start_detached(watch(r.on.append("/logs", "x"), out[0], done[0]))); // a directory
  REQUIRE(start_detached(watch(r.on.append(ours, "two\n"), out[1], done[1])));
  while (!done[1] && r.in.poll()) {
  }
  CHECK(out[0].is(kit::error::is_dir));
  CHECK(out[1].ok());
  CHECK(loaded(one, ours) == "one\ntwo\n");
}

TEST_CASE("a turn that a program does not use goes to the next one that waits") {
  card one(prepared());
  rig r(one);
  const auto look_only = [](rig& on) -> task<void> { CHECK(co_await on.on.turn({})); };
  std::array<outcome<nothing>, 4> out;
  std::array<bool, 4> done{};
  REQUIRE(start_detached(watch(r.on.append(ours, "a\n"), out[0], done[0])));
  REQUIRE(start_detached(watch(look_only(r), out[1], done[1])));
  REQUIRE(start_detached(watch(look_only(r), out[2], done[2])));
  REQUIRE(start_detached(watch(r.on.append(ours, "b\n"), out[3], done[3])));
  while (r.in.poll()) {
  }
  CHECK(std::ranges::all_of(done, std::identity{}));
  CHECK(loaded(one, ours) == "one\na\nb\n");
}

TEST_CASE("a coroutine that is asked to stop while it waits for its turn does not get it") {
  card one(prepared());
  rig r(one);
  io::cancel_source stopping;
  std::string order;
  const auto next = [](rig& on, io::cancel_token stop, std::string& said, char name) -> task<void> {
    const bool mine = co_await on.on.turn(stop);
    said += mine ? name : '-';
    if (mine)
      co_await on.on.append("/turns", std::string_view(&name, 1));
  };
  std::array<outcome<nothing>, 5> out;
  std::array<bool, 5> done{};
  REQUIRE(start_detached(watch(r.on.append("/turns", "0"), out[0], done[0])));
  REQUIRE(start_detached(watch(next(r, {}, order, 'a'), out[1], done[1])));
  REQUIRE(start_detached(watch(next(r, stopping.token(), order, 'b'), out[2], done[2])));
  REQUIRE(start_detached(watch(next(r, {}, order, 'c'), out[3], done[3])));
  stopping.request_cancel();
  REQUIRE(start_detached(watch(next(r, stopping.token(), order, 'd'), out[4], done[4])));
  CHECK(order == "-"); // it was asked before it came
  while (!std::ranges::all_of(done, std::identity{}) && r.in.poll()) {
  }
  CHECK(order == "--ac");
  CHECK(loaded(one, "/turns") == "0ac");
}
