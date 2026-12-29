// What a program does with a database whose server is well (database.hpp).
#include "world.hpp"

#include <algorithm>
#include <array>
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
  });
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

TEST_CASE("postgres: each core has its part of the connections, and two at least") {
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
  const auto shares = [&](std::size_t all, std::uint32_t connections) {
    std::vector<std::uint32_t> out;
    for (std::size_t index = 0; index < all; ++index)
      out.push_back(postgres::detail::share_of(cores{index, all, &told}, connections));
    return out;
  };
  CHECK(shares(1, 1) == std::vector<std::uint32_t>{1});
  CHECK(shares(3, 7) == std::vector<std::uint32_t>{3, 2, 2});
  CHECK_EQ(told, "");
  CHECK(shares(3, 5) == std::vector<std::uint32_t>{2, 2, 2});
  CHECK_EQ(told, "postgres: 5 connections are too few for all cores, so there can be 6\n");
  told.clear();
  CHECK(shares(4, 2) == std::vector<std::uint32_t>{2, 2, 2, 2});
  CHECK_EQ(told, "postgres: 2 connections are too few for all cores, so there can be 8\n");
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
