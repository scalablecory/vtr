// A database when the pool refuses a block: each one that an opening, a statement and a
// transaction ask for, in turn.
#include "world.hpp"

#include <array>
#include <cstddef>
#include <map>
#include <optional>
#include <utility>
#include <vector>
#include <vtr/allocators/testing/refuse_nth.hpp>
#include <vtr/arena/arena.hpp>
#include <vtr/postgres/batch.hpp>

namespace {

using namespace world;

constexpr char put_thing[] = "insert into things (id) values ($1)";

// How often things were kept; and what the caller was told.
struct seen {
  int alone = 0, together = 0;                             // kept by the server
  std::map<std::uint32_t, std::vector<std::int64_t>> open; // in a transaction, by connection
  int halves = 0; // commits of a transaction that had not both of its things
  bool alone_ok = false, together_ok = false;
  bool alone_unsure = false, together_unsure = false;
};
seen* now = nullptr;

bool unsure(const failure& thrown) {
  return thrown.is(error::maybe_done) || thrown.is(error::kept_unread);
}

// The part under refusal: opens a connection, writes once alone and twice in a transaction.
task<void> work(place& here) {
  try {
    (void)co_await here.shop.execute(put_thing, std::int64_t{1});
    now->alone_ok = true;
  } catch (const failure& thrown) {
    now->alone_unsure = unsure(thrown);
  }
  try {
    auto buy = co_await here.shop.begin();
    (void)co_await buy.execute(put_thing, std::int64_t{2});
    co_await vtr::when_all(buy.execute(put_thing, std::int64_t{3}), buy.commit());
    now->together_ok = true;
  } catch (const failure& thrown) {
    now->together_unsure = unsure(thrown);
  }
  // A program that goes on to its commit whatever its statements said.
  try {
    auto buy = co_await here.shop.begin();
    for (const std::int64_t id : {4, 5}) {
      try {
        (void)co_await buy.execute(put_thing, id);
      } catch (const failure&) { // it does not look
      }
    }
    co_await buy.commit();
  } catch (const failure&) { // the server says whether that was right
  }
}

} // namespace

TEST_CASE("postgres: every refused block is a failure that tells the truth, and it goes on") {
  std::size_t refusals = 0;
  for (std::size_t nth = 1;; ++nth) {
    REQUIRE(nth < 2000);
    seen what;
    now = &what;
    static std::size_t turn;
    static bool refused;
    turn = nth;
    made_up_database knows;
    knows.on(put_thing, {}, [](const given_values& values) {
      reply made = reply::done("INSERT 0 1");
      made.does = [id = values.whole(0), on = values.connection](char status) {
        if (status == 'I')
          ++now->alone;
        else
          now->open[on].push_back(id);
      };
      return made;
    });
    knows.on("commit", {}, [](const given_values& values) {
      reply made;
      made.does = [on = values.connection](char status) {
        const auto ids = std::exchange(now->open[on], {});
        if (status != 'T')
          return;
        if (ids.size() != 2)
          ++now->halves;
        if (ids.at(0) <= 3)
          now->together += static_cast<int>(ids.size());
      };
      return made;
    });
    knows.on("rollback", {}, [](const given_values& values) {
      reply made;
      made.does = [on = values.connection](char) { now->open.erase(on); };
      return made;
    });
    run(
        [](place& here) -> task<void> {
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
          CHECK_EQ(here.shop.stats().lent, 0u);
          const auto count = co_await here.shop.one<std::int64_t>(count_products);
          CHECK_EQ(*count, 3);
        },
        {}, knows);
    CHECK(what.alone <= 1 && what.together <= 2);
    CHECK_EQ(what.halves, 0);
    if (!what.alone_unsure)
      CHECK_EQ(what.alone, what.alone_ok ? 1 : 0);
    if (!what.together_unsure)
      CHECK_EQ(what.together, what.together_ok ? 2 : 0);
    if (!refused) {
      CHECK(what.alone_ok && what.together_ok);
      break;
    }
    ++refusals;
  }
  CHECK(refusals > 20);
}

TEST_CASE("postgres: a block that is refused under a batch is the failure of its statements") {
  static constexpr std::size_t many = 300;
  std::size_t alone = 0, all_of_them = 0;
  for (std::size_t nth = 1;; ++nth) {
    REQUIRE(nth < 2000);
    static std::size_t turn, failed;
    static bool refused;
    turn = nth;
    failed = 0;
    run(
        [](place& here) -> task<void> {
          (void)co_await here.shop.one<std::int64_t>(count_products); // so a connection is there
          alloc::page_supply pages;
          alloc::arena mine(pages);
          postgres::batch asks(here.shop, mine);
          // So many that the buffer grows in the middle of them.
          std::array<postgres::answer<std::uint64_t>, many> all;
          for (auto& each : all)
            each = asks.execute(take_one, std::int64_t{1});
          const std::size_t before = times(here, take_one);
          bool threw = false;
          {
            refused_frames::refuse_nth refusal(turn);
            try {
              co_await asks.run();
            } catch (const failure&) {
              threw = true;
            }
            refused = refusal.refused();
          }
          std::size_t unsure = 0; // the connection broke for want of a block
          for (const auto& each : all) {
            try {
              (void)each.get();
            } catch (const failure& thrown) {
              const bool maybe = thrown.is(error::maybe_done);
              ++(maybe ? unsure : failed);
              CHECK(maybe || thrown.is(error::no_memory));
            }
          }
          CHECK_EQ(threw, failed + unsure != 0);
          // What failed was not done, and what did not was.
          const std::size_t done = times(here, take_one) - before;
          CHECK(done <= many - failed && done + unsure >= many - failed);
          // The place that it had is there for others.
          const auto count = co_await here.shop.one<std::int64_t>(count_products);
          CHECK_EQ(*count, 3);
        },
        {.connections = 1});
    if (!refused)
      break;
    alone += static_cast<std::size_t>(failed == 1);
    all_of_them += static_cast<std::size_t>(failed == many);
  }
  CHECK(alone > many); // each one's request, and a buffer
  CHECK(all_of_them >= 1);
}

TEST_CASE("postgres: a block that is refused while a batch waits takes no place from others") {
  std::size_t refusals = 0;
  for (std::size_t nth = 1;; ++nth) {
    REQUIRE(nth < 200);
    static std::size_t turn;
    static bool refused;
    turn = nth;
    run(
        [](place& here) -> task<void> {
          auto buy = co_await here.shop.begin(); // the only connection
          (void)co_await buy.execute(take_one, std::int64_t{1});
          alloc::page_supply pages;
          alloc::arena mine(pages);
          postgres::batch asks(here.shop, mine);
          std::array<postgres::answer<std::uint64_t>, 3> all;
          for (auto& each : all)
            each = asks.execute(take_one, std::int64_t{1});
          const std::size_t before = times(here, take_one);
          bool asked = false, threw = false;
          const auto asks_it = [](postgres::batch& it, bool& begun, bool& out) -> task<void> {
            begun = true;
            try {
              co_await it.run();
            } catch (const failure&) {
              out = true;
            }
          };
          const auto commits = [](place& at, postgres::transaction& it) -> task<void> {
            (void)co_await at.wait(1_s);
            co_await it.commit();
          };
          {
            std::optional<refused_frames::refuse_nth> refusal;
            co_await exec::with_scope([&](exec::open_scope& scope) {
              scope.start(commits(here, buy));
              refusal.emplace(turn);
              try {
                scope.start(asks_it(asks, asked, threw)); // until it waits
              } catch (const failure&) {                  // the test's own frame
              }
              refused = refusal->refused();
              refusal.reset();
            });
          }
          if (!asked)
            co_await asks_it(asks, asked, threw);
          std::size_t failed = 0;
          for (const auto& each : all) {
            try {
              (void)each.get();
            } catch (const failure& thrown) {
              ++failed;
              CHECK(thrown.is(error::no_memory));
            }
          }
          CHECK_EQ(threw, failed == 3);
          CHECK_EQ(times(here, take_one) - before, 3 - failed);
          const auto count = co_await here.shop.one<std::int64_t>(count_products);
          CHECK_EQ(*count, 3);
        },
        {.connections = 1});
    if (!refused)
      break;
    ++refusals;
  }
  CHECK(refusals >= 3);
}
