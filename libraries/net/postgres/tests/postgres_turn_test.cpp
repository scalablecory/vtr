// Who is served next when more want a connection than there are places: whoever came first,
// single statements and transactions alike, whoever leaves the line meanwhile (detail/pool.hpp).
#include "world.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>
#include <vtr/sim/search.hpp>
#include <vtr/sim/trial.hpp>

namespace {

using namespace world;

// What a connection takes from many at once (pool::most_on_one).
constexpr std::size_t places_on_one = 64;

std::size_t still_wait(const std::vector<outcome>& all) {
  return static_cast<std::size_t>(std::ranges::count(all, false, &outcome::over));
}

// A transaction that has a connection, until commit().
task<postgres::transaction> open_one(place& here) {
  auto buy = co_await here.shop.begin();
  (void)co_await buy.execute(take_one, std::int64_t{1});
  co_return buy;
}

// Statements of a second each, all at once.
void start_slow(place& here, exec::open_scope& scope, std::vector<outcome>& all) {
  for (outcome& each : all)
    scope.start(note(each, here.shop.one<product>(slow_read, std::int64_t{1})));
}

// Asks after `time`, and writes its letter down when it is answered.
task<void> read_later(place& here, time::duration time, std::string& log, char letter) {
  (void)co_await here.wait(time);
  (void)co_await here.shop.one<std::int64_t>(count_products);
  log += letter;
}
task<void> buy_later(place& here, time::duration time, std::string& log, char letter) {
  (void)co_await here.wait(time);
  auto buy = co_await here.shop.begin();
  (void)co_await buy.execute(take_one, std::int64_t{1});
  log += letter;
  co_await buy.commit();
}
// By how many younger calls one was passed at most.
struct passes {
  std::size_t most = 0;
  void note(std::vector<std::size_t>& served, std::size_t mine) {
    most = std::max(most, static_cast<std::size_t>(std::ranges::count_if(
                              served, [mine](std::size_t each) { return each > mine; })));
    served.push_back(mine);
  }
};
task<void> commit_later(place& here, time::duration time, postgres::transaction& buy) {
  (void)co_await here.wait(time);
  co_await buy.commit();
}

} // namespace

TEST_CASE("postgres: a connection that comes free goes to who waits, not to who comes next") {
  run(
      [](place& here) -> task<void> {
        auto buy = co_await open_one(here);
        std::vector<outcome> early(100);
        std::size_t passed = 0;
        const auto begin = here.net.loop().now();
        const auto comes_late = [](place& at, const std::vector<outcome>& before,
                                   std::size_t& out) -> task<void> {
          (void)co_await at.wait(3_s);
          (void)co_await at.shop.one<product>(slow_read, std::int64_t{1});
          out = still_wait(before);
        };
        co_await exec::with_scope([&](exec::open_scope& scope) {
          start_slow(here, scope, early);
          scope.start(commit_later(here, 2_s, buy));
          scope.start(comes_late(here, early, passed));
        });
        CHECK_EQ(still_wait(early), 0u);
        // Those that stood on the other connection already cannot be taken off it.
        CHECK(passed < places_on_one / 2);
        // The free connection does its part of the work.
        CHECK(here.net.loop().now() - begin < 66_s);
      },
      {.connections = 2, .within = 10_min});
}

TEST_CASE("postgres: whoever comes while a place is free and others wait goes behind them") {
  run(
      [](place& here) -> task<void> {
        std::vector<outcome> early(100); // 64 on the connection, and each second one goes
        std::size_t passed_by_one = 0, passed_by_all = 0;
        const auto asks = [](place& at, const std::vector<outcome>& before,
                             std::size_t& out) -> task<void> {
          (void)co_await at.wait(1500_ms);
          (void)co_await at.shop.one<std::int64_t>(count_products);
          out = still_wait(before);
        };
        const auto buys = [](place& at, const std::vector<outcome>& before,
                             std::size_t& out) -> task<void> {
          (void)co_await at.wait(2500_ms); // the next place is free by then
          auto buy = co_await at.shop.begin();
          out = still_wait(before);
          co_await buy.commit();
        };
        co_await exec::with_scope([&](exec::open_scope& scope) {
          start_slow(here, scope, early);
          scope.start(asks(here, early, passed_by_one));
          scope.start(buys(here, early, passed_by_all));
        });
        CHECK_EQ(passed_by_one, 0u);
        // It has the connection behind those that are on it.
        CHECK(passed_by_all <= places_on_one);
      },
      {.connections = 1, .within = 10_min});
}

TEST_CASE("postgres: a transaction has its connection as soon as those before it are sent") {
  run(
      [](place& here) -> task<void> {
        auto first = co_await open_one(here);
        auto second = co_await open_one(here);
        std::vector<outcome> slow(places_on_one), early(3); // on the third; in the line
        std::optional<time::instant> lent;
        const auto begin = here.net.loop().now();
        const auto buys = [](place& at, std::optional<time::instant>& out) -> task<void> {
          (void)co_await at.wait(200_ms);
          auto buy = co_await at.shop.begin();
          out = at.net.loop().now();
          co_await buy.commit();
        };
        co_await exec::with_scope([&](exec::open_scope& scope) {
          start_slow(here, scope, slow);
          start_slow(here, scope, early);
          scope.start(buys(here, lent));
          scope.start(commit_later(here, 500_ms, first));
          scope.start(commit_later(here, 100_s, second));
        });
        REQUIRE(lent);
        CHECK(*lent - begin >= 500_ms);
        CHECK(*lent - begin < 510_ms); // the first of the three is answered a second later
      },
      {.connections = 3, .within = 10_min});
}

TEST_CASE("postgres: transactions and single statements are served by the turn they came in") {
  run(
      [](place& here) -> task<void> {
        auto first = co_await open_one(here);
        auto second = co_await open_one(here);
        std::vector<outcome> slow(places_on_one); // on the third
        std::string log;
        co_await exec::with_scope([&](exec::open_scope& scope) {
          start_slow(here, scope, slow);
          for (int i = 0; i < 5; ++i)
            scope.start(read_later(here, 100_ms, log, 's'));
          scope.start(buy_later(here, 200_ms, log, 'T'));
          for (int i = 0; i < 5; ++i)
            scope.start(read_later(here, 300_ms, log, 'n'));
          scope.start(commit_later(here, 500_ms, first));
          scope.start(commit_later(here, 100_s, second));
        });
        CHECK_EQ(log, "sssssTnnnnn");
      },
      {.connections = 3, .within = 10_min});
}

TEST_CASE(
    "postgres: a stream of statements does not keep a transaction waiting, nor the other way") {
  run(
      [](place& here) -> task<void> {
        passes reads, buys;
        std::vector<std::size_t> served, bought; // the numbers of the calls, as they were served
        const auto begin = here.net.loop().now();
        std::size_t asked = 0;
        const auto reader = [](place& at, std::size_t& next, std::vector<std::size_t>& done,
                               passes& out) -> task<void> {
          for (int i = 0; i < 10; ++i) {
            const std::size_t mine = next++;
            (void)co_await at.shop.one<std::int64_t>(count_products);
            out.note(done, mine);
          }
        };
        const auto buyer = [](place& at, std::size_t& next, std::vector<std::size_t>& done,
                              passes& out) -> task<void> {
          for (int i = 0; i < 10; ++i) {
            const std::size_t mine = next++;
            auto buy = co_await at.shop.begin();
            out.note(done, mine);
            (void)co_await buy.execute(take_one, std::int64_t{1});
            co_await buy.commit();
          }
        };
        co_await exec::with_scope([&](exec::open_scope& scope) {
          for (int i = 0; i < 1000; ++i)
            scope.start(i % 20 == 0 ? buyer(here, asked, bought, buys)
                                    : reader(here, asked, served, reads));
        });
        CHECK_EQ(served.size(), 9500u);
        CHECK_EQ(bought.size(), 500u);
        // By those alone that came while its connection had others in front of it.
        CHECK(reads.most <= 4 * places_on_one);
        // Single statements pass a transaction only where no connection can be lent to it, so
        // for each it waits for those in front of it, and they need 170 turns of three.
        CHECK_EQ(buys.most, 0u);
        // Who waits for a transaction's turn holds up nobody else.
        CHECK(here.net.loop().now() - begin < 40_ms);
      },
      {.connections = 4, .within = 10_min});
}

TEST_CASE("postgres: a statement that has to be sent once more goes before those that came later") {
  run(
      [](place& here) -> task<void> {
        (void)co_await here.shop.one<std::int64_t>(count_products); // the server knows it now
        here.server.forget_statements();
        std::vector<std::size_t> served;
        const auto asks = [](place& at, std::vector<std::size_t>& out,
                             std::size_t mine) -> task<void> {
          (void)co_await at.shop.one<std::int64_t>(count_products);
          out.push_back(mine);
        };
        co_await exec::with_scope([&](exec::open_scope& scope) {
          for (std::size_t each = 0; each != 10 * places_on_one; ++each)
            scope.start(asks(here, served, each));
        });
        REQUIRE(served.size() == 10 * places_on_one);
        const auto last_of_the_first = std::ranges::find_last_if(
            served, [](std::size_t each) { return each < places_on_one; });
        const std::size_t before =
            static_cast<std::size_t>(last_of_the_first.begin() - served.begin());
        CHECK(before >= places_on_one); // some did have to be sent again
        CHECK(before < 4 * places_on_one);
      },
      {.connections = 1});
}

TEST_CASE("postgres: when the first in the line leaves, the next one gets its turn at once") {
  run(
      [](place& here) -> task<void> {
        std::vector<outcome> slow(2 * places_on_one);
        io::cancel_source stop;
        bool gave = true;
        std::optional<time::instant> lent;
        const auto begin = here.net.loop().now();
        const auto reads = [](place& at, bool& out, io::cancel_token token) -> task<void> {
          (void)co_await at.wait(100_ms);
          co_await note_stopped(out, at.shop.one<std::int64_t>(count_products, token));
        };
        const auto buys = [](place& at, std::optional<time::instant>& out) -> task<void> {
          (void)co_await at.wait(200_ms);
          auto buy = co_await at.shop.begin();
          out = at.net.loop().now();
          co_await buy.commit();
        };
        co_await exec::with_scope([&](exec::open_scope& scope) {
          start_slow(here, scope, slow);
          scope.start(reads(here, gave, stop.token()));
          scope.start(buys(here, lent));
          scope.start(stop_after(here, 300_ms, stop));
        });
        CHECK(!gave);
        REQUIRE(lent);
        CHECK(*lent - begin >= 300_ms);
        CHECK(*lent - begin < 310_ms);
      },
      {.connections = 2, .within = 10_min});
}

TEST_CASE("postgres: when the first in the line is destroyed, the next one gets its turn at once") {
  run(
      [](place& here) -> task<void> {
        std::vector<outcome> slow(2 * places_on_one);
        std::optional<time::instant> lent;
        const auto begin = here.net.loop().now();
        const auto reads = [](place& at) -> task<void> {
          (void)co_await at.shop.one<std::int64_t>(count_products);
        };
        const auto buys = [](place& at, std::optional<time::instant>& out) -> task<void> {
          (void)co_await at.wait(200_ms);
          auto buy = co_await at.shop.begin();
          out = at.net.loop().now();
          co_await buy.commit();
        };
        const auto goes = [](place& at, const auto& read) -> task<void> {
          (void)co_await at.wait(100_ms);
          held first = hold(read(at));
          (void)co_await at.wait(200_ms);
          first.destroy();
        };
        co_await exec::with_scope([&](exec::open_scope& scope) {
          start_slow(here, scope, slow);
          scope.start(goes(here, reads));
          scope.start(buys(here, lent));
        });
        REQUIRE(lent);
        CHECK(*lent - begin >= 300_ms);
        CHECK(*lent - begin < 310_ms);
      },
      {.connections = 2, .within = 10_min});
}

TEST_CASE("postgres: whose time is over leaves the line, and the next one is served") {
  run(
      [](place& here) -> task<void> {
        auto buy = co_await open_one(here); // the only connection
        outcome first, next;
        const auto asks = [](place& at, time::duration time, outcome& out) -> task<void> {
          (void)co_await at.wait(time);
          co_await note(out, at.shop.one<std::int64_t>(count_products));
        };
        co_await vtr::when_all(asks(here, 0_s, first), asks(here, 1_s, next),
                               commit_later(here, 2500_ms, buy));
        CHECK(first.failure == error::all_in_transactions);
        CHECK(next.over && !next.failure);
        CHECK_EQ(here.shop.stats().waited, 3u); // with the one for which the connection was opened
      },
      {.connections = 1, .within = 2_s});
}

TEST_CASE("postgres: who is stopped in the moment of its turn leaves no place taken") {
  run(
      [](place& here) -> task<void> {
        std::size_t stopped = 0;
        for (std::size_t round = 0; round <= 2 * places_on_one; ++round) {
          auto buy = co_await open_one(here);
          io::cancel_source stop;
          bool gave = true;
          const auto frees = [](place& at, postgres::transaction& mine,
                                io::cancel_source& out) -> task<void> {
            (void)co_await at.wait(10_ms);
            const auto stops = [](io::cancel_source& it) -> task<void> {
              it.request_cancel();
              co_return;
            };
            // The commit gives the connection back and wakes the other one, which has not run yet.
            co_await vtr::when_all(mine.commit(), stops(out));
          };
          co_await vtr::when_all(
              note_stopped(gave, here.shop.one<std::int64_t>(count_products, stop.token())),
              frees(here, buy, stop));
          stopped += gave ? 0 : 1;
        }
        CHECK_EQ(stopped, 2 * places_on_one + 1);
        CHECK(co_await error_of(here.shop.one<std::int64_t>(count_products)) == std::nullopt);
        CHECK_EQ(here.shop.stats().lent, 0u);
      },
      {.connections = 1, .within = 5_s});
}

TEST_CASE("postgres: when a connection ends, those that wait go on with the next one") {
  run(
      [](place& here) -> task<void> {
        outcome cut;
        std::vector<outcome> all(200);
        co_await exec::with_scope([&](exec::open_scope& scope) {
          scope.start(note(cut, here.shop.one<product>(cut_read, std::int64_t{1})));
          for (outcome& each : all)
            scope.start(note(each, here.shop.one<std::int64_t>(count_products)));
        });
        CHECK(cut.failure.has_value());
        CHECK_EQ(still_wait(all), 0u);
        const auto lost =
            std::ranges::count_if(all, [](const outcome& one) { return one.failure.has_value(); });
        CHECK(static_cast<std::size_t>(lost) < places_on_one); // those that had been sent
        CHECK_EQ(here.server.connections, 2u);
      },
      {.connections = 1});
}

TEST_CASE("postgres: callers in the line that are destroyed one after the other leave a pool") {
  for (const std::uint32_t connections : {1u, 2u}) // full, and with room for one more
    run(
        [](place& here) -> task<void> {
          {
            auto buy = co_await open_one(here);
            std::vector<held> callers;
            const auto asks = [](place& at) -> task<void> {
              (void)co_await at.shop.one<product>(slow_read, std::int64_t{1});
            };
            const auto buys = [](place& at) -> task<void> { (void)co_await open_one(at); };
            callers.push_back(hold(asks(here)));
            callers.push_back(hold(buys(here)));
            callers.push_back(hold(asks(here)));
            callers.push_back(hold(buys(here)));
            for (held& each : callers) // each wakes the next one, which goes before it runs
              each.destroy();
            co_await buy.commit();
          }
          CHECK_EQ(here.shop.stats().lent, 0u);
          CHECK(co_await error_of(here.shop.one<std::int64_t>(count_products)) == std::nullopt);
        },
        {.connections = connections});
}

// --- any order of events ------------------------------------------------------------------------

namespace {

sim::trial* luck = nullptr; // of the run that is going on
std::uint32_t may_have = 0; // connections, in this run
int crowded = 0;            // runs in which more were there at once than have places

struct caller {
  outcome is;
  io::cancel_source stop;
  std::optional<time::instant> stops, destroyed; // when, if at all
  std::optional<held> frame;                     // goes first
};
task<void> call(place& here, caller& me, std::uint64_t kind) {
  if (kind == 0) {
    const auto buys = [](place& at, io::cancel_token stop) -> task<void> {
      auto buy = co_await at.shop.begin(stop);
      if (!buy)
        co_return;
      (void)co_await buy->execute(take_one, std::int64_t{1});
      (void)co_await at.wait(10_ms);
      co_await buy->commit();
    };
    co_await note(me.is, buys(here, me.stop.token()));
  } else if (kind < 7) {
    co_await note(me.is, here.shop.one<product>(slow_read, std::int64_t{1}, me.stop.token()));
  } else {
    co_await note(me.is, here.shop.one<std::int64_t>(count_products, me.stop.token()));
  }
}

task<void> crowd(place& here) {
  auto& dice = luck->dice();
  // On a coarse grid, so that several things happen in one turn of the loop.
  const auto soon = [&] {
    return here.net.loop().now() +
           time::milliseconds(static_cast<std::int64_t>(dice.below(12)) * 10);
  };
  std::vector<std::unique_ptr<caller>> all;
  std::size_t most = 0;
  for (int step = 0; step < 60; ++step) {
    for (std::uint64_t more = step < 30 ? dice.below(30) : 0; more != 0; --more) {
      caller& one = *all.emplace_back(std::make_unique<caller>());
      if (dice.below(5) == 0)
        one.stops = soon();
      if (dice.below(5) == 0)
        one.destroyed = soon();
      const std::uint64_t kind = dice.below(20);
      one.frame.emplace(hold(call(here, one, kind)));
    }
    if (dice.below(20) == 0)
      here.server.hang_up();
    if (dice.below(20) == 0)
      here.server.places = 1 + dice.below(4);
    for (auto& each : all) {
      if (each->stops && *each->stops <= here.net.loop().now())
        each->stop.request_cancel();
      if (each->destroyed && *each->destroyed <= here.net.loop().now())
        each->frame->destroy();
    }
    most = std::max(most, static_cast<std::size_t>(std::ranges::count_if(
                              all, [](const auto& each) { return !each->frame->done(); })));
    (void)co_await here.wait(10_ms);
  }
  (void)co_await here.wait(20_min); // half of what a call may take
  for (const auto& each : all) {
    luck->must(each->frame->done(), "nobody waits for ever");
    luck->must(each->is.failure != error::timed_out &&
                   each->is.failure != error::all_in_transactions,
               "nobody waits as long as a call may take");
  }
  luck->must(here.shop.stats().lent == 0, "nothing is lent any more");
  luck->must(!co_await error_of(here.shop.one<std::int64_t>(count_products)), "a last call works");
  if (most > may_have * places_on_one)
    ++crowded;
}

} // namespace

TEST_CASE("postgres: whatever happens to callers and connections, nobody waits for ever") {
  crowded = 0;
  CHECK(sim::search(100, [](sim::trial& trial) {
    luck = &trial;
    may_have = 1 + static_cast<std::uint32_t>(trial.dice().below(4));
    run(crowd, {.connections = may_have, .within = 40_min});
    luck = nullptr;
  }));
  CHECK(crowded >= 30);
}
