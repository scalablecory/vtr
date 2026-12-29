// A cache whose server is well: what is kept, found and removed, how it is sent, and what the
// program can do wrong.
#include "world.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>
#include <vtr/core/failure.hpp>
#include <vtr/testing/panics.hpp>

namespace {

using namespace world;

// Whether making a cache with this throws `why`.
bool refuses(const memcached::cache_config& how, error why) {
  made_up_network net;
  try {
    const cache kept(net, how);
  } catch (const invalid_argument& thrown) {
    return thrown.is(why);
  }
  return false;
}
template <class T>
task<bool> is_bad_key(task<T> call) {
  try {
    (void)co_await std::move(call);
  } catch (const invalid_argument& thrown) {
    co_return thrown.is(error::bad_key);
  }
  co_return false;
}

} // namespace

TEST_CASE("memcached: a value that was set is found until it is removed") {
  const auto told = run([](place& here) -> task<void> {
    CHECK_EQ(co_await text_of(here.kept, "lamp"), "none");
    CHECK(co_await puts(here.kept, {.key = "lamp", .value = "blue", .keep_for = until_evicted}));
    CHECK_EQ(co_await text_of(here.kept, "lamp"), "blue");
    CHECK(co_await puts(here.kept, {.key = "lamp", .value = "red", .keep_for = until_evicted}));
    CHECK_EQ(co_await text_of(here.kept, "lamp"), "red");
    CHECK(co_await drops(here.kept, "lamp"));
    CHECK_EQ(co_await text_of(here.kept, "lamp"), "none");
    CHECK(co_await drops(here.kept, "lamp")); // it is not there, as was asked for
    CHECK_EQ(here.server.connections, 1U);
    const auto stats = here.kept.stats();
    CHECK(stats.connected);
    CHECK_EQ(stats.opened, 1U);
    CHECK_EQ(stats.calls, 8U);
    CHECK_EQ(stats.unanswered, 0U);
    CHECK_EQ(stats.refused, 0U);
    CHECK_EQ(stats.behind, 0U);
    CHECK_EQ(stats.waited, 1U);
    CHECK(stats.last_trouble == trouble::none);
  });
  CHECK(told.empty());
}

TEST_CASE("memcached: a value is any bytes, and an empty one is not none") {
  run([](place& here) -> task<void> {
    CHECK(co_await puts(here.kept, {.key = "a", .value = "", .keep_for = until_evicted}));
    const auto empty = co_await here.kept.get("a");
    REQUIRE(empty);
    CHECK(empty->text().empty());
    std::array<std::byte, 256> all;
    for (std::size_t i = 0; i < all.size(); ++i)
      all[i] = static_cast<std::byte>(i);
    CHECK(co_await puts(
        here.kept,
        {.key = "b", .value = std::span<const std::byte>(all), .keep_for = until_evicted}));
    const auto got = co_await here.kept.get("b");
    REQUIRE(got);
    CHECK(std::ranges::equal(got->bytes(), all));
  });
}

TEST_CASE("memcached: a time goes in whole seconds, and none of them is lost") {
  run([](place& here) -> task<void> {
    const auto keep = [&](memcached::keep_time time) {
      return puts(here.kept, {.key = "a", .value = "v", .keep_for = time});
    };
    CHECK(co_await keep(300_s));
    CHECK(co_await keep(time::nanoseconds(1)));
    CHECK(co_await keep(time::milliseconds(1001)));
    CHECK(co_await keep(until_evicted));
    CHECK(co_await keep(time::hours(24 * 30)));
    CHECK(co_await keep(time::hours(24 * 31)));
    CHECK(co_await keep(time::duration::max()));
    const std::vector<std::string> want{
        "ms a 1 T300 O1",     "ms a 1 T1 O2",       "ms a 1 T2 O3",      "ms a 1 O4",
        "ms a 1 T2592000 O5", "ms a 1 T2592000 O6", "ms a 1 T2592000 O7"};
    CHECK(here.server.log == want);
  });
}

TEST_CASE("memcached: a value whose time is over is not kept, nor the one before it") {
  run([](place& here) -> task<void> {
    for (const auto time : {time::duration::zero(), time::seconds(-1), time::duration::min()}) {
      CHECK(co_await puts(here.kept, {.key = "a", .value = "old", .keep_for = 10_s}));
      CHECK(co_await puts(here.kept, {.key = "a", .value = "new", .keep_for = time}));
      CHECK(here.server.entries.empty());
    }
    CHECK_EQ(here.kept.stats().refused, 0U);
  });
}

TEST_CASE("memcached: a value over the most is not sent, and the one before it goes") {
  run(
      [](place& here) -> task<void> {
        const std::string fits(1000, 'v');
        CHECK(co_await puts(here.kept, {.key = "a", .value = fits, .keep_for = 10_s}));
        CHECK_EQ(co_await text_of(here.kept, "a"), fits);
        const std::string more(1001, 'v');
        CHECK(!co_await puts(here.kept, {.key = "a", .value = more, .keep_for = 10_s}));
        CHECK(here.server.entries.empty());
        CHECK_EQ(here.server.log.back(), "md a O3");
        CHECK_EQ(here.kept.stats().refused, 1U);
      },
      {.largest_value = 1000});
}

TEST_CASE("memcached: a value that another program made too large is none, and the rest goes on") {
  run(
      [](place& here) -> task<void> {
        here.server.entries["big"] = {.value = std::string(100'000, 'v')};
        here.server.entries["small"] = {.value = "s"};
        std::string big, small;
        co_await vtr::when_all(note(big, here.kept, "big"), note(small, here.kept, "small"));
        CHECK_EQ(big, "none");
        CHECK_EQ(small, "s");
        CHECK_EQ(co_await text_of(here.kept, "small"), "s");
        CHECK_EQ(here.server.connections, 1U);
        CHECK_EQ(here.kept.stats().refused, 1U);
      },
      {.largest_value = 1000});
}

TEST_CASE("memcached: a value of the largest size comes back as it was, in pieces of any size") {
  run([](place& here) -> task<void> {
    std::string value(1024 * 1024, '?');
    for (std::size_t i = 0; i < value.size(); ++i)
      value[i] = static_cast<char>(i * 7 + i / 251);
    CHECK(co_await puts(here.kept, {.key = "a", .value = value, .keep_for = 10_s}));
    for (const std::size_t piece : {65536U, 4095U}) {
      here.server.piece = piece;
      const auto got = co_await here.kept.get("a");
      REQUIRE(got);
      CHECK(got->text() == value);
    }
  });
}

TEST_CASE("memcached: answers that come a byte at a time go to those who asked") {
  run([](place& here) -> task<void> {
    here.server.piece = 1;
    here.server.entries["a"] = {.value = "first\r\n"};
    here.server.entries["b"] = {.value = "second"};
    std::string a, b, none;
    co_await vtr::when_all(note(a, here.kept, "a"), note(none, here.kept, "c"),
                           note(b, here.kept, "b"));
    CHECK_EQ(a, "first\r\n");
    CHECK_EQ(b, "second");
    CHECK_EQ(none, "none");
  });
}

TEST_CASE("memcached: what is asked in one turn leaves in one write, and waits once") {
  run([](place& here) -> task<void> {
    CHECK_EQ(co_await text_of(here.kept, "warm"), "none");
    here.server.entries["a"] = {.value = "1"};
    const std::size_t before = here.server.writes;
    std::string a, b, c;
    co_await vtr::when_all(note(a, here.kept, "a"), note(b, here.kept, "b"),
                           note(c, here.kept, "a"));
    CHECK_EQ(a + b + c, "1none1");
    CHECK_EQ(here.server.writes - before, 1U);
    CHECK_EQ(here.kept.stats().behind, 2U);
    CHECK_EQ(here.kept.stats().waited, 1U);
  });
}

TEST_CASE("memcached: values stay good while more come, and when their cache is gone") {
  made_up_network net;
  net::run(net, [](made_up_network& on) -> task<void> {
    server_type server(on);
    std::vector<memcached::found> all;
    co_await exec::with_scope([&](exec::open_scope& scope) -> task<void> {
      scope.start(server.serve(scope));
      const std::string address = server.address();
      {
        cache kept(on, {.address = address});
        for (int i = 0; i < 100; ++i) {
          const std::string key = std::to_string(i);
          server.entries[key] = {.value = std::string(500, static_cast<char>('a' + i % 26))};
          auto got = co_await kept.get(key);
          REQUIRE(got);
          all.push_back(std::move(*got));
        }
      }
      scope.cancel();
    });
    for (std::size_t i = 0; i < all.size(); ++i)
      CHECK(all[i].text() == std::string(500, static_cast<char>('a' + i % 26)));
    memcached::found moved = std::move(all[0]);
    CHECK_EQ(moved.text().size(), 500U);
    all[0] = std::move(all[1]);
    CHECK_EQ(all[0].text().front(), 'b');
  });
}

TEST_CASE("memcached: a key that would be more than one word is refused, and nothing is sent") {
  run([](place& here) -> task<void> {
    const std::string longest(250, 'k');
    CHECK_EQ(co_await text_of(here.kept, longest), "none");
    const std::size_t before = here.server.log.size();
    for (const std::string& key : {std::string(), std::string("a b"), std::string("a\r\nflush_all"),
                                   std::string(251, 'k'), std::string("a\0b", 3)}) {
      CHECK(co_await is_bad_key(here.kept.get(key)));
      CHECK(co_await is_bad_key(here.kept.set({.key = key, .value = "v", .keep_for = 1_s})));
      CHECK(co_await is_bad_key(here.kept.remove(key)));
    }
    CHECK_EQ(co_await text_of(here.kept, "a"), "none");
    CHECK_EQ(here.server.log.size(), before + 1);
  });
}

TEST_CASE("memcached: a key made on the spot is good, however late its call runs") {
  run([](place& here) -> task<void> {
    const std::string part(60, 'k'); // too long for a string that holds its letters itself
    auto put = here.kept.set({.key = "one:" + part, .value = "1", .keep_for = until_evicted});
    auto got = here.kept.get("one:" + part);
    auto gone = here.kept.remove("one:" + part);
    const std::string over_it(64, 'x');
    CHECK(co_await std::move(put) == memcached::change::done);
    CHECK_EQ((co_await std::move(got)).has_value(), true);
    CHECK(co_await std::move(gone) == memcached::change::done);
    CHECK_EQ(here.server.log[1], "mg one:" + part + " v O2");
    CHECK(here.server.entries.empty());
  });
}

TEST_CASE("memcached: a value that nobody would hold does not compile") {
  using memcached::value_view;
  CHECK(!std::is_constructible_v<value_view, std::string>);
  CHECK(!std::is_constructible_v<value_view, const std::string>);
  CHECK(std::is_constructible_v<value_view, std::string&>);
  CHECK(std::is_constructible_v<value_view, const std::string&>);
  CHECK(std::is_constructible_v<value_view, std::string_view>);
  CHECK(std::is_constructible_v<value_view, const char*>);
}

TEST_CASE("memcached: an address is a host with or without a port") {
  const auto told = [](std::string_view address) {
    const auto where = memcached::detail::place_of(address);
    return where ? std::string(where->host()) + " " + std::to_string(where->port) : "none";
  };
  CHECK_EQ(told("cache.example"), "cache.example 11211");
  CHECK_EQ(told("127.0.0.1:1"), "127.0.0.1 1");
  CHECK_EQ(told("[::1]"), "::1 11211");
  CHECK_EQ(told("[::1]:65535"), "::1 65535");
  CHECK_EQ(told(std::string(253, 'h')), std::string(253, 'h') + " 11211");
  for (const std::string_view bad : {"", ":11211", "h:", "h:0", "h:65536", "h:12x", "::1", "[::1",
                                     "[::1]11211", "[]:1", "tcp://h", "me@h", "a b", "h\n"})
    CHECK_EQ(told(bad), "none");
  CHECK_EQ(told(std::string(254, 'h')), "none");
}

TEST_CASE("memcached: a cache without an address, a time or a size is refused") {
  CHECK(refuses({}, error::bad_address));
  CHECK(refuses({.address = "h", .within = {}}, error::bad_config));
  CHECK(refuses({.address = "h", .largest_value = 0}, error::bad_config));
  CHECK(refuses({.address = "h", .largest_value = (std::size_t{1} << 30) + 1}, error::bad_config));
  CHECK(!refuses({.address = "h", .largest_value = std::size_t{1} << 30}, error::bad_address));
}

TEST_CASE("memcached: a cache that goes while a call waits ends the program with a line") {
  const auto [panicked, text] = vtr::testing::panics_with([] {
    run([](place& here) -> task<void> {
      here.server.silent = true;
      std::string out;
      {
        const std::string address = here.server.address();
        cache other(here.net, {.address = address});
        here.scope.start(note(out, other, "a"));
        (void)co_await here.wait(10_ms);
      }
    });
  });
  CHECK(panicked);
  CHECK(text.contains("memcached: a call still waits"));
}
