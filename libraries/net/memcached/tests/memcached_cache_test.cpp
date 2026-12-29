// A cache whose server is well: what is filled, found and removed, how it is sent, and what the
// program can do wrong.
#include "world.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>
#include <vtr/core/failure.hpp>
#include <vtr/memcached/testing/beside.hpp>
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
// As the program that a made-up server runs beside, which has its cache no longer than that.
task<std::vector<memcached::found>> hundred_values(made_up_network&, cache& kept,
                                                   server_type& server) {
  std::vector<memcached::found> all;
  for (int i = 0; i < 100; ++i) {
    const std::string key = std::to_string(i);
    server.entries[key] = {.value = std::string(500, static_cast<char>('a' + i % 26))};
    auto got = co_await kept.get(key);
    REQUIRE(got);
    all.push_back(std::move(got));
  }
  co_return all;
}

} // namespace

TEST_CASE("memcached: a value that was filled in is found until it is removed") {
  const auto told = run([](place& here) -> task<void> {
    CHECK(co_await puts(here.kept, "lamp", "blue", until_evicted));
    CHECK_EQ(co_await text_of(here.kept, "lamp"), "blue");
    CHECK(co_await drops(here.kept, "lamp"));
    CHECK(co_await puts(here.kept, "lamp", "red", until_evicted));
    CHECK_EQ(co_await text_of(here.kept, "lamp"), "red");
    CHECK(co_await drops(here.kept, "lamp"));
    CHECK(co_await drops(here.kept, "lamp")); // it is not there, as was asked for
    co_await here.kept.remove_surely("lamp");
    CHECK(here.server.entries.empty());
    CHECK_EQ(here.server.connections, 1U);
    const auto stats = here.kept.stats();
    CHECK(stats.connected);
    CHECK_EQ(stats.opened, 1U);
    CHECK_EQ(stats.calls, 10U);
    CHECK_EQ(stats.unanswered, 0U);
    CHECK_EQ(stats.refused, 0U);
    CHECK_EQ(stats.overtaken, 0U);
    CHECK_EQ(stats.behind, 0U);
    CHECK_EQ(stats.waited, 1U);
    CHECK(stats.last_trouble == trouble::none);
  });
  CHECK(told.empty());
}

TEST_CASE("memcached: only who was told first that there is none fills") {
  run([](place& here) -> task<void> {
    const auto first = co_await here.kept.get("lamp");
    const auto second = co_await here.kept.get("lamp");
    CHECK(!first);
    CHECK(!second);
    const std::size_t before = here.server.log.size();
    CHECK(!co_await here.kept.fill(second, "of the second", 1_min));
    CHECK_EQ(here.server.log.size(), before); // it had nothing to send
    CHECK(co_await here.kept.fill(first, "of the first", 1_min));
    CHECK_EQ(co_await text_of(here.kept, "lamp"), "of the first");
    const std::size_t filled = here.server.log.size();
    CHECK(!co_await here.kept.fill(first, "again", 1_min)); // the right is used up
    CHECK_EQ(here.server.log.size(), filled);
    CHECK_EQ(co_await text_of(here.kept, "lamp"), "of the first");
    CHECK_EQ(here.kept.stats().overtaken, 0U);
    CHECK_EQ(here.kept.stats().refused, 0U);
  });
}

TEST_CASE("memcached: a value that was found is nothing to fill") {
  run([](place& here) -> task<void> {
    here.server.entries["lamp"] = {.value = "blue"};
    const auto got = co_await here.kept.get("lamp");
    REQUIRE(got);
    CHECK(!co_await here.kept.fill(got, "red", 1_min));
    CHECK_EQ(here.server.log.size(), 1U);
    CHECK_EQ(here.kept.stats().calls, 1U);
  });
}

TEST_CASE("memcached: what is only looked for leaves nothing with the server, and is not filled") {
  run([](place& here) -> task<void> {
    const auto none = co_await here.kept.find("made-up");
    CHECK(!none);
    CHECK(here.server.entries.empty());
    CHECK_EQ(here.server.log[0], "mg made-up k v O1");
    CHECK(co_await puts(here.kept, "lamp", "blue", 1_min));
    const auto got = co_await here.kept.find("lamp");
    REQUIRE(got);
    CHECK_EQ(got.text(), "blue");
    CHECK(co_await is_bad_key(here.kept.find("a b")));
    const auto fills = [](auto& to, const auto& what) {
      return requires { to.fill(what, "v", 1_s); };
    };
    CHECK(!fills(here.kept, none));
    const auto place = co_await here.kept.get("shade");
    CHECK(fills(here.kept, place));
  });
}

TEST_CASE("memcached: a removal ends the right to fill, also of who asked before it") {
  run([](place& here) -> task<void> {
    const auto before = co_await here.kept.get("lamp");
    CHECK(co_await drops(here.kept, "lamp"));
    CHECK(!co_await here.kept.fill(before, "old", 1_min));
    CHECK(here.server.entries.empty());
    // Nor does it take the place of one that asked behind the removal.
    const auto another = co_await here.kept.get("lamp");
    CHECK(co_await drops(here.kept, "lamp"));
    const auto behind = co_await here.kept.get("lamp");
    CHECK(!co_await here.kept.fill(another, "old", 1_min));
    CHECK(co_await here.kept.fill(behind, "new", 1_min));
    CHECK_EQ(co_await text_of(here.kept, "lamp"), "new");
    CHECK_EQ(here.kept.stats().overtaken, 2U);
  });
}

TEST_CASE("memcached: a place that goes unused is the next one's, and nothing else goes with it") {
  run([](place& here) -> task<void> {
    // Nothing to fill in, as when the database has none either, or threw.
    {
      const auto none = co_await here.kept.get("lamp");
    }
    CHECK(co_await puts(here.kept, "lamp", "red", 1_min));
    CHECK_EQ(here.server.log[1], "md lamp C1 O2");
    // Behind a removal the place, or the value, is another one's, and stays.
    std::optional old(co_await here.kept.get("shade"));
    CHECK(co_await drops(here.kept, "shade"));
    const auto next = co_await here.kept.get("shade");
    old.reset();
    (void)co_await here.wait(1_ms);
    CHECK(co_await here.kept.fill(next, "white", 1_min));
    old.emplace(co_await here.kept.get("bulb"));
    CHECK(co_await drops(here.kept, "bulb"));
    CHECK(co_await puts(here.kept, "bulb", "warm", 1_min));
    old.reset();
    (void)co_await here.wait(1_ms);
    CHECK_EQ(co_await text_of(here.kept, "bulb"), "warm");
    CHECK_EQ(co_await text_of(here.kept, "shade"), "white");
    CHECK_EQ(here.server.connections, 1U);
    CHECK_EQ(here.kept.stats().unanswered, 0U);
  });
}

TEST_CASE("memcached: a place moves with who has it, and is given back once") {
  run([](place& here) -> task<void> {
    std::vector<memcached::fillable> all;
    for (int i = 0; i < 20; ++i) // which moves them, too
      all.push_back(co_await here.kept.get(std::to_string(i)));
    CHECK_EQ(here.server.log.size(), 20U);
    all[0] = std::move(all[1]);
    (void)co_await here.wait(1_ms);
    CHECK_EQ(here.server.log.size(), 21U);
    CHECK(here.server.log.back().starts_with("md 0 C1 "));
    CHECK(co_await here.kept.fill(all[0], "of 1", 1_min));
    CHECK(!co_await here.kept.fill(all[1], "of none", 1_min));
    all.clear();
    (void)co_await here.wait(1_ms);
    CHECK_EQ(here.server.log.size(), 22U + 18U);
    CHECK_EQ(here.server.entries.size(), 1U);
  });
}

TEST_CASE("memcached: a place may outlive its cache, and is nothing to the next one there") {
  run([](place& here) -> task<void> {
    const std::string address = here.server.address();
    std::optional<cache> other;
    other.emplace(here.net, memcached::cache_config{.address = address});
    const auto old = co_await other->get("lamp");
    other.reset();
    other.emplace(here.net, memcached::cache_config{.address = address}); // at the same address
    CHECK_EQ(co_await text_of(*other, "warm"), "none");
    CHECK(!co_await other->fill(old, "old", 1_min));
    CHECK(here.server.find("lamp") == nullptr);
    CHECK_EQ(other->stats().unanswered, 1U);
  });
}

TEST_CASE("memcached: a place that nobody filled for ten seconds is somebody else's") {
  run([](place& here) -> task<void> {
    const auto slow = co_await here.kept.get("lamp");
    (void)co_await here.wait(9_s);
    const auto too_early = co_await here.kept.get("lamp");
    CHECK(!co_await here.kept.fill(too_early, "nobody's", 1_min));
    (void)co_await here.wait(1_s);
    const auto next = co_await here.kept.get("lamp");
    CHECK(!co_await here.kept.fill(slow, "late", 1_min));
    CHECK(co_await here.kept.fill(next, "in time", 1_min));
    CHECK_EQ(co_await text_of(here.kept, "lamp"), "in time");
  });
}

TEST_CASE("memcached: a value is any bytes, and an empty one is not none") {
  run([](place& here) -> task<void> {
    CHECK(co_await puts(here.kept, "a", "", until_evicted));
    const auto empty = co_await here.kept.get("a");
    REQUIRE(empty);
    CHECK(empty.text().empty());
    std::array<std::byte, 256> all;
    for (std::size_t i = 0; i < all.size(); ++i)
      all[i] = static_cast<std::byte>(i);
    CHECK(co_await puts(here.kept, "b", std::span<const std::byte>(all), until_evicted));
    const auto got = co_await here.kept.get("b");
    REQUIRE(got);
    CHECK(std::ranges::equal(got.bytes(), all));
  });
}

TEST_CASE("memcached: a time goes in whole seconds, and none of them is lost") {
  run([](place& here) -> task<void> {
    std::vector<std::string> sent;
    for (const memcached::keep_time time : std::initializer_list<memcached::keep_time>{
             300_s, time::nanoseconds(1), time::milliseconds(1001), until_evicted,
             time::hours(24 * 30), time::hours(24 * 31), time::duration::max()}) {
      CHECK(co_await puts(here.kept, "a", "v", time));
      const std::string& line = here.server.log.back(); // ms a 1 C.. T.. O..
      const std::size_t from = line.find(' ', line.find('C')) + 1;
      sent.push_back(line.substr(from, line.find('O') - from));
      CHECK(co_await drops(here.kept, "a"));
    }
    const std::vector<std::string> want{"T300 ",     "T1 ",       "T2 ",      "",
                                        "T2592000 ", "T2592000 ", "T2592000 "};
    CHECK(sent == want);
  });
}

TEST_CASE("memcached: a value whose time is over, or that is too large, is not sent") {
  run(
      [](place& here) -> task<void> {
        const std::string fits(1000, 'v');
        const std::string more(1001, 'v');
        for (const auto time : {time::duration::zero(), time::seconds(-1), time::duration::min()})
          CHECK(!co_await puts(here.kept, "a", fits, time));
        CHECK_EQ(here.kept.stats().refused, 0U);
        CHECK(!co_await puts(here.kept, "a", more, 10_s));
        CHECK_EQ(here.kept.stats().refused, 1U);
        CHECK(co_await puts(here.kept, "a", fits, 10_s)); // each place was given back
        CHECK_EQ(co_await text_of(here.kept, "a"), fits);
        const auto fills = [](const std::string& line) { return line.starts_with("ms"); };
        CHECK_EQ(std::ranges::count_if(here.server.log, fills), 1);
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
        CHECK(!co_await puts(here.kept, "big", "v", 1_s)); // it is there, so nobody fills it
        CHECK_EQ(co_await text_of(here.kept, "small"), "s");
        CHECK_EQ(here.server.connections, 1U);
        CHECK_EQ(here.kept.stats().refused, 2U);
      },
      {.largest_value = 1000});
}

TEST_CASE("memcached: a value of the largest size comes back as it was, in pieces of any size") {
  run([](place& here) -> task<void> {
    std::string value(1024 * 1024, '?');
    for (std::size_t i = 0; i < value.size(); ++i)
      value[i] = static_cast<char>(i * 7 + i / 251);
    CHECK(co_await puts(here.kept, "a", value, 10_s));
    for (const std::size_t piece : {65536U, 4095U}) {
      here.server.piece = piece;
      const auto got = co_await here.kept.get("a");
      REQUIRE(got);
      CHECK(got.text() == value);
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
    auto all = co_await memcached::testing::beside(hundred_values)(on);
    for (std::size_t i = 0; i < all.size(); ++i)
      CHECK(all[i].text() == std::string(500, static_cast<char>('a' + i % 26)));
    memcached::found moved = std::move(all[0]);
    CHECK_EQ(moved.text().size(), 500U);
    CHECK(!all[0]);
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
      CHECK(co_await is_bad_key(here.kept.remove(key)));
      bool refused = false;
      try {
        co_await here.kept.remove_surely(key);
      } catch (const invalid_argument& thrown) {
        refused = thrown.is(error::bad_key);
      }
      CHECK(refused);
    }
    CHECK_EQ(co_await text_of(here.kept, "a"), "none");
    CHECK_EQ(here.server.log.size(), before + 1);
  });
}

TEST_CASE("memcached: a key made on the spot is good, however late its call runs") {
  run([](place& here) -> task<void> {
    const std::string part(60, 'k'); // too long for a string that holds its letters itself
    here.server.entries["one:" + part] = {.value = "1"};
    auto got = here.kept.get("one:" + part);
    auto gone = here.kept.remove("one:" + part);
    const std::string over_it(64, 'x');
    const auto found = co_await std::move(got);
    CHECK(found);
    CHECK(co_await std::move(gone) == memcached::removal::gone);
    CHECK_EQ(here.server.log[0], "mg one:" + part + " k v c N10 O1");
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
  CHECK(text.contains("memcached: a call to it is still there"));
}

TEST_CASE("memcached: a cache that goes before a call to it has begun does so, too") {
  const auto [panicked, text] = vtr::testing::panics_with([] {
    run([](place& here) -> task<void> {
      std::optional<task<memcached::fillable>> later;
      {
        const std::string address = here.server.address();
        cache other(here.net, {.address = address});
        later.emplace(other.get("a"));
      }
      (void)co_await std::move(*later);
    });
  });
  CHECK(panicked);
  CHECK(text.contains("memcached: a call to it is still there"));
}

TEST_CASE("memcached: to fill what another cache did not find ends the program with a line") {
  const auto [panicked, text] = vtr::testing::panics_with([] {
    run([](place& here) -> task<void> {
      const std::string address = here.server.address();
      cache other(here.net, {.address = address});
      const auto none = co_await other.get("a");
      (void)co_await here.kept.fill(none, "v", 1_s);
    });
  });
  CHECK(panicked);
  CHECK(text.contains("memcached: a fill for what the get of another cache did not find"));
}

TEST_CASE("memcached: to read the value of a get that found none ends it, too") {
  const auto [panicked, text] = vtr::testing::panics_with([] {
    run([](place& here) -> task<void> {
      const auto none = co_await here.kept.get("a");
      (void)none.text();
    });
  });
  CHECK(panicked);
  CHECK(text.contains("memcached: the value of a get that found none"));
}
