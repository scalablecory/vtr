// A cache when the pool refuses a block: each one that a connection and its calls ask for, in turn;
// and how many a large value takes.
#include "world.hpp"

#include <cstddef>
#include <optional>
#include <string>
#include <utility>
#include <vtr/allocators/testing/refuse_nth.hpp>
#include <vtr/core/failure.hpp>

namespace {

using namespace world;

struct seen {
  bool kept = false, found = false, wrong = false;
};
seen* now = nullptr;

// The part under refusal. A frame of a call's own is refused as an exception: the program's own
// want of memory is no trouble of the server's.
task<void> work(place& here) {
  static const std::string value(20'000, 'v'); // more than one block
  try {
    now->kept = co_await puts(here.kept, "a", value, 1_min);
  } catch (const out_of_space&) {
  }
  try {
    const auto got = co_await here.kept.get("a");
    now->found = static_cast<bool>(got);
    now->wrong = got && got.text() != value;
  } catch (const out_of_space&) {
  }
}

} // namespace

TEST_CASE("memcached: every refused block is a miss or a refused frame, and it goes on") {
  std::size_t refusals = 0;
  for (std::size_t nth = 1;; ++nth) {
    REQUIRE(nth < 2000);
    seen what;
    now = &what;
    static std::size_t turn;
    static bool refused;
    turn = nth;
    run([](place& here) -> task<void> {
      {
        refused_frames::refuse_nth refusal(turn);
        std::optional<task<void>> all;
        try {
          all.emplace(work(here));
        } catch (const out_of_space&) { // the test's own
        }
        if (all)
          co_await std::move(*all);
        refused = refusal.refused();
      }
      (void)co_await here.wait(1_min);
      (void)co_await here.kept.get("wake");
      (void)co_await here.wait(1_s);
      CHECK(co_await puts(here.kept, "b", "last", 1_min));
      CHECK_EQ(co_await text_of(here.kept, "b"), "last");
      CHECK(here.server.open() <= 1);
    });
    CHECK(!what.wrong);
    if (!refused) {
      CHECK(what.kept && what.found);
      break;
    }
    ++refusals;
  }
  CHECK(refusals > 10);
}

TEST_CASE("memcached: a large value has one block of its size, and is read in few pieces") {
  run([](place& here) -> task<void> {
    here.server.entries["a"] = {.value = std::string(1024 * 1024, 'v')};
    CHECK(!co_await here.kept.get("warm"));
    // The frames of some reads, and a few blocks. A buffer that grew by a piece each time would
    // take 256 of them, and as many reads.
    refused_frames::refuse_nth refusal(256);
    const auto got = co_await here.kept.get("a");
    CHECK(got);
    CHECK(!refusal.refused());
  });
}
