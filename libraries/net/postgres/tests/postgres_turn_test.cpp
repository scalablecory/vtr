// Who is served next when more want a connection than there are places: whoever came first,
// single statements and transactions alike, whoever leaves the line meanwhile (detail/pool.hpp).
#include "world.hpp"

#include <algorithm>
#include <cstddef>
#include <optional>
#include <string>
#include <vector>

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
            auto ends = mine.commit(); // which gives the connection back, and wakes the other one
            out.request_cancel();
            co_await std::move(ends);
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
