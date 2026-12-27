// drive: each call with each of its coroutine frames refused in turn, on a closed drive and on an
// open one: it says so, and neither the card nor the drive is worse for it.
#include "kit.hpp"

#include <array>
#include <vtr/allocators/testing/refuse_nth.hpp>

using namespace drive_tests;
using refused_frames::refuse_nth;

namespace {

constexpr std::string_view ours = "/station-7.csv", settings = "/station-7.txt";

struct call {
  const char* name;
  task<void> (*work)(test_drive&);
};

task<void> load(test_drive& on) {
  static std::array<char, 64> memory;
  (void)co_await on.load(ours, memory);
}
task<void> holds(test_drive& on) { (void)co_await on.holds(ours); }
task<void> read(test_drive& on) {
  static std::array<char, 64> memory;
  (void)co_await on.read(ours, 1, memory);
}
task<void> list(test_drive& on) { (void)co_await on.list("/"); }
task<void> free_bytes(test_drive& on) { (void)co_await on.free_bytes(); }
task<void> remove(test_drive& on) { (void)co_await on.remove("/other.txt"); }
const call calls[] = {
    {"open", [](test_drive& on) { return on.open(); }},
    {"append", [](test_drive& on) { return on.append(ours, "two\n"); }},
    {"keep", [](test_drive& on) { return on.keep(settings, "21 degrees\n"); }},
    {"load", load},
    {"holds", holds},
    {"read", read},
    {"list", list},
    {"free_bytes", free_bytes},
    {"make_directory", [](test_drive& on) { return on.make_directory("/logs/new"); }},
    {"remove", remove},
    {"repair", [](test_drive& on) { return on.repair(); }},
    {"close", [](test_drive& on) { return on.close(); }},
};

// The call with its n-th frame refused; the frames of this one and its callers are there.
task<void> refused_at(test_drive& on, const call& of, std::size_t n, std::size_t count,
                      bool& refused) {
  const refuse_nth refusal(n, count);
  struct note {
    const refuse_nth& of;
    bool& refused;
    ~note() { refused = of.refused() != 0; }
  } const at_the_end{refusal, refused};
  co_await of.work(on);
}

const std::vector<std::byte>& prepared(bool marked) {
  static const auto made = [] {
    card one(4096);
    slot in;
    in.put(one);
    test_drive on(in, {.ours = ours});
    // Few clusters: exFAT's repair has a frame for each.
    REQUIRE(run(in, on.erase_and_format({.sectors_per_cluster = kit::is_exfat ? 64u : 0u})).ok());
    REQUIRE(run(in, on.keep(settings, "20 degrees\n")).ok());
    REQUIRE(run(in, on.append(ours, "one\n")).ok());
    REQUIRE(run(in, on.append("/other.txt", "other")).ok());
    const auto sound = one.bytes();
    REQUIRE(run(in, on.open()).ok());
    REQUIRE(run(in, on.append(ours, "")).ok());
    REQUIRE(run(in, on.append("/more.txt", "more")).ok());
    return std::array{sound, one.bytes()}; // the second was not unmounted
  }();
  return made[marked];
}

// The drive and its card before the call.
struct state {
  bool open = false;
  bool marked = false; // a write was broken off on the card
};
// How many frames are refused; `leave`: nothing more is written then, and an open drive is closed
// at once.
struct refusals {
  std::size_t count = 1;
  bool leave = false;
};
constexpr refusals one_frame{}, all_later{refuse_nth::every_later},
    all_and_leave{refuse_nth::every_later, true};

// Each call with each of its frames refused: it leaves the files as they were or changed, and the
// next call works. The order of the cases below makes shards of like length (CMakeLists.txt): the
// n-th case of the first four is in one with the n-th of the others.
void refuse_each_frame(state before, std::initializer_list<refusals> ways) {
  const auto [open, marked] = before;
  for (const call& each : calls)
    for (const auto& [count, leave] : ways) {
      std::string trouble;
      std::size_t frame = 1;
      const auto check = [&](bool holds, const char* what) {
        if (!holds && trouble.size() < 300)
          trouble += "frame " + std::to_string(frame) + ": " + what + "; ";
      };
      for (;; ++frame) {
        card one(prepared(marked));
        slot in;
        in.put(one);
        test_drive on(in, {.ours = ours});
        if (open)
          REQUIRE(run(in, on.open()).ok());
        bool refused = false;
        const auto got = run(in, refused_at(on, each, frame, count, refused));
        if (!refused) {
          check(got.ok(), "it failed without a refusal");
          break;
        }
        // A drive that a call opened may have done its work before the refusal.
        check(got.ok() || (got.kind == thrown::out_of_space), "another failure");
        const std::string_view name = each.name;
        // close()'s own frame is the first: without it, it did nothing.
        const bool stays = open && (name != "close" || frame == 1);
        check(on.is_open() == stays || (name == "open" && got.ok()), "open or closed");
        if (!leave)
          check(run(in, on.append(ours, "three\n")).ok(), "the next call fails");
        check(run(in, on.close()).ok(), "it cannot be closed");
        const std::string log = loaded(one, ours), kept = loaded(one, settings);
        const std::string end = leave ? "" : "three\n";
        check(log == "one\n" + end || log == "one\ntwo\n" + end, "the lines");
        check(kept == "20 degrees\n" || kept == "21 degrees\n", "the settings");
        bare_volume v(one);
        // A drive that the refusal closed leaves the volume marked, for the next one to repair.
        if (stays || !leave)
          check(v.mount(true) && v.faults() == 0, "the volume");
      }
      CHECK_EQ(std::string(each.name) + ": " + trouble, std::string(each.name) + ": ");
      CHECK(frame > 1); // the call's own frame at least
    }
}

} // namespace

TEST_CASE("all later frames refused on a card with a write that was broken off cost no file") {
  refuse_each_frame({.marked = true}, {all_later, all_and_leave});
}

TEST_CASE("a refused frame on a card with a write that was broken off, which the call repairs") {
  refuse_each_frame({.marked = true}, {one_frame});
}

TEST_CASE("all later frames refused on a closed drive cost no file, and the next call works") {
  refuse_each_frame({}, {all_later, all_and_leave});
}

TEST_CASE("nor do all later ones on a drive that is held open, which stays so") {
  refuse_each_frame({.open = true}, {all_later, all_and_leave});
}

// Another's card, which was pulled out of a camera, opened to be read.
TEST_CASE("a refused frame does not make a drive write that was opened for reading") {
  for (const call& each : calls)
    for (std::size_t frame = 1;; ++frame) {
      card one(prepared(true));
      slot in;
      in.put(one);
      test_drive on(in, {.ours = "/another.txt"});
      REQUIRE(run(in, on.open({.read_only = true})).ok());
      bool refused = false;
      (void)run(in, refused_at(on, each, frame, refuse_nth::every_later, refused));
      if (!refused)
        break;
      CHECK(run(in, load(on)).ok());
      CHECK(run(in, on.close()).ok());
      CHECK_EQ(in.changes(), 0u);
    }
}

TEST_CASE("a refused frame of a call on a closed drive costs no file, and the next call works") {
  refuse_each_frame({}, {one_frame});
}

TEST_CASE("a refused frame of a call that erases leaves the card as it was, or for the next one") {
  const call erases[] = {
      {"erase_and_format", [](test_drive& on) { return on.erase_and_format(); }},
      {"erase_partition",
       [](test_drive& on) -> task<void> {
         auto asking = on.partition_to_erase();
         const auto there = co_await std::move(asking);
         auto erasing = on.erase_partition(there);
         co_await std::move(erasing);
       }},
      {"erase_whole_disk", [](test_drive& on) { return on.erase_whole_disk(); }},
  };
  // Our volume in the only partition, and somebody's bytes on both sides of it.
  constexpr std::size_t first = 64 * 512;
  std::vector<std::byte> start((64 + 4096 + 16) * 512, std::byte{0x5a});
  const std::array<partition::mbr_entry, 1> entry{{{.type = 0x07, .first = 64, .count = 4096}}};
  REQUIRE(partition::build_mbr(std::span(start).first(512), entry, 7));
  std::ranges::copy(prepared(false), start.begin() + first);
  for (const call& each : erases) {
    const bool takes_all = std::string_view(each.name) == "erase_whole_disk";
    std::size_t frame = 1, unchanged = 0;
    for (;; ++frame) {
      card one(start);
      slot in;
      in.put(one);
      test_drive on(in, {.ours = ours});
      bool refused = false;
      const auto got = run(in, refused_at(on, each, frame, 1, refused));
      if (!refused) {
        CHECK(got.ok());
        break;
      }
      CHECK((got.ok() || got.kind == thrown::out_of_space));
      CHECK(!on.is_open());
      const auto now = one.bytes();
      unchanged += now == start;
      if (!takes_all) {
        CHECK(std::equal(now.begin(), now.begin() + first, start.begin()));
        CHECK(std::equal(now.end() - 16 * 512, now.end(), start.end() - 16 * 512));
      }
      CHECK(run(in, each.work(on)).ok());
      CHECK_EQ(loaded(one, ours), "");
    }
    CHECK(unchanged > 5);
    CHECK(frame > unchanged + 5);
  }
}

TEST_CASE("a single refused frame leaves a drive open that is held open, and it goes on") {
  refuse_each_frame({.open = true}, {one_frame});
}
