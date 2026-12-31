// What a program's calls end with when the server, the way to it or the caller itself does not go
// on: each state of a connection against each way to end (database.hpp).
#include "world.hpp"

#include <algorithm>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/coro/detached.hpp>
#include <vtr/io/testing/scripted_stream.hpp>
#include <vtr/net/connect.hpp>
#include <vtr/testing/panics.hpp>

namespace {

using namespace world;

} // namespace

// --- the way to the server --------------------------------------------------------------------

TEST_CASE("postgres: a server that is not there is told as the network tells it") {
  made_up_network net;
  net.add_host("db.example");
  net::run(net, [](made_up_network& on) -> task<void> {
    postgres::database shop(on, {.address = "shop@db.example/shop"});
    bool told = false;
    try {
      (void)co_await shop.one<std::int64_t>(count_products);
    } catch (const connection_failure& thrown) {
      told = thrown.is(net::connect_error::nobody_answers);
    }
    CHECK(told);
    CHECK_EQ(shop.stats().failed, 1u);
  });
}

TEST_CASE("postgres: a server that takes the connection and says nothing is given up in 10 s") {
  run([](place& here) -> task<void> {
    here.server.silent = true;
    const auto begin = here.net.loop().now();
    outcome one, two;
    co_await vtr::when_all(note(one, here.shop.one<std::int64_t>(count_products)),
                           note(two, here.shop.execute(take_one, std::int64_t{1})));
    CHECK(one.failure == error::nobody_answers);
    CHECK(two.failure == error::nobody_answers); // they share the try
    CHECK(here.net.loop().now() - begin < 11_s);
    CHECK_EQ(here.shop.stats().failed, 1u);
    // It works again, and so does the database.
    here.server.silent = false;
    const auto count = co_await here.shop.one<std::int64_t>(count_products);
    CHECK_EQ(*count, 3);
  });
}

TEST_CASE("postgres: a call with little time ends before the server is given up") {
  run(
      [](place& here) -> task<void> {
        here.server.silent = true;
        const auto begin = here.net.loop().now();
        CHECK(co_await error_of(here.shop.execute(take_one, std::int64_t{1})) ==
              error::timed_out); // nothing was sent, so nobody has to wonder
        CHECK(co_await error_of(here.shop.begin()) == error::timed_out);
        CHECK(here.net.loop().now() - begin < 5_s);
      },
      {.within = 2_s});
}

TEST_CASE("postgres: a server that has no place for one more serves with the connections it gave") {
  run(
      [](place& here) -> task<void> {
        std::vector<outcome> all(20);
        const auto late = [](place& at, time::duration wait, outcome& out) -> task<void> {
          (void)co_await at.wait(wait);
          co_await note(out, at.shop.one<product>(slow_read, std::int64_t{1}));
        };
        co_await exec::with_scope([&](exec::open_scope& scope) {
          for (std::size_t i = 0; i < all.size(); ++i)
            scope.start(late(here, time::milliseconds(static_cast<std::int64_t>(100 * i)), all[i]));
        });
        for (const outcome& each : all)
          CHECK(each.over && !each.failure);
        CHECK_EQ(here.server.connections, 2u);
        CHECK(here.server.refused > 0);
        CHECK(here.server.refused <= 3); // one a second, not one for each call
      },
      {.connections = 8, .places = 2});
}

TEST_CASE("postgres: a server that gives nobody a place says so") {
  run(
      [](place& here) -> task<void> {
        CHECK(co_await error_of(here.shop.one<std::int64_t>(count_products)) ==
              error::all_places_taken);
      },
      {.places = 0});
}

// --- few connections --------------------------------------------------------------------------

TEST_CASE("postgres: with two connections one is never lent, so a single statement gets through") {
  run(
      [](place& here) -> task<void> {
        auto first = co_await here.shop.begin();
        (void)co_await first.execute(take_one, std::int64_t{1});
        // One inside of the transaction, by way of the database, does not wait for itself.
        const auto count = co_await here.shop.one<std::int64_t>(count_products);
        CHECK_EQ(*count, 3);
        // The second transaction waits for the first.
        outcome second;
        const auto both = [](place& at, postgres::transaction mine, outcome& out) -> task<void> {
          const auto finish = [](place& in, postgres::transaction one) -> task<void> {
            (void)co_await in.wait(5_s);
            co_await one.commit();
          };
          co_await vtr::when_all(note(out, at.shop.begin()), finish(at, std::move(mine)));
        };
        // A single statement gets through while both are there.
        const auto beside = [](place& at, const outcome& waits) -> task<void> {
          (void)co_await at.wait(4_s);
          CHECK(!waits.over);
          const auto again = co_await at.shop.one<std::int64_t>(count_products);
          CHECK_EQ(*again, 3);
          CHECK(!waits.over);
        };
        co_await vtr::when_all(both(here, std::move(first), second), beside(here, second));
        CHECK(second.over && !second.failure);
        CHECK(here.server.connections <= 2);
      },
      {.connections = 2});
}

TEST_CASE("postgres: slow statements that come at once each get a connection") {
  run(
      [](place& here) -> task<void> {
        // First without any connection, then after a rest, then with all of them there.
        for (int round = 0; round < 3; ++round) {
          std::vector<outcome> all(20);
          const auto begin = here.net.loop().now();
          co_await exec::with_scope([&](exec::open_scope& scope) {
            for (outcome& each : all)
              scope.start(note(each, here.shop.one<product>(slow_read, std::int64_t{1})));
          });
          for (const outcome& each : all)
            CHECK(each.over && !each.failure);
          CHECK_EQ(here.server.connections, 16u);
          // Two rounds, and not 20; and the connections were opened side by side.
          CHECK(here.net.loop().now() - begin < 2_s + 3_ms);
          if (round == 0)
            (void)co_await here.wait(4_min);
        }
      },
      {.connections = 16});
}

TEST_CASE("postgres: slow statements behind a first one open connections of their own") {
  run([](place& here) -> task<void> {
    (void)co_await here.shop.one<std::int64_t>(count_products);
    std::vector<outcome> all(4);
    const auto begin = here.net.loop().now();
    co_await exec::with_scope([&](exec::open_scope& scope) {
      for (outcome& each : all)
        scope.start(note(each, here.shop.one<product>(slow_read, std::int64_t{1})));
    });
    CHECK_EQ(here.server.connections, 4u);
    CHECK(here.net.loop().now() - begin < 2_s);
  });
}

TEST_CASE("postgres: who waits is served in turn while another connection is on its way") {
  run(
      [](place& here) -> task<void> {
        (void)co_await here.shop.one<std::int64_t>(count_products);
        here.server.silent = true; // the next connection hangs, and the first one, too
        outcome first, second, third;
        const auto wakes = [](place& at) -> task<void> {
          (void)co_await at.wait(1_s);
          at.server.silent = false;
          at.server.hang_up();
        };
        co_await exec::with_scope([&](exec::open_scope& scope) {
          scope.start(wakes(here));
          scope.start(note(first, here.shop.one<product>(slow_read, std::int64_t{1})));
          scope.start(note(second, here.shop.one<product>(find_product, std::int64_t{1})));
          scope.start(note(third, here.shop.one<product>(find_product, std::int64_t{2})));
        });
        CHECK(first.failure == error::connection_lost);
        CHECK(second.over && third.over);
        CHECK_EQ(here.shop.stats().lent, 0u);
        const auto count = co_await here.shop.one<std::int64_t>(count_products);
        CHECK_EQ(*count, 3);
      },
      {.connections = 2});
}

TEST_CASE("postgres: the only connection is lent when there can be no second") {
  for (const settings& how : {settings{.connections = 1, .within = 3_s},
                              settings{.connections = 2, .within = 3_s, .places = 1}}) {
    run(
        [](place& here) -> task<void> {
          (void)co_await here.shop.one<std::int64_t>(count_products);
          auto buy = co_await here.shop.begin();
          (void)co_await buy.execute(take_one, std::int64_t{1});
          // Whoever asks beside it waits for its end, and here for himself, until the time is up.
          const auto from = here.net.loop().now();
          CHECK(co_await error_of(here.shop.one<std::int64_t>(count_products)) ==
                error::all_in_transactions);
          CHECK(co_await error_of(here.shop.begin()) == error::all_in_transactions);
          CHECK(here.net.loop().now() - from < 6_s + 1_ms);
          co_await buy.commit();
          const auto count = co_await here.shop.one<std::int64_t>(count_products);
          CHECK_EQ(*count, 3);
          CHECK_EQ(here.server.connections, 1u);
        },
        how);
  }
}

TEST_CASE("postgres: a transaction does not wait for a sign-in beside a connection that is idle") {
  run([](place& here) -> task<void> {
    auto& loop = here.net.loop();
    (void)co_await here.shop.one<std::int64_t>(count_products);
    const auto first = loop.now();
    (void)co_await here.shop.one<std::int64_t>(count_products);
    const auto way = loop.now() - first; // there and back
    CHECK_EQ(here.server.connections, 1u);

    const auto from = loop.now();
    auto buy = co_await here.shop.begin();
    CHECK(loop.now() == from);
    (void)co_await buy.execute(take_one, std::int64_t{1});
    CHECK(loop.now() - from == way);
    // Another came for the single statements, before any asked.
    (void)co_await here.wait(1_s);
    CHECK_EQ(here.server.connections, 2u);
    const auto later = loop.now();
    (void)co_await here.shop.one<std::int64_t>(count_products);
    CHECK(loop.now() - later == way);
    co_await buy.commit();
    // With two there, the next one opens none.
    auto again = co_await here.shop.begin();
    co_await again.rollback();
    (void)co_await here.wait(1_s);
    CHECK_EQ(here.server.connections, 2u);
  });
}

TEST_CASE("postgres: a transaction that waited for its connection leaves one for the others") {
  run([](place& here) -> task<void> {
    auto buy = co_await here.shop.begin(); // there was none yet
    (void)co_await here.wait(1_s);
    CHECK_EQ(here.server.connections, 2u);
    co_await buy.commit();
  });
}

// A transaction in which its task asks for a single statement, after `time`.
static task<void> sale_with_a_single(place& here, time::duration time) {
  auto buy = co_await here.shop.begin();
  (void)co_await buy.execute(take_one, std::int64_t{1});
  (void)co_await here.wait(time);
  (void)co_await here.shop.one<std::int64_t>(count_products);
  co_await buy.commit();
}

TEST_CASE("postgres: one connection that is on its way is enough beside a transaction") {
  static time::duration way; // there and back
  run([](place& here) -> task<void> {
    (void)co_await here.shop.one<std::int64_t>(count_products);
    const auto from = here.net.loop().now();
    (void)co_await here.shop.one<std::int64_t>(count_products);
    way = here.net.loop().now() - from;
  });
  run([](place& here) -> task<void> {
    // Without a password the first connection is there after two ways and has its answer after
    // three. In between somebody else asks, and a second one is begun. The first one serves both,
    // and has nothing to do from four ways on until the second is there, after four and a half.
    const auto late = [](place& at) -> task<void> {
      (void)co_await at.wait(way * 5 / 2);
      (void)co_await at.shop.one<std::int64_t>(count_products);
    };
    const auto sale = [](place& at) -> task<void> {
      (void)co_await at.shop.one<std::int64_t>(count_products);
      (void)co_await at.wait(way * 5 / 4);
      CHECK_EQ(at.server.connections, 2u);
      const auto from = at.net.loop().now();
      auto buy = co_await at.shop.begin();
      CHECK(at.net.loop().now() == from);
      CHECK_EQ(at.shop.stats().connections, 1u); // the second one is still on its way
      (void)co_await at.wait(1_s);
      co_await buy.commit();
    };
    co_await vtr::when_all(late(here), sale(here));
    CHECK_EQ(here.server.connections, 2u);
  });
}

static task<void> asks_once(place& here) {
  (void)co_await here.shop.one<std::int64_t>(count_products);
}
TEST_CASE("postgres: three that come at once get three connections and not four") {
  run([](place& here) -> task<void> {
    co_await vtr::when_all(sale_with_a_single(here, 1_s), sale_with_a_single(here, 1_s),
                           here.shop.one<std::int64_t>(count_products));
    CHECK_EQ(here.server.connections, 3u);
  });
  // Nor many more than there are callers when these are many.
  run(
      [](place& here) -> task<void> {
        co_await exec::with_scope([&](exec::open_scope& scope) {
          for (int each = 0; each != 4; ++each)
            scope.start(sale_with_a_single(here, 1_s));
          for (int each = 0; each != 8; ++each)
            scope.start(asks_once(here));
        });
        CHECK(here.server.connections <= 12);
      },
      {.connections = 32});
}

TEST_CASE("postgres: a server that has fewer places than was thought still serves single ones") {
  run(
      [](place& here) -> task<void> {
        (void)co_await here.shop.one<std::int64_t>(count_products);
        for (int round = 0; round != 4; ++round) {
          outcome one, other, beside;
          const auto unrelated = [](place& at) -> task<void> {
            (void)co_await at.wait(500_ms);
            const auto from = at.net.loop().now();
            (void)co_await at.shop.one<std::int64_t>(count_products);
            CHECK(at.net.loop().now() - from < 200_ms);
          };
          co_await vtr::when_all(note(one, sale_with_a_single(here, 1_s)),
                                 note(other, sale_with_a_single(here, 1_s)),
                                 note(beside, unrelated(here)));
          CHECK(one.over && !one.failure);
          CHECK(other.over && !other.failure);
          CHECK(beside.over && !beside.failure);
        }
        CHECK_EQ(here.server.connections, 2u);
        CHECK(here.server.refused >= 1); // the program thought that it could have more
      },
      {.connections = 4, .within = 5_s, .places = 2});
}

TEST_CASE("postgres: a server with one place is not asked for another by each transaction") {
  run(
      [](place& here) -> task<void> {
        const auto from = here.net.loop().now();
        int sales = 0;
        for (; here.net.loop().now() - from < 10_s; ++sales) {
          auto buy = co_await here.shop.begin();
          (void)co_await buy.execute(take_one, std::int64_t{1});
          co_await buy.commit();
        }
        CHECK(sales > 100);
        CHECK(here.server.refused >= 1 && here.server.refused <= 11); // one a second
      },
      {.connections = 4, .places = 1});
}

TEST_CASE("postgres: a program can end while the connection behind a transaction is opened") {
  // At once, and in the middle of a sign-in that the server does not go on with.
  for (const act ends : {act([](place&) -> task<void> { co_return; }), act([](place& here) {
                           here.server.silent = true;
                           return
                               [](place& at) -> task<void> { (void)co_await at.wait(1_s); }(here);
                         })}) {
    static act end;
    end = ends;
    run([](place& here) -> task<void> {
      (void)co_await here.shop.one<std::int64_t>(count_products);
      const auto buy = co_await here.shop.begin();
      co_await end(here);
      CHECK_EQ(here.shop.stats().connections, 1u); // the other one is on its way
    });
  }
}

TEST_CASE("postgres: transactions that wait inside of each other are told what they wait for") {
  run(
      [](place& here) -> task<void> {
        auto first = co_await here.shop.begin();
        auto second = co_await here.shop.begin();
        CHECK(co_await error_of(here.shop.begin()) == error::all_in_transactions);
        // The third connection is kept for single statements. While it is busy there is no other,
        // but a transaction is not what they wait for.
        const auto count = co_await here.shop.one<std::int64_t>(count_products);
        CHECK_EQ(*count, 3);
        co_await second.rollback();
        CHECK(!co_await error_of(here.shop.begin()));
      },
      {.connections = 3, .within = 2_s});
}

// --- the database goes, and its server says nothing -------------------------------------------

namespace {
// What a connection waits for when its database goes.
enum class last { sign_in, answer, request_to_give_up };
task<void> leave(made_up_network& net, server_type& server, last waits, time::instant& left,
                 exec::open_scope& scope) {
  scope.start(server.serve(scope));
  {
    server.silent = waits == last::sign_in;
    server.cancels_take = 1000_s;
    const std::string address = server.address();
    // From the heap: the address sanitizer sees whoever looks at it afterwards.
    const auto shop = std::make_unique<postgres::database>(
        net, postgres::database_config{.address = address, .connections = 1});
    const auto found = co_await io::within(net.loop(), 1_s, [&](io::cancel_token stop) {
      return shop->one<product>(slow_read, std::int64_t{1000}, stop);
    });
    CHECK(!found || !*found);
    if (waits == last::request_to_give_up)
      co_await net.loop().sleep_for(2_s);
    CHECK_EQ(server.cancels, waits == last::request_to_give_up ? 1u : 0u);
    CHECK(server.open() != 0);
    server.vanish(); // so that no word of the server ends the wait
    left = net.loop().now();
  }
  // The server still works on what it has: one timer for the statement, one for the request to
  // give it up. The connection has none any more.
  co_await net.loop().sleep_for(500_us);
  CHECK_EQ(net.loop().armed_timers(), static_cast<std::size_t>(waits));
  scope.cancel();
}
task<void> with_server(made_up_network& net, server_type& server, last waits, time::instant& left) {
  co_await exec::with_scope(
      [&](exec::open_scope& scope) { return leave(net, server, waits, left, scope); });
}
} // namespace

TEST_CASE("postgres: a program ends at once behind its database, whatever its server owes it") {
  for (const last waits : {last::sign_in, last::answer, last::request_to_give_up}) {
    made_up_database knows;
    teach(knows);
    made_up_network net;
    server_type server(net, knows);
    time::instant left;
    net::run(net, [&](made_up_network& on) { return with_server(on, server, waits, left); });
    CHECK(net.loop().now() - left < 1_ms);
  }
}

// --- the server ends the connection -----------------------------------------------------------

TEST_CASE("postgres: a connection that ends under a statement says what is known of it") {
  run([](place& here) -> task<void> {
    CHECK(co_await error_of(here.shop.one<product>(cut_read, std::int64_t{1})) ==
          error::connection_lost);
    // Nobody knows of one that writes, and a function that a `select` calls can write.
    static constexpr char calls[] = "select place_order($1)";
    here.knows.on(calls, {{"place_order", 20}},
                  [](const given_values&) { return reply{.ends = true}; });
    CHECK(co_await error_of(here.shop.one<std::int64_t>(calls, std::int64_t{1})) ==
          error::maybe_done);
    CHECK(co_await error_of(here.shop.execute(cut_write, std::int64_t{1})) == error::maybe_done);
    CHECK_EQ(times(here, cut_write), 1u); // and it was not sent again
    // In a transaction nothing is kept.
    auto buy = co_await here.shop.begin();
    CHECK(co_await error_of(buy.execute(cut_write, std::int64_t{1})) == error::connection_lost);
    CHECK(co_await error_of(buy.commit()) == error::transaction_failed);
    // The next one gets a new connection.
    const auto count = co_await here.shop.one<std::int64_t>(count_products);
    CHECK_EQ(*count, 3);
  });
}

TEST_CASE("postgres: a transaction whose connection ends before its first statement is not kept") {
  run([](place& here) -> task<void> {
    auto buy = co_await here.shop.begin();
    here.server.hang_up();
    (void)co_await here.wait(1_s);
    CHECK(co_await error_of(buy.execute(take_one, std::int64_t{1})) == error::connection_lost);
    CHECK(co_await error_of(buy.commit()) == error::transaction_failed);
  });
}

TEST_CASE("postgres: a commit that never was answered is told as such") {
  made_up_database knows;
  knows.on("commit", {}, [](const given_values&) { return reply{.ends = true}; });
  run(
      [](place& here) -> task<void> {
        auto buy = co_await here.shop.begin();
        (void)co_await buy.execute(take_one, std::int64_t{1});
        CHECK(co_await error_of(buy.commit()) == error::maybe_done);
        CHECK_EQ(here.shop.stats().lent, 0u);
      },
      {}, knows);
}

TEST_CASE("postgres: a statement that went out together with a lost commit may be kept, too") {
  made_up_database knows;
  knows.on("commit", {}, [](const given_values&) { return reply{.ends = true}; });
  run(
      [](place& here) -> task<void> {
        auto buy = co_await here.shop.begin();
        outcome placed, kept;
        co_await vtr::when_all(note(placed, buy.execute(cut_write, std::int64_t{1})),
                               note(kept, buy.commit()));
        CHECK(placed.failure == error::maybe_done);
        CHECK(kept.failure == error::maybe_done);
      },
      {}, knows);
}

TEST_CASE("postgres: a commit that the server refuses keeps nothing, by name") {
  made_up_database knows;
  knows.on("commit", {}, [](const given_values&) {
    return reply::refuse("40001", "could not serialize access");
  });
  run(
      [](place& here) -> task<void> {
        auto buy = co_await here.shop.begin(postgres::isolation::serializable);
        (void)co_await buy.execute(take_one, std::int64_t{1});
        CHECK(co_await error_of(buy.commit()) == error::serialization);
      },
      {}, knows);
}

TEST_CASE("postgres: a refused begin does not let its statements run alone unseen") {
  made_up_database knows;
  knows.on("begin isolation level read committed", {},
           [](const given_values&) { return reply::refuse("25006", "not now"); });
  run(
      [](place& here) -> task<void> {
        auto buy = co_await here.shop.begin();
        CHECK(co_await error_of(buy.execute(take_one, std::int64_t{1})) != std::nullopt);
        CHECK(co_await error_of(buy.commit()) != std::nullopt);
        CHECK_EQ(times(here, "commit"), 0u);
        CHECK_EQ(times(here, take_one), 0u);
        // Of two that go out together the second one runs, by itself: it is not told as undone.
        auto both = co_await here.shop.begin();
        outcome first, second;
        co_await vtr::when_all(note(first, both.execute(take_one, std::int64_t{1})),
                               note(second, both.execute(take_one, std::int64_t{2})));
        CHECK(first.failure.has_value());
        CHECK(second.failure == error::maybe_done);
        CHECK(co_await error_of(both.commit()) == error::transaction_failed);
      },
      {}, knows);
}

TEST_CASE("postgres: a server that vanished without a word costs an idle database two seconds") {
  run([](place& here) -> task<void> {
    (void)co_await here.shop.one<std::int64_t>(count_products);
    here.server.vanish();
    (void)co_await here.wait(1_min);
    const auto begin = here.net.loop().now();
    const auto changed = co_await here.shop.execute(take_one, std::int64_t{1});
    CHECK_EQ(changed, 1u);
    CHECK(here.net.loop().now() - begin < 3_s);
    CHECK_EQ(times(here, take_one), 1u);
    CHECK_EQ(here.server.connections, 2u);
    // One that is there is kept, and is not asked while it is at work.
    (void)co_await here.wait(1_min);
    (void)co_await here.shop.execute(take_one, std::int64_t{1});
    (void)co_await here.shop.execute(take_one, std::int64_t{1});
    CHECK_EQ(here.server.connections, 2u);
    CHECK_EQ(here.knows.looks, 1u);
  });
}

TEST_CASE(
    "postgres: idle connections that the server has closed are no trouble for the next call") {
  run([](place& here) -> task<void> {
    (void)co_await here.shop.one<std::int64_t>(count_products);
    here.server.hang_up();
    (void)co_await here.wait(1_s);
    CHECK_EQ(here.shop.stats().connections, 0u);
    const auto changed = co_await here.shop.execute(take_one, std::int64_t{1});
    CHECK_EQ(changed, 1u);
    CHECK_EQ(here.server.connections, 2u);
  });
}

TEST_CASE("postgres: statements that the server has forgotten are prepared again, unseen") {
  run([](place& here) -> task<void> {
    (void)co_await here.shop.one<std::int64_t>(count_products);
    here.server.forget_statements();
    const auto count = co_await here.shop.one<std::int64_t>(count_products);
    CHECK_EQ(*count, 3);
  });
}

TEST_CASE("postgres: when one idle connection is dead, the others are not asked one by one") {
  run(
      [](place& here) -> task<void> {
        co_await exec::with_scope([&](exec::open_scope& scope) {
          for (int i = 0; i < 4; ++i)
            scope.start([](place& at) -> task<void> {
              (void)co_await at.shop.one<product>(slow_read, std::int64_t{1});
            }(here));
        });
        CHECK_EQ(here.server.connections, 4u);
        here.server.vanish();
        (void)co_await here.wait(1_min);
        const auto changed = co_await here.shop.execute(take_one, std::int64_t{1});
        CHECK_EQ(changed, 1u);
      },
      {.within = 3_s});
}

TEST_CASE("postgres: a server that has room again is used in full at once") {
  run(
      [](place& here) -> task<void> {
        CHECK(co_await error_of(here.shop.one<std::int64_t>(count_products)) ==
              error::all_places_taken);
        here.server.places = 100;
        std::vector<outcome> all(8);
        const auto begin = here.net.loop().now();
        co_await exec::with_scope([&](exec::open_scope& scope) {
          for (outcome& each : all)
            scope.start(note(each, here.shop.one<product>(slow_read, std::int64_t{1})));
        });
        for (const outcome& each : all)
          CHECK(each.over && !each.failure);
        CHECK(here.net.loop().now() - begin < 2_s);
      },
      {.connections = 8, .places = 0});
}

TEST_CASE(
    "postgres: a second after a refusal the server is asked again, beside a busy connection") {
  run(
      [](place& here) -> task<void> {
        outcome slow, refused;
        const auto second = [](place& at, outcome& out) -> task<void> {
          (void)co_await at.wait(100_ms);
          co_await note(out, at.shop.one<std::int64_t>(count_products));
        };
        const auto later = [](place& at, outcome& busy) -> task<void> {
          (void)co_await at.wait(500_ms);
          CHECK_EQ(at.server.refused, 1u);
          at.server.places = 100;
          (void)co_await at.wait(1_s);
          const auto begin = at.net.loop().now();
          (void)co_await at.shop.one<std::int64_t>(count_products);
          CHECK(at.net.loop().now() - begin < 1_s);
          CHECK(!busy.over);
        };
        co_await vtr::when_all(note(slow, here.shop.one<product>(slow_read, std::int64_t{20})),
                               second(here, refused), later(here, slow));
        CHECK(slow.over && !slow.failure);
        CHECK(refused.over && !refused.failure); // behind the slow one
      },
      {.connections = 4, .places = 1});
}

TEST_CASE("postgres: a transaction does not wait behind a slow statement") {
  run([](place& here) -> task<void> {
    outcome slow, other;
    const auto buys = [](place& at) -> task<void> {
      (void)co_await at.wait(100_ms);
      const auto begin = at.net.loop().now();
      auto buy = co_await at.shop.begin();
      (void)co_await buy.execute(take_one, std::int64_t{1});
      co_await buy.commit();
      CHECK(at.net.loop().now() - begin < 1_s);
    };
    co_await vtr::when_all(note(slow, here.shop.one<product>(slow_read, std::int64_t{5})),
                           note(other, here.shop.one<product>(slow_read, std::int64_t{5})),
                           buys(here));
    CHECK(slow.over && other.over);
  });
}

// --- the caller ends it -----------------------------------------------------------------------

TEST_CASE("postgres: a statement that takes too long is told by what it may have done") {
  run(
      [](place& here) -> task<void> {
        CHECK(co_await error_of(here.shop.one<product>(slow_read, std::int64_t{1000})) ==
              error::timed_out);
        CHECK(co_await error_of(here.shop.execute(slow_write, std::int64_t{1000})) ==
              error::maybe_done);
        // In a transaction it is not kept, and neither is the rest.
        auto buy = co_await here.shop.begin();
        CHECK(co_await error_of(buy.execute(slow_write, std::int64_t{1000})) == error::timed_out);
        CHECK(co_await error_of(buy.commit()) == error::transaction_failed);
      },
      {.within = 2_s});
}

TEST_CASE("postgres: a statement that nobody waits for is given up, and its connection goes on") {
  run([](place& here) -> task<void> {
    io::cancel_source stop;
    bool gave = true;
    const auto stops = [](place& at, io::cancel_source& out) -> task<void> {
      (void)co_await at.wait(2_s);
      out.request_cancel();
    };
    co_await vtr::when_all(
        note_stopped(gave, here.shop.one<product>(slow_read, std::int64_t{1000}, stop.token())),
        stops(here, stop));
    CHECK(!gave);
    CHECK_EQ(here.server.cancels, 0u); // not at once: it may be over in a moment
    (void)co_await here.wait(3_s);
    CHECK_EQ(here.server.cancels, 1u);
    CHECK_EQ(here.server.open(), 1u);
    const auto count = co_await here.shop.one<std::int64_t>(count_products);
    CHECK_EQ(*count, 3);
    CHECK_EQ(here.server.connections, 1u);
  });
}

TEST_CASE("postgres: whoever leaves does not end the statements of others") {
  run(
      [](place& here) -> task<void> {
        (void)co_await here.shop.one<std::int64_t>(count_products);
        io::cancel_source stop;
        bool gave = true;
        outcome other;
        co_await exec::with_scope([&](exec::open_scope& scope) {
          scope.start(
              note_stopped(gave, here.shop.one<product>(slow_read, std::int64_t{4}, stop.token())));
          scope.start(note(other, here.shop.execute(slow_write, std::int64_t{4})));
          stop.request_cancel();
        });
        CHECK(!gave);
        CHECK(other.over && !other.failure);
        CHECK_EQ(here.server.cancels, 0u);
        CHECK_EQ(here.server.connections, 1u);
      },
      {.connections = 1});
}

TEST_CASE("postgres: a call whose token has been asked already sends nothing") {
  run([](place& here) -> task<void> {
    io::cancel_source stop;
    stop.request_cancel();
    const auto changed = co_await here.shop.execute(take_one, std::int64_t{1}, stop.token());
    CHECK(!changed);
    const auto lent = co_await here.shop.begin(stop.token());
    CHECK_EQ(here.shop.stats().lent, lent ? 1u : 0u);
    CHECK_EQ(times(here, take_one), 0u);
  });
}

TEST_CASE("postgres: a transaction of which a statement was stopped is not kept") {
  run([](place& here) -> task<void> {
    io::cancel_source stop;
    auto buy = co_await here.shop.begin();
    (void)co_await buy.execute(take_one, std::int64_t{1});
    stop.request_cancel();
    const auto changed = co_await buy.execute(take_one, std::int64_t{2}, stop.token());
    CHECK(!changed);
    CHECK(co_await error_of(buy.commit()) == error::transaction_failed);
    CHECK_EQ(times(here, "commit"), 0u);
  });
}

TEST_CASE("postgres: what a connection sends leaves with its turn, not by a flush") {
  io::testing::scripted_stream<> stream;
  const std::array<std::byte, 5> question{};
  bool sent = false;
  start_detached([](auto& to, std::span<const std::byte> bytes, bool& out) -> task<void> {
    out = co_await vtr::postgres::detail::send_all(to, bytes, {});
  }(stream, question, sent));
  REQUIRE(stream.pending_writes() == 1U);
  CHECK(stream.pending_mode() == io::write);
  stream.complete_write();
  stream.poll();
  CHECK(sent);
}

TEST_CASE("postgres: a call that waits while its database goes ends the program") {
  const auto [panicked, text] = testing::panics_with([] {
    run([](place& here) -> task<void> {
      const std::string address = here.server.address();
      std::optional<postgres::database> shop;
      shop.emplace(here.net, postgres::database_config{.address = address});
      (void)co_await shop->one<std::int64_t>(count_products);
      const auto ends = [](place& at, std::optional<postgres::database>& it) -> task<void> {
        (void)co_await at.wait(1_s);
        it.reset();
      };
      outcome one;
      co_await vtr::when_all(note(one, shop->one<product>(slow_read, std::int64_t{100})),
                             ends(here, shop));
    });
  });
  CHECK(panicked);
  CHECK(text.find("a call still waits for an answer while its database is destroyed") !=
        std::string::npos);
}
