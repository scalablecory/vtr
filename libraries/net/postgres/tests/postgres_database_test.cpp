// What a program does with a database whose server is well (database.hpp).
#include "world.hpp"

#include <algorithm>
#include <array>
#include <limits>
#include <span>
#include <string>
#include <vector>
#include <vtr/arena/arena.hpp>
#include <vtr/testing/panics.hpp>

namespace {

using namespace world;

task<void> ask_for(place& here, std::int64_t id, std::vector<std::string>& names) {
  const auto found = co_await here.shop.one<product>(find_product, id);
  names[static_cast<std::size_t>(id)] = found ? std::string(found->name) : "none";
}

// What a program keeps for each core, with a database in it that nobody runs.
struct house {
  house(made_up_network& net, const std::string& address)
      : shop(net, {.address = address, .connections = 2}) {}
  postgres::database shop;
  int answers = 0;
  int stopped = 0;
};
task<void> ask_house(house& home, std::int64_t takes, io::cancel_token stop) {
  const auto found = co_await home.shop.one<product>(slow_read, takes, stop);
  ++(found ? home.answers : home.stopped);
}
// Such a program: some of its tasks still wait for the server when it stops them.
task<void> all_ask(made_up_network& net, house& home, exec::open_scope& scope) {
  for (const std::int64_t takes : {0, 0, 0, 5, 5})
    scope.start(ask_house(home, takes, scope.token()));
  co_await net.loop().sleep_for(1_s);
  scope.cancel();
}
task<void> live_in(made_up_network& net, house& home) {
  co_await exec::with_scope([&](exec::open_scope& scope) { return all_ask(net, home, scope); });
}
// The programs of two cores, each with a house that is made before it and goes after it.
task<void> two_houses(made_up_network& net, server_type& server, exec::open_scope& scope,
                      std::array<int, 4>& seen) {
  scope.start(server.serve(scope));
  {
    house first(net, server.address());
    house second(net, server.address());
    co_await vtr::when_all(live_in(net, first), live_in(net, second));
    seen = {first.answers, first.stopped, second.answers, second.stopped};
  }
  co_await net.loop().sleep_for(10_s); // the server looks when it has worked off its statements
  CHECK_EQ(server.open(), 0u);         // the houses took their connections along
  scope.cancel();
}
task<void> with_houses(made_up_network& net, server_type& server, std::array<int, 4>& seen) {
  co_await exec::with_scope(
      [&](exec::open_scope& scope) { return two_houses(net, server, scope, seen); });
}

} // namespace

TEST_CASE("postgres: a statement gives one row, none, many, a single value or a count") {
  run([](place& here) -> task<void> {
    const auto lamp = co_await here.shop.one<product>(find_product, std::int64_t{7});
    REQUIRE(lamp.has_value());
    CHECK_EQ(lamp->id, 7);
    CHECK_EQ(lamp->name, "lamp 7");
    const auto none = co_await here.shop.one<product>(find_product, std::int64_t{2'000'000});
    CHECK(!none);
    const auto all = co_await here.shop.all<product>(all_products);
    REQUIRE(all.size() == 3u);
    std::string names;
    for (const product& each : all)
      names += std::string(each.name) + ";";
    CHECK_EQ(names, "lamp 1;lamp 2;lamp 3;");
    const auto count = co_await here.shop.one<std::int64_t>(count_products);
    CHECK_EQ(*count, 3);
    const auto changed = co_await here.shop.execute(take_one, std::int64_t{1});
    CHECK_EQ(changed, 1u);
    CHECK_EQ(here.server.connections, 1u); // one after the other needs one
  });
}

TEST_CASE("postgres: rows in the caller's arena outlive their answer") {
  run([](place& here) -> task<void> {
    std::array<std::byte, 1024> room;
    alloc::arena mine(room);
    const auto all = co_await here.shop.all<product>(mine, all_products);
    for (int i = 0; i < 20; ++i)
      (void)co_await here.shop.one<product>(find_product, std::int64_t{i});
    REQUIRE(all.size() == 3u);
    CHECK_EQ(all[2].name, "lamp 3");
  });
}

TEST_CASE("postgres: an answer that is kept stays good behind its database's end") {
  static std::optional<postgres::rows<product>> kept;
  run([](place& here) -> task<void> {
    kept.emplace(co_await here.shop.all<product>(all_products));
    for (int i = 0; i < 20; ++i)
      (void)co_await here.shop.one<product>(find_product, std::int64_t{i});
  });
  std::string names;
  for (const product& each : *kept)
    names += std::string(each.name) + ";";
  CHECK_EQ(names, "lamp 1;lamp 2;lamp 3;");
  kept.reset();
}

TEST_CASE("postgres: a database in what a program keeps for a core works, and ends behind it") {
  made_up_database knows;
  teach(knows);
  made_up_network net;
  server_type server(net, knows);
  std::array<int, 4> seen{};
  net::run(net, [&](made_up_network& on) { return with_houses(on, server, seen); });
  CHECK(seen == std::array<int, 4>{3, 2, 3, 2});
  CHECK_EQ(server.connections, 4u);
}

TEST_CASE("postgres: many statements at once share the connections, each with its own answer") {
  run([](place& here) -> task<void> {
    std::vector<std::string> names(300);
    co_await exec::with_scope([&](exec::open_scope& scope) {
      for (std::int64_t id = 0; id < 300; ++id)
        scope.start(ask_for(here, id, names));
    });
    for (std::size_t id = 0; id < names.size(); ++id)
      CHECK_EQ(names[id], "lamp " + std::to_string(id));
    CHECK(here.server.connections <= 4);
    CHECK_EQ(here.shop.stats().opened, here.server.connections);
  });
}

TEST_CASE("postgres: a transaction asks nothing before its first statement, and keeps all") {
  run([](place& here) -> task<void> {
    (void)co_await here.shop.one<std::int64_t>(count_products);
    {
      auto first = co_await here.shop.begin(); // from here on there are two connections
    }
    const std::size_t before = here.server.writes;
    auto buy = co_await here.shop.begin();
    CHECK_EQ(here.server.writes, before);
    const auto order = co_await buy.one<std::int64_t>(add_order, std::int64_t{5});
    CHECK_EQ(*order, 1005);
    CHECK_EQ(here.shop.stats().lent, 1u);
    co_await vtr::when_all(buy.execute(take_one, std::int64_t{1}), buy.commit());
    CHECK_EQ(here.shop.stats().lent, 0u);
    const std::vector<std::string> wanted{count_products, "begin isolation level read committed",
                                          add_order, take_one, "commit"};
    CHECK(here.knows.log == wanted);
    CHECK_EQ(here.shop.stats().behind, 0u); // nobody else's answer was owed
  });
}

static task<void> takes_twice(place& here) {
  auto buy = co_await here.shop.begin();
  co_await vtr::when_all(buy.execute(take_one, std::int64_t{1}),
                         buy.execute(take_one, std::int64_t{2}), buy.commit());
}

TEST_CASE("postgres: a transaction counts once behind the one whose COMMIT is not answered") {
  run(
      [](place& here) -> task<void> {
        (void)co_await here.shop.one<std::int64_t>(count_products);
        co_await vtr::when_all(takes_twice(here), takes_twice(here));
        CHECK_EQ(times(here, "commit"), 2u);
        CHECK_EQ(here.shop.stats().behind, 1u);
      },
      {.connections = 1});
}

TEST_CASE("postgres: the isolation that was asked for goes with the first statement") {
  run([](place& here) -> task<void> {
    for (const auto how :
         {postgres::isolation::repeatable_read, postgres::isolation::serializable}) {
      auto one = co_await here.shop.begin(how);
      (void)co_await one.execute(take_one, std::int64_t{1});
      co_await one.commit();
    }
    CHECK_EQ(times(here, "begin isolation level repeatable read"), 1u);
    CHECK_EQ(times(here, "begin isolation level serializable"), 1u);
  });
}

TEST_CASE("postgres: a transaction that ends without a commit is undone") {
  run([](place& here) -> task<void> {
    {
      auto forgotten = co_await here.shop.begin();
      (void)co_await forgotten.execute(take_one, std::int64_t{1});
    }
    auto undone = co_await here.shop.begin();
    (void)co_await undone.execute(take_one, std::int64_t{2});
    co_await undone.rollback();
    {
      auto empty = co_await here.shop.begin(); // which the server never hears of
    }
    auto also_empty = co_await here.shop.begin();
    co_await also_empty.commit();
    (void)co_await here.shop.one<std::int64_t>(count_products);
    CHECK_EQ(times(here, "rollback"), 2u);
    CHECK_EQ(times(here, "commit"), 0u);
    CHECK_EQ(here.shop.stats().lent, 0u);
  });
}

TEST_CASE("postgres: a statement that the server refuses is one of the errors by name") {
  run([](place& here) -> task<void> {
    CHECK(co_await error_of(here.shop.one<std::int64_t>(add_order, std::int64_t{-1})) ==
          error::missing_reference);
    CHECK(co_await error_of(here.shop.execute(take_one, std::int64_t{-1})) == error::check_failed);
    // The connection goes on.
    const auto count = co_await here.shop.one<std::int64_t>(count_products);
    CHECK_EQ(*count, 3);
    CHECK_EQ(here.server.connections, 1u);
    CHECK(co_await error_of(here.shop.one<product>(all_products)) == error::too_many_rows);
  });
}

TEST_CASE("postgres: nothing of a transaction is kept when one of its statements fails") {
  run([](place& here) -> task<void> {
    auto buy = co_await here.shop.begin();
    CHECK(co_await error_of(buy.execute(take_one, std::int64_t{-1})) == error::check_failed);
    CHECK(co_await error_of(buy.execute(take_one, std::int64_t{1})) == error::transaction_failed);
    CHECK(co_await error_of(buy.commit()) == error::transaction_failed);
    CHECK_EQ(times(here, "rollback"), 0u); // it is still on its way

    // Its COMMIT was behind it already.
    auto quick = co_await here.shop.begin();
    std::optional<error> placed, kept;
    co_await exec::with_scope([&](exec::open_scope& scope) {
      const auto note = [](std::optional<error>& out, auto call) -> task<void> {
        out = co_await error_of(std::move(call));
      };
      scope.start(note(placed, quick.execute(take_one, std::int64_t{-1})));
      scope.start(note(kept, quick.commit()));
    });
    CHECK(placed == error::check_failed);
    CHECK(kept == error::transaction_failed);
    CHECK_EQ(times(here, "commit"), 1u);
    CHECK_EQ(times(here, "rollback"), 1u);
  });
}

TEST_CASE("postgres: rows of no use after a write are told as a write that was kept") {
  run([](place& here) -> task<void> {
    struct wrong {
      std::int64_t number;
    };
    CHECK(co_await error_of(here.shop.one<wrong>(add_order, std::int64_t{1})) ==
          error::kept_unread);
    CHECK(co_await error_of(here.shop.one<wrong>(count_products)) == error::unlike_struct);
    // In a transaction nothing is kept yet, and nothing will be.
    auto buy = co_await here.shop.begin();
    CHECK(co_await error_of(buy.one<wrong>(add_order, std::int64_t{1})) == error::unlike_struct);
    CHECK(co_await error_of(buy.commit()) == error::transaction_failed);
    CHECK_EQ(times(here, "commit"), 0u);
  });
}

TEST_CASE("postgres: rows that do not fit end a transaction, unless its commit has gone") {
  run([](place& here) -> task<void> {
    struct wrong {
      std::int64_t number;
    };
    auto reads = co_await here.shop.begin();
    CHECK(co_await error_of(reads.one<wrong>(count_products)) == error::unlike_struct);
    CHECK(co_await error_of(reads.commit()) == error::transaction_failed);
    auto quick = co_await here.shop.begin();
    std::optional<error> placed, kept;
    const auto note = [](std::optional<error>& out, auto call) -> task<void> {
      out = co_await error_of(std::move(call));
    };
    co_await vtr::when_all(note(placed, quick.one<wrong>(add_order, std::int64_t{1})),
                           note(kept, quick.commit()));
    CHECK(placed == error::kept_unread);
    CHECK(kept == std::nullopt);
    CHECK_EQ(times(here, "commit"), 1u);
  });
}

TEST_CASE("postgres: a text made at run time is checked when it is used") {
  run([](place& here) -> task<void> {
    const std::string text = "select id, name from products where id = $1";
    const auto found =
        co_await here.shop.one<product>(postgres::made_at_run_time(text), std::int64_t{4});
    CHECK_EQ(found->name, "lamp 4");
    CHECK(co_await error_of(here.shop.execute(postgres::made_at_run_time("begin"))) ==
          error::wrong_statement);
    // In a transaction it is missing, so the others are not kept without it.
    auto buy = co_await here.shop.begin();
    (void)co_await buy.execute(take_one, std::int64_t{1});
    CHECK(co_await error_of(buy.execute(postgres::made_at_run_time("commit"))) ==
          error::wrong_statement);
    CHECK(co_await error_of(buy.commit()) == error::transaction_failed);
  });
}

TEST_CASE("postgres: it signs in with a password, and not with another") {
  made_up_database knows;
  knows.password = "open sesame";
  run(
      [](place& here) -> task<void> {
        const auto count = co_await here.shop.one<std::int64_t>(count_products);
        CHECK_EQ(*count, 3);
      },
      {.password = "open sesame"}, knows);
  run(
      [](place& here) -> task<void> {
        CHECK(co_await error_of(here.shop.one<std::int64_t>(count_products)) ==
              error::wrong_password);
      },
      {.password = "sesame"}, knows);
}

TEST_CASE("postgres: a config that cannot be is refused") {
  made_up_network net;
  const auto made_with = [&](const postgres::database_config& how) {
    try {
      const postgres::database shop(net, how);
    } catch (const invalid_argument& thrown) {
      return thrown.is(error::bad_config) ? 1 : thrown.is(error::bad_address) ? 2 : 3;
    }
    return 0;
  };
  CHECK_EQ(made_with({.address = "a@b/c"}), 0);
  CHECK_EQ(made_with({.address = "a@b/c", .connections = 0}), 1);
  CHECK_EQ(made_with({.address = "a@b/c", .within = 0_s}), 1);
  for (const char* const wrong :
       {"", "a@b", "b/c", "@b/c", "a@/c", "a@b/", "a@b:/c", "a@b:0/c", "a@b:65536/c", "a@b:70968/c",
        "a@b:5x/c", "a@[::1/c", "a@[::1]5/c"})
    CHECK_EQ(made_with({.address = wrong}), 2);
}

TEST_CASE("postgres: the cores share the connections, and are never more than configured") {
  // What a network says of its cores (net.core()), and its console.
  struct cores {
    std::size_t index, all;
    std::string* told;
    const cores& core() const { return *this; }
    std::size_t count() const { return all; }
    bool first() const { return index == 0; }
    std::size_t share_of(std::size_t whole) const {
      return std::max<std::size_t>(1, whole / all + (index < whole % all ? 1 : 0));
    }
    void tell(std::string_view line) const { *told += std::string(line) + "\n"; }
  };
  std::string told;
  // 99 for a core that is refused.
  const auto shares = [&](std::size_t all, std::optional<std::uint32_t> connections) {
    std::vector<std::uint32_t> out;
    for (std::size_t index = 0; index < all; ++index) {
      try {
        out.push_back(postgres::detail::share_of(cores{index, all, &told}, connections));
      } catch (const invalid_argument& thrown) {
        out.push_back(thrown.is(error::fewer_than_cores) ? 99 : 0);
      }
    }
    return out;
  };
  using parts = std::vector<std::uint32_t>;
  CHECK(shares(1, 1) == parts{1});
  CHECK(shares(3, 7) == parts{3, 2, 2});
  CHECK(shares(2, 0) == parts{0, 0}); // and the pool refuses none at all
  // Nobody said a number.
  CHECK(shares(1, std::nullopt) == parts{16});
  CHECK(shares(3, std::nullopt) == parts{6, 5, 5});
  CHECK(shares(32, std::nullopt) == parts(32, 2));
  CHECK_EQ(told, "");
  CHECK(shares(3, 5) == parts{2, 2, 1});
  CHECK_EQ(told, "postgres: .connections = 5 for 3 cores: a core with one lets every other "
                 "statement wait while a transaction is open. Better are at least 6\n");
  told.clear();
  CHECK(shares(4, 4) == parts{1, 1, 1, 1});
  CHECK(told.ends_with("at least 8\n"));
  told.clear();
  CHECK(shares(4, 3) == parts{99, 99, 99, 99});
  CHECK_EQ(told, "postgres: .connections = 3 for 4 cores, and each needs one: configure at least "
                 "4, or run on at most 3\n");
  // The longest that there can be has its room.
  std::array<char, postgres::detail::few_for_most> room;
  constexpr auto most = std::numeric_limits<std::uint32_t>::max();
  CHECK(postgres::detail::few_for(room, most, most).size() < room.size());
}

TEST_CASE("postgres: a commit that nobody awaits ends the program") {
  const auto [panicked, text] = testing::panics_with([] {
    run([](place& here) -> task<void> {
      auto buy = co_await here.shop.begin();
      (void)co_await buy.execute(take_one, std::int64_t{1});
      (void)buy.commit();
    });
  });
  CHECK(panicked);
  CHECK(text.find("commit() was called and not awaited") != std::string::npos);
}

TEST_CASE("postgres: a transaction is not used after its end, nor when it was moved from") {
  const auto after_commit = testing::panics_with([] {
    run([](place& here) -> task<void> {
      auto buy = co_await here.shop.begin();
      (void)co_await buy.execute(take_one, std::int64_t{1});
      co_await buy.commit();
      (void)co_await buy.execute(take_one, std::int64_t{1});
    });
  });
  CHECK(after_commit.first);
  CHECK(after_commit.second.find("used after its commit()") != std::string::npos);
  const auto after_move = testing::panics_with([] {
    run([](place& here) -> task<void> {
      auto buy = co_await here.shop.begin();
      auto other = std::move(buy);
      (void)co_await buy.execute(take_one, std::int64_t{1}); // NOLINT(bugprone-use-after-move)
    });
  });
  CHECK(after_move.first);
  CHECK(after_move.second.find("moved from") != std::string::npos);
}

TEST_CASE("postgres: a transaction that outlives its database ends the program") {
  const auto [panicked, text] = testing::panics_with([] {
    run([](place& here) -> task<void> {
      std::optional<postgres::transaction> late;
      {
        const std::string address = here.server.address();
        postgres::database shop(here.net, {.address = address});
        late.emplace(co_await shop.begin());
      }
    });
  });
  CHECK(panicked);
  CHECK(text.find("a transaction outlives its database") != std::string::npos);
}
