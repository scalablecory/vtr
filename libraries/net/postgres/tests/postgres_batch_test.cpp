// Many statements in one piece (batch.hpp): how often their caller waits, who stands behind them,
// and what each says when something goes wrong with one or with all of them.
#include "world.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>
#include <vtr/arena/arena.hpp>
#include <vtr/postgres/batch.hpp>
#include <vtr/testing/panics.hpp>

namespace {

using namespace world;
using postgres::answer;
using postgres::batch;

// To the server on this machine and back.
constexpr time::duration there_and_back = 100_us;

using found_product = answer<std::optional<product>>;

// The error of an answer; nothing when it is good.
template <class T>
std::optional<error> error_in(const answer<T>& one) {
  try {
    (void)one.get();
  } catch (const failure& thrown) {
    for (int code = 0; code <= static_cast<int>(error::kept_unread); ++code)
      if (thrown.is(static_cast<error>(code)))
        return static_cast<error>(code);
    throw;
  }
  return std::nullopt;
}

struct arena_of_a_test {
  alloc::page_supply pages;
  alloc::arena arena{pages};
};

// What came of one batch.
struct many {
  std::optional<error> failure;
  time::duration took{};
  std::size_t good = 0; // answers with the right product
};
// Asks for the products 1 to `count` at once.
task<void> ask_many(place& here, std::size_t count, many& out) {
  arena_of_a_test mine;
  batch asks(here.shop, mine.arena);
  std::vector<found_product> found(count);
  for (std::size_t i = 0; i != count; ++i)
    found[i] = asks.one<product>(find_product, static_cast<std::int64_t>(i + 1));
  const auto begin = here.net.loop().now();
  out.failure = co_await error_of(asks.run());
  out.took = here.net.loop().now() - begin;
  for (std::size_t i = 0; i != count; ++i)
    if (!error_in(found[i]) && found[i].get() &&
        found[i].get()->name == "lamp " + std::to_string(i + 1))
      ++out.good;
}

// A batch that a test can leave in the middle: `count` statements of a second each, all of them
// reads or all of them writes.
struct slow_batch {
  arena_of_a_test mine;
  std::vector<found_product> reads;
  std::vector<answer<std::uint64_t>> writes;
  std::optional<batch> asks;
  std::optional<error> failure;
  bool over = false, gave = true;

  slow_batch(place& here, std::size_t count, bool writing) {
    asks.emplace(here.shop, mine.arena);
    for (std::size_t i = 0; i != count; ++i)
      if (writing)
        writes.push_back(asks->execute(slow_write, std::int64_t{1}));
      else
        reads.push_back(asks->one<product>(slow_read, std::int64_t{1}));
  }
  template <class T>
  static std::size_t count(const std::vector<answer<T>>& all, std::optional<error> what) {
    return static_cast<std::size_t>(
        std::ranges::count_if(all, [&](const auto& each) { return error_in(each) == what; }));
  }
};
task<void> run_it(slow_batch& it) {
  it.failure = co_await error_of(it.asks->run());
  it.over = true;
}
task<void> run_it(slow_batch& it, io::cancel_token stop) {
  it.gave = co_await it.asks->run(stop);
  it.over = true;
}

} // namespace

TEST_CASE("postgres: 500 statements of a batch take one way there and back, in one piece") {
  run([](place& here) -> task<void> {
    many cold, warm;
    co_await ask_many(here, 500, cold);
    CHECK_EQ(cold.good, 500u);
    const std::size_t writes = here.server.writes;
    co_await ask_many(here, 100, warm);
    CHECK_EQ(warm.good, 100u);
    CHECK_EQ(warm.took.ns, there_and_back.ns);
    CHECK_EQ(here.server.writes, writes + 1);
    CHECK_EQ(here.server.connections, 1u);
    CHECK_EQ(here.shop.stats().behind, 0u); // nobody else's are in front of them
  });
}

TEST_CASE("postgres: several batches at once each wait once, for a connection and its answers") {
  for (const std::uint32_t connections : {2u, 4u, 16u}) {
    static std::uint32_t there;
    there = connections;
    run(
        [](place& here) -> task<void> {
          for (int round = 0; round != 2; ++round) { // on a cold pool, and on a warm one
            std::vector<many> all(6);
            co_await exec::with_scope([&](exec::open_scope& scope) {
              for (many& each : all)
                scope.start(ask_many(here, 500, each));
            });
            std::ranges::sort(all, {}, &many::took);
            CHECK(std::ranges::all_of(all, [](const many& each) { return each.good == 500; }));
            if (round == 0)
              continue;
            // Those with a connection to themselves; the others wait for one of these first.
            CHECK_EQ(all[std::min<std::size_t>(there, 6) - 1].took.ns, there_and_back.ns);
            CHECK(all.back().took <=
                  there_and_back * static_cast<std::int64_t>((5 + there) / there));
          }
        },
        {.connections = connections});
  }
}

TEST_CASE("postgres: who comes behind a batch takes another connection, or goes in its turn") {
  for (const std::uint32_t connections : {2u, 1u})
    run(
        [](place& here) -> task<void> {
          slow_batch first(here, 100, false);
          outcome stranger;
          std::optional<time::instant> served;
          const auto begin = here.net.loop().now();
          const auto comes_late = [](place& at, outcome& out,
                                     std::optional<time::instant>& when) -> task<void> {
            (void)co_await at.wait(500_ms);
            co_await note(out, at.shop.one<std::int64_t>(count_products));
            when = at.net.loop().now();
          };
          co_await exec::with_scope([&](exec::open_scope& scope) {
            scope.start(run_it(first));
            scope.start(comes_late(here, stranger, served));
          });
          CHECK(!first.failure && !stranger.failure);
          REQUIRE(served);
          if (here.shop.stats().connections == 2)
            CHECK(*served - begin < 510_ms);
          else
            CHECK(*served - begin < 101_s);
        },
        {.connections = connections, .within = 10_min});
}

TEST_CASE("postgres: a batch goes behind those that waited before it, as one caller") {
  run(
      [](place& here) -> task<void> {
        std::vector<outcome> strangers(200); // 64 on the connection, the others wait
        outcome younger;                     // comes behind the batch
        std::size_t passed = 0;
        bool passed_by = false;
        const auto comes_late = [](place& at, const std::vector<outcome>& before,
                                   const outcome& behind, std::size_t& out_passed,
                                   bool& out_passed_by) -> task<void> {
          (void)co_await at.wait(500_ms);
          slow_batch mine(at, 500, false);
          co_await run_it(mine);
          CHECK(!mine.failure);
          out_passed = static_cast<std::size_t>(std::ranges::count(before, false, &outcome::over));
          out_passed_by = behind.over;
        };
        const auto comes_later = [](place& at, outcome& out) -> task<void> {
          (void)co_await at.wait(600_ms);
          co_await note(out, at.shop.one<std::int64_t>(count_products));
        };
        co_await exec::with_scope([&](exec::open_scope& scope) {
          for (outcome& each : strangers)
            scope.start(note(each, here.shop.one<product>(slow_read, std::int64_t{1})));
          scope.start(comes_late(here, strangers, younger, passed, passed_by));
          scope.start(comes_later(here, younger));
        });
        CHECK_EQ(passed, 0u);
        CHECK(!passed_by);
        CHECK(younger.over && !younger.failure);
        CHECK(here.shop.stats().behind <= 199u + 1u + 1u); // of the batch the first one alone
      },
      {.connections = 1, .within = 20_min});
}

TEST_CASE("postgres: a transaction behind a batch has its connection as soon as that is sent") {
  run(
      [](place& here) -> task<void> {
        std::vector<postgres::transaction> lent;
        for (int i = 0; i != 2; ++i) {
          lent.push_back(co_await here.shop.begin());
          (void)co_await lent.back().execute(take_one, std::int64_t{1});
        }
        slow_batch fills(here, 64, false), waits(here, 3, false);
        std::optional<time::instant> got;
        const auto commits = [](place& at, postgres::transaction& it,
                                time::duration after) -> task<void> {
          (void)co_await at.wait(after);
          co_await it.commit();
        };
        const auto buys = [](place& at, std::optional<time::instant>& out) -> task<void> {
          (void)co_await at.wait(200_ms);
          auto sale = co_await at.shop.begin();
          out = at.net.loop().now();
          co_await sale.commit();
        };
        const auto begin = here.net.loop().now();
        co_await exec::with_scope([&](exec::open_scope& scope) {
          scope.start(run_it(fills)); // the third connection, which is never lent
          scope.start(run_it(waits));
          scope.start(buys(here, got));
          scope.start(commits(here, lent[0], 500_ms));
          scope.start(commits(here, lent[1], 100_s));
        });
        REQUIRE(got);
        CHECK(*got - begin >= 500_ms);
        CHECK(*got - begin < 510_ms);
      },
      {.connections = 3, .within = 10_min});
}

TEST_CASE("postgres: a statement of a batch that is refused takes no other with it") {
  run([](place& here) -> task<void> {
    arena_of_a_test mine;
    batch asks(here.shop, mine.arena);
    const auto first = asks.one<std::int64_t>(add_order, std::int64_t{1});
    const auto refused = asks.execute(take_one, std::int64_t{-1});
    const auto wrong = asks.one<std::int64_t>(postgres::made_at_run_time("begin"));
    const auto missing = asks.one<std::int64_t>(add_order, std::int64_t{-1});
    const auto misfit = asks.one<std::int64_t>(all_products);
    const auto many_rows = asks.one<product>(all_products);
    const auto last = asks.all<product>(all_products);
    const auto changed = asks.execute(take_one, std::int64_t{1});
    // The first failure in their order, and not in that of the answers.
    CHECK(co_await error_of(asks.run()) == error::check_failed);
    CHECK_EQ(first.get().value(), 1001);
    CHECK(error_in(refused) == error::check_failed);
    CHECK(error_in(wrong) == error::wrong_statement);
    CHECK(error_in(missing) == error::missing_reference);
    CHECK(error_in(misfit) == error::unlike_struct);
    CHECK(error_in(many_rows) == error::too_many_rows);
    REQUIRE(last.get().size() == 3);
    CHECK_EQ(last.get()[2].name, "lamp 3");
    CHECK_EQ(changed.get(), 1u);
    CHECK_EQ(times(here, take_one), 2u);
  });
}

TEST_CASE("postgres: when the connection of a batch is lost, each answer says what is known") {
  run([](place& here) -> task<void> {
    (void)co_await here.shop.one<std::int64_t>(count_products);
    arena_of_a_test mine;
    batch asks(here.shop, mine.arena);
    const auto done = asks.execute(slow_write, std::int64_t{1});
    const auto cut = asks.execute(cut_write, std::int64_t{1});
    const auto read = asks.one<product>(find_product, std::int64_t{1});
    const auto write = asks.execute(take_one, std::int64_t{1});
    CHECK(co_await error_of(asks.run()) == error::maybe_done);
    CHECK_EQ(done.get(), 1u);
    CHECK(error_in(cut) == error::maybe_done);
    CHECK(error_in(read) == error::connection_lost);
    CHECK(error_in(write) == error::maybe_done);
    CHECK_EQ(times(here, cut_write), 1u); // nothing is sent a second time that may be done
    CHECK(co_await error_of(here.shop.one<std::int64_t>(count_products)) == std::nullopt);
  });
}

TEST_CASE("postgres: a batch whose time is up keeps the answers that came") {
  run(
      [](place& here) -> task<void> {
        slow_batch reads(here, 10, false), writes(here, 10, true);
        co_await vtr::when_all(run_it(reads), run_it(writes));
        CHECK(reads.failure == error::timed_out);
        CHECK(writes.failure == error::maybe_done);
        CHECK_EQ(slow_batch::count(reads.reads, std::nullopt), 3u);
        CHECK_EQ(slow_batch::count(reads.reads, error::timed_out), 7u);
        CHECK_EQ(slow_batch::count(writes.writes, std::nullopt), 3u);
        CHECK_EQ(slow_batch::count(writes.writes, error::maybe_done), 7u);
      },
      {.connections = 4, .within = 3500_ms});
}

TEST_CASE("postgres: a batch that gets no connection in its time was not done") {
  run(
      [](place& here) -> task<void> {
        auto buy = co_await here.shop.begin(); // the only connection
        (void)co_await buy.execute(take_one, std::int64_t{1});
        slow_batch late(here, 10, true);
        co_await run_it(late);
        CHECK(late.failure == error::all_in_transactions);
        CHECK_EQ(slow_batch::count(late.writes, error::all_in_transactions), 10u);
        CHECK_EQ(times(here, slow_write), 0u);
        co_await buy.commit();
        CHECK(co_await error_of(here.shop.one<std::int64_t>(count_products)) == std::nullopt);
      },
      {.connections = 1, .within = 2_s});
}

TEST_CASE("postgres: a batch is stopped while it waits, and while it is under way") {
  run(
      [](place& here) -> task<void> {
        io::cancel_source stop, stop_late;
        slow_batch runs(here, 66, true), waits(here, 5, true), next(here, 5, false);
        const auto begin = here.net.loop().now();
        co_await exec::with_scope([&](exec::open_scope& scope) {
          scope.start(run_it(runs, stop_late.token()));
          scope.start(run_it(waits, stop.token()));
          scope.start(run_it(next));
          scope.start(stop_after(here, 500_ms, stop));
          scope.start(stop_after(here, 2500_ms, stop_late));
        });
        CHECK(!waits.gave && !runs.gave && !next.failure);
        CHECK_EQ(slow_batch::count(waits.writes, error::timed_out), 5u); // never sent
        CHECK_EQ(slow_batch::count(runs.writes, std::nullopt), 2u);
        CHECK_EQ(slow_batch::count(runs.writes, error::maybe_done), 64u);
        CHECK_EQ(slow_batch::count(next.reads, std::nullopt), 5u);
        // The server goes on with what was sent, as long as answers come.
        CHECK(here.net.loop().now() - begin < 72_s);
        CHECK_EQ(here.server.connections, 1u);
      },
      {.connections = 1, .within = 10_min});
}

TEST_CASE("postgres: a long batch that nobody waits for any more does not keep others waiting") {
  // Statements of a second, whose answers come, and of a minute.
  static std::int64_t seconds;
  for (seconds = 1; seconds <= 60; seconds += 59)
    run(
        [](place& here) -> task<void> {
          arena_of_a_test mine;
          batch asks(here.shop, mine.arena);
          std::vector<answer<std::uint64_t>> all(500);
          for (auto& each : all)
            each = asks.execute(slow_write, seconds);
          held caller = hold(asks.run());
          (void)co_await here.wait(100_ms);
          caller.destroy();
          CHECK_EQ(slow_batch::count(all, error::maybe_done), 500u);
          const auto begin = here.net.loop().now();
          CHECK(co_await error_of(here.shop.one<std::int64_t>(count_products)) == std::nullopt);
          CHECK(here.net.loop().now() - begin < 3_s);
          CHECK_EQ(here.server.connections, 2u);
          // What runs for long is given up before the connection ends.
          CHECK_EQ(here.server.cancels, seconds == 60 ? 1u : 0u);
        },
        {.connections = 1});
}

TEST_CASE("postgres: a batch whose caller is destroyed leaves the connection to the others") {
  run(
      [](place& here) -> task<void> {
        for (const std::int64_t after : {0, 2500}) { // while it waits, and while it is under way
          auto buy = after == 0 ? std::optional(co_await here.shop.begin()) : std::nullopt;
          auto goes = std::make_unique<slow_batch>(here, 5, true);
          held caller = hold(run_it(*goes));
          (void)co_await here.wait(time::milliseconds(after));
          caller.destroy();
          // The answers are still there, and say what is known.
          CHECK_EQ(slow_batch::count(goes->writes, std::nullopt), 0u);
          CHECK_EQ(
              slow_batch::count(goes->writes, after == 0 ? error::timed_out : error::maybe_done),
              5u);
          goes.reset(); // and the arena with it
          if (buy)
            co_await buy->rollback();
          const auto begin = here.net.loop().now();
          CHECK(co_await error_of(here.shop.one<std::int64_t>(count_products)) == std::nullopt);
          CHECK(here.net.loop().now() - begin < 4_s);
        }
        CHECK_EQ(here.shop.stats().lent, 0u);
        // One that nobody waits for any more, and that takes a minute, is called back.
        CHECK_EQ(here.server.cancels, 0u);
        {
          arena_of_a_test mine;
          batch asks(here.shop, mine.arena);
          (void)asks.execute(slow_write, std::int64_t{60});
          held caller = hold(asks.run());
          (void)co_await here.wait(1_s);
          caller.destroy();
        }
        (void)co_await here.wait(10_s);
        CHECK_EQ(here.server.cancels, 1u);
      },
      {.connections = 1, .within = 10_min});
}

TEST_CASE("postgres: a batch that goes in the moment of its turn leaves it to a transaction") {
  run(
      [](place& here) -> task<void> {
        auto buy = co_await here.shop.begin();
        (void)co_await buy.execute(take_one, std::int64_t{1});
        // The other connection has all that it can take, for a minute.
        arena_of_a_test theirs;
        batch full(here.shop, theirs.arena);
        for (int each = 0; each != 64; ++each)
          (void)full.execute(slow_write, std::int64_t{60});
        held busy = hold(full.run());
        (void)co_await here.wait(100_ms);

        auto goes = std::make_unique<slow_batch>(here, 5, true);
        held caller = hold(run_it(*goes));
        static std::optional<time::instant> lent;
        lent.reset();
        const auto buys = [](place& at) -> task<void> {
          auto mine = co_await at.shop.begin();
          lent = at.net.loop().now();
          co_await mine.commit();
        };
        held waits = hold(buys(here));
        const auto commits = [](postgres::transaction& of) -> task<void> { co_await of.commit(); };
        const auto from = here.net.loop().now();
        held commit = hold(commits(buy)); // it wakes the batch, which has not run yet
        CHECK(!lent);
        caller.destroy();
        (void)co_await here.wait(1_s);
        REQUIRE(lent);
        CHECK(*lent == from); // and not when the answer to COMMIT comes, which wakes it too
        CHECK_EQ(here.shop.stats().lent, 0u);
      },
      {.connections = 2, .within = 10_min});
}

TEST_CASE("postgres: a batch without statements asks nothing, and one is like any other") {
  run([](place& here) -> task<void> {
    arena_of_a_test mine;
    batch asks(here.shop, mine.arena);
    co_await asks.run();
    CHECK(co_await asks.run(io::cancel_token{}));
    CHECK_EQ(here.server.connections, 0u);
    const auto one = asks.one<std::int64_t>(count_products);
    co_await asks.run();
    CHECK_EQ(one.get().value(), 3);
    // What is added later goes with the next run, and the old answers stay.
    const auto none = asks.one<product>(find_product, std::int64_t{2'000'000});
    CHECK(co_await asks.run(io::cancel_token{}));
    CHECK(!none.get().has_value());
    CHECK_EQ(one.get().value(), 3);
    CHECK_EQ(times(here, count_products), 1u);
    // A failure is told by the run that had it, and by the answer.
    const auto refused = asks.execute(take_one, std::int64_t{-1});
    CHECK(co_await error_of(asks.run()) == error::check_failed);
    CHECK(co_await error_of(asks.run()) == std::nullopt);
    CHECK(error_in(refused) == error::check_failed);
  });
}

TEST_CASE("postgres: the values of a batch are its own, and its answers are the arena's") {
  static constexpr char keep_these[] = "insert into notes (text, ids, words, spare) "
                                       "values ($1, $2, $3, $4)";
  static std::vector<std::string> seen;
  made_up_database knows;
  knows.on(keep_these, {}, [](const given_values& values) {
    seen.clear();
    for (std::size_t i = 0; i != 4; ++i)
      seen.push_back(std::string(values.text(i)));
    return reply::done("INSERT 0 1");
  });
  run(
      [](place& here) -> task<void> {
        arena_of_a_test mine;
        std::optional<answer<std::span<const product>>> lamps;
        const auto add = [&](auto& asks, const std::string& text, std::vector<std::int32_t> ids,
                             std::vector<std::string> words) {
          const std::vector<std::string_view> views(words.begin(), words.end());
          return asks.execute(
              keep_these, std::string_view(text), std::span<const std::int32_t>(ids),
              std::span<const std::string_view>(views), std::optional<std::string_view>(text));
        };
        {
          batch asks(here.shop, mine.arena);
          // The bytes that they look at are gone behind the line.
          (void)add(asks, std::string(300, 'x'), {1, 2, 3},
                    {std::string(100, 'y'), std::string(100, 'z')});
          lamps = asks.all<product>(postgres::made_at_run_time(std::string(all_products)));
          co_await asks.run();
          const auto kept = seen;
          std::string text(300, 'x');
          std::vector<std::int32_t> ids{1, 2, 3};
          const std::string first(100, 'y'), second(100, 'z');
          std::vector<std::string_view> words{first, second};
          (void)co_await here.shop.execute(
              keep_these, std::string_view(text), std::span<const std::int32_t>(ids),
              std::span<const std::string_view>(words), std::optional<std::string_view>(text));
          CHECK_EQ(kept.size(), 4u);
          CHECK(kept == seen);
        }
        REQUIRE(lamps->get().size() == 3); // the batch has gone
        CHECK_EQ(lamps->get()[0].name, "lamp 1");
      },
      {}, knows);
}

TEST_CASE("postgres: an arena that is full refuses a statement, or says that an answer is unread") {
  run([](place& here) -> task<void> {
    alignas(16) std::array<std::byte, 1024> room;
    std::size_t taken = 0;
    {
      alloc::arena small(room);
      batch asks(here.shop, small);
      try {
        for (; taken != 1000; ++taken)
          (void)asks.execute(take_one, std::int64_t{1});
      } catch (const out_of_space& thrown) {
        CHECK(thrown.is(error::no_memory));
      }
      CHECK(taken != 0 && taken < 20);
      co_await asks.run(); // those that it took
      CHECK_EQ(times(here, take_one), taken);
    }
    alloc::arena small(room);
    batch asks(here.shop, small);
    const auto read = asks.all<product>(all_products);
    const auto write = asks.one<std::int64_t>(add_order, std::int64_t{1});
    const auto unread = asks.all<std::int64_t>(add_order, std::int64_t{2});
    while (small.allocate(16) != nullptr) {
    }
    CHECK(co_await error_of(asks.run()) == error::no_memory);
    CHECK(error_in(read) == error::no_memory);
    CHECK_EQ(write.get().value(), 1001); // a number needs no room
    CHECK(error_in(unread) == error::kept_unread);
  });
}

TEST_CASE("postgres: statements that the server has forgotten go once more, with their batch") {
  run([](place& here) -> task<void> {
    many first, second;
    co_await ask_many(here, 100, first);
    here.server.forget_statements();
    co_await ask_many(here, 100, second);
    CHECK_EQ(second.good, 100u);
    CHECK_EQ(second.took.ns, 2 * there_and_back.ns);
  });
}

TEST_CASE("postgres: a batch promises no order: what the server has forgotten goes last") {
  static constexpr char renew[] = "update notes set text = 'new'";
  static constexpr char keep[] = "insert into notes (text) values ('old')";
  static std::string done;
  done.clear();
  made_up_database knows;
  knows.on(renew, {}, [](const given_values&) {
    done += 'u';
    return reply::done("UPDATE 1");
  });
  knows.on(keep, {}, [](const given_values&) {
    done += 'i';
    return reply::done("INSERT 0 1");
  });
  run(
      [](place& here) -> task<void> {
        (void)co_await here.shop.execute(renew);
        here.server.forget_statements();
        arena_of_a_test mine;
        batch asks(here.shop, mine.arena);
        const auto first = asks.execute(renew);
        const auto second = asks.execute(keep);
        co_await asks.run();
        CHECK_EQ(first.get() + second.get(), 2u);
        CHECK_EQ(done, "uiu");
      },
      {}, knows);
}

TEST_CASE("postgres: each of many statements that the server cannot prepare says so") {
  run([](place& here) -> task<void> {
    arena_of_a_test mine;
    batch asks(here.shop, mine.arena);
    std::vector<answer<std::uint64_t>> all;
    for (int i = 0; i != 5; ++i) {
      all.push_back(asks.execute("update no_such_table set a = 1"));
      all.push_back(asks.execute("update nor_this_one set a = 1"));
    }
    const auto good = asks.execute(take_one, std::int64_t{1});
    CHECK(co_await error_of(asks.run()) == error::wrong_statement);
    CHECK_EQ(slow_batch::count(all, error::wrong_statement), 10u);
    CHECK_EQ(good.get(), 1u);
  });
}

TEST_CASE("postgres: a server that forgets every time is asked twice, and not for ever") {
  static constexpr char never_kept[] = "select id from things where id = $1";
  static server_type* forgets;
  made_up_database knows;
  knows.on(never_kept, {{"id", 20}}, [](const given_values& values) {
    reply made = reply::of({{whole_number(values.whole(0))}});
    made.does = [](char) { forgets->forget_statements(); }; // so the next one finds no plan
    return made;
  });
  run(
      [](place& here) -> task<void> {
        forgets = &here.server;
        arena_of_a_test mine;
        batch asks(here.shop, mine.arena);
        std::array<answer<std::optional<std::int64_t>>, 4> all;
        for (auto& each : all)
          each = asks.one<std::int64_t>(never_kept, std::int64_t{1});
        CHECK(co_await error_of(asks.run()) == error::refused);
        // One is answered each time, and the others fail when they were asked twice.
        CHECK_EQ(times(here, never_kept), 2u);
        CHECK(!error_in(all[0]) && !error_in(all[1]));
        CHECK(error_in(all[2]) == error::refused);
        CHECK(error_in(all[3]) == error::refused);
      },
      {}, knows);
}

TEST_CASE("postgres: a batch that is stopped at the moment of its turn gives it to the next one") {
  run(
      [](place& here) -> task<void> {
        auto buy = co_await here.shop.begin(); // the only connection
        (void)co_await buy.execute(take_one, std::int64_t{1});
        io::cancel_source stop;
        slow_batch waits(here, 5, true);
        std::optional<time::instant> next;
        const auto stops = [](io::cancel_source& out) -> task<void> {
          out.request_cancel();
          co_return;
        };
        // It gets the connection when nobody is expected before it any more.
        const auto buys = [](place& at, std::optional<time::instant>& out) -> task<void> {
          auto sale = co_await at.shop.begin();
          out = at.net.loop().now();
          co_await sale.rollback();
        };
        const auto begin = here.net.loop().now();
        co_await exec::with_scope([&](exec::open_scope& scope) {
          scope.start(run_it(waits, stop.token()));
          scope.start(buys(here, next));
          // The commit gives the connection back and wakes the batch, which is stopped before it
          // runs.
          scope.start(buy.commit());
          scope.start(stops(stop));
        });
        CHECK(!waits.gave);
        CHECK_EQ(times(here, slow_write), 0u);
        REQUIRE(next);
        CHECK_EQ((*next - begin).ns, 0); // and not when the commit is answered
      },
      {.connections = 1});
}

TEST_CASE("postgres: a batch without a server fails with the reason, and so does each answer") {
  run(
      [](place& here) -> task<void> {
        arena_of_a_test mine;
        batch asks(here.shop, mine.arena);
        const auto one = asks.execute(take_one, std::int64_t{1});
        const auto two = asks.one<std::int64_t>(count_products);
        CHECK(co_await error_of(asks.run()) == error::all_places_taken);
        CHECK(error_in(one) == error::all_places_taken);
        CHECK(error_in(two) == error::all_places_taken);
      },
      {.places = 0});
}

namespace {

// As a handler that adds a row for each line of a body and gives up when no more can come.
task<void> adds_until(place& here, io::cancel_token gone) {
  arena_of_a_test mine;
  batch asks(here.shop, mine.arena);
  for (std::int64_t i = 1; i != 1000; ++i) {
    (void)asks.execute(take_one, i);
    const bool came = (co_await here.net.loop().sleep_for(1_ms, gone)).has_value();
    if (!came)
      co_return;
  }
  co_await asks.run();
}

} // namespace

TEST_CASE("postgres: a batch that goes before its run() is counted, and the program goes on") {
  run([](place& here) -> task<void> {
    // Its caller gives up, or is destroyed while it waits.
    io::cancel_source leaves;
    held caller = hold(adds_until(here, leaves.token()));
    (void)co_await here.wait(2500_us);
    CHECK_EQ(here.shop.stats().unsent, 0u);
    leaves.request_cancel();
    (void)co_await here.wait(1_ms);
    CHECK_EQ(here.shop.stats().unsent, 3u);
    held other = hold(adds_until(here, {}));
    (void)co_await here.wait(1500_us);
    other.destroy();
    CHECK_EQ(here.shop.stats().unsent, 5u);
    caller.destroy();

    // run() was called, and nobody awaited it.
    arena_of_a_test mine;
    {
      batch asks(here.shop, mine.arena);
      (void)asks.execute(take_one, std::int64_t{1});
      (void)asks.run();
      CHECK_EQ(here.shop.stats().unsent, 6u);
      (void)asks.execute(take_one, std::int64_t{1});
      (void)asks.run(io::cancel_token{});
      CHECK_EQ(here.shop.stats().unsent, 7u);
    }
    CHECK_EQ(here.shop.stats().unsent, 7u);
    // Those that were sent are not counted, and the database serves as before.
    batch asks(here.shop, mine.arena);
    const auto one = asks.one<std::int64_t>(count_products);
    co_await asks.run();
    CHECK(!error_in(one));
    CHECK_EQ(here.shop.stats().unsent, 7u);
  });
  // An exception that takes it along says more.
  run([](place& here) -> task<void> {
    bool caught = false;
    try {
      arena_of_a_test mine;
      batch asks(here.shop, mine.arena);
      (void)asks.execute(take_one, std::int64_t{1});
      raise<state_conflict>(errc::not_found);
    } catch (const failure&) {
      caught = true;
    }
    CHECK(caught);
    CHECK_EQ(here.shop.stats().unsent, 0u);
    co_return;
  });
}

TEST_CASE("postgres: an answer that is asked for before its batch ran ends the program") {
  const auto of_none = testing::panics_with([] {
    const found_product none;
    (void)none.get();
  });
  const auto too_early = testing::panics_with([] {
    run([](place& here) -> task<void> {
      arena_of_a_test mine;
      batch asks(here.shop, mine.arena);
      const auto one = asks.one<std::int64_t>(count_products);
      (void)one.get();
      co_return;
    });
  });
  for (const auto& [panicked, text] : {of_none, too_early}) {
    CHECK(panicked);
    CHECK(text.find("co_await run() first") != std::string::npos);
  }
}
