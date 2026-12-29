// A cache when the pool refuses a block: each one that a connection and its calls ask for, in turn.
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
    now->kept = co_await puts(here.kept, {.key = "a", .value = value, .keep_for = 1_min});
  } catch (const out_of_space&) {
  }
  try {
    const auto got = co_await here.kept.get("a");
    now->found = got.has_value();
    now->wrong = got && got->text() != value;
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
      CHECK(co_await puts(here.kept, {.key = "b", .value = "last", .keep_for = 1_min}));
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
