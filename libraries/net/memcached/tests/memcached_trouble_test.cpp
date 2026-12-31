// A cache whose server is away, late, silent, full, or no memcached; and callers that leave.
#include "world.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/core/failure.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/io/testing/scripted_stream.hpp>

namespace {

using namespace world;

// How long a call takes.
task<time::duration> time_of(place& here, std::string& out, std::string_view key) {
  const time::instant from = here.now();
  out = co_await text_of(here.kept, key);
  co_return here.now() - from;
}
task<void> stop_after(place& here, time::duration time, io::cancel_source& stop) {
  (void)co_await here.wait(time);
  stop.request_cancel();
}
task<void> hang_up_soon(place& here) {
  (void)co_await here.wait(1_ms);
  here.server.hang_up();
}
// Whether it throws that this was not confirmed.
task<bool> fails_surely(cache& from, std::string_view key) {
  try {
    co_await from.remove_surely(key);
  } catch (const connection_failure& thrown) {
    co_return thrown.is(error::not_confirmed);
  }
  co_return false;
}
// The second call opens a connection that the cache then leaves behind.
task<void> ask_silence_twice(made_up_network& net, server_type& server, exec::open_scope& scope) {
  scope.start(server.serve(scope));
  const std::string address = server.address();
  const cache unused(net, {.address = address});
  {
    cache kept(net, {.address = address, .within = 100_ms});
    CHECK_EQ(co_await text_of(kept, "a"), "none");
    (void)co_await net.loop().sleep_for(2_s);
    CHECK_EQ(co_await text_of(kept, "a"), "none");
  }
  scope.cancel();
}

} // namespace

TEST_CASE("memcached: a silent server costs a wait only those who ask when it falls silent") {
  const auto told = run([](place& here) -> task<void> {
    here.server.entries["a"] = {.value = "1"};
    CHECK_EQ(co_await text_of(here.kept, "a"), "1");
    here.server.silent = true;
    std::string text;
    const auto first = co_await time_of(here, text, "a");
    CHECK_EQ(text, "none");
    CHECK(first == 1_s);
    const time::instant from = here.now();
    CHECK(!co_await drops(here.kept, "a"));
    CHECK(here.now() == from);
    for (int i = 0; i < 100; ++i) { // ten seconds, with a new connection every three
      const auto later = co_await time_of(here, text, "a");
      CHECK_EQ(text, "none");
      CHECK(later == time::duration::zero());
      (void)co_await here.wait(100_ms);
    }
    CHECK(here.server.connections >= 3);
    CHECK(here.server.connections <= 5);
    CHECK_EQ(here.kept.stats().unanswered, 102U);
    CHECK(here.kept.stats().last_trouble == trouble::silent);
    CHECK(!here.kept.stats().connected);

    here.server.silent = false;
    here.server.hang_up();
    (void)co_await here.wait(3_s);
    CHECK_EQ(co_await text_of(here.kept, "a"), "none"); // which opens the connection
    (void)co_await here.wait(100_ms);
    CHECK_EQ(co_await text_of(here.kept, "a"), "1");
    CHECK_EQ(here.kept.stats().opened, 2U);
  });
  REQUIRE(told.size() == 2);
  CHECK(told[0].starts_with("memcached: ::1, port "));
  CHECK(told[0].ends_with(": the server says nothing. While that is so, nothing is found there and "
                          "nothing is kept."));
  CHECK_EQ(told[1], "memcached: the server answers again");
}

TEST_CASE(
    "memcached: ten calls of a page lose a second to a slow server, and 100 ms to a dead one") {
  run([](place& here) -> task<void> {
    const std::string address = here.server.address();
    cache usual(here.net, {.address = address});
    CHECK_EQ(co_await text_of(usual, "warm"), "none");
    here.server.entries["a"] = {.value = "1"};
    here.server.takes = 99_ms;
    time::instant from = here.now();
    for (int i = 0; i < 10; ++i)
      CHECK_EQ(co_await text_of(usual, "a"), "1");
    CHECK(here.now() - from >= 990_ms);
    CHECK(here.now() - from <= 1_s);
    here.server.silent = true;
    from = here.now();
    for (int i = 0; i < 10; ++i)
      CHECK_EQ(co_await text_of(usual, "a"), "none");
    CHECK(here.now() - from == 100_ms);
  });
}

TEST_CASE("memcached: a server that stood still for a moment goes on, on the same connection") {
  const auto told = run([](place& here) -> task<void> {
    CHECK_EQ(co_await text_of(here.kept, "warm"), "none");
    here.server.entries["a"] = {.value = "1"};
    here.server.still = true;
    std::string text;
    CHECK(co_await time_of(here, text, "a") == 1_s);
    (void)co_await here.wait(500_ms);
    // Nobody waits for it, and nothing more is sent there.
    CHECK(co_await time_of(here, text, "a") == time::duration::zero());
    CHECK_EQ(text, "none");
    here.server.still = false;
    (void)co_await here.wait(10_ms);
    CHECK_EQ(here.server.log.size(), 2U);
    CHECK_EQ(co_await text_of(here.kept, "a"), "1");
    CHECK_EQ(here.server.connections, 1U);
    CHECK_EQ(here.kept.stats().unanswered, 2U);
  });
  CHECK(told.empty());
}

TEST_CASE("memcached: a fill that cannot get away does not let others pile up behind it") {
  run([](place& here) -> task<void> {
    const std::string value(1024 * 1024, 'v');
    std::vector<memcached::fillable> places;
    for (int i = 0; i < 300; ++i)
      places.push_back(co_await here.kept.get(std::to_string(i)));
    here.server.still = true;
    const auto fill = [](place& at, const memcached::fillable& none, const std::string& with,
                         bool& kept) -> task<void> {
      kept = co_await at.kept.fill(none, with, 1_min);
    };
    bool first = true;
    here.scope.start(fill(here, places[0], value, first));
    (void)co_await here.wait(251_ms); // a quarter of the time of a call, and more
    const time::instant from = here.now();
    for (std::size_t i = 1; i < places.size(); ++i) {
      bool kept = true;
      co_await fill(here, places[i], value, kept);
      CHECK(!kept);
    }
    CHECK(here.now() == from);
    CHECK_EQ(here.kept.stats().unanswered, 299U);
    here.server.still = false;
    (void)co_await here.wait(1_s);
    CHECK(first); // that one had been sent
    // Behind the gets one fill, and each of the others gave its place back.
    CHECK_EQ(here.server.log.size(), 300U + 1U + 299U);
    CHECK_EQ(here.server.entries.size(), 1U);
  });
}

TEST_CASE("memcached: large values that are all filled in one turn do not pile up") {
  run([](place& here) -> task<void> {
    const std::string value(1024 * 1024, 'v');
    std::vector<memcached::fillable> places;
    for (int i = 0; i < 200; ++i)
      places.push_back(co_await here.kept.get(std::to_string(i)));
    std::size_t kept = 0;
    co_await exec::with_scope([&](exec::open_scope& scope) {
      for (const memcached::fillable& each : places)
        scope.start([](cache& to, const memcached::fillable& none, const std::string& with,
                       std::size_t& count) -> task<void> {
          const bool there = co_await to.fill(none, with, 1_min);
          count += there ? 1 : 0;
        }(here.kept, each, value, kept));
    });
    CHECK(kept >= 2);
    CHECK(kept <= 4);
    CHECK_EQ(here.kept.stats().unanswered, 200U - kept);
    CHECK_EQ(here.server.entries.size(), kept);
    CHECK_EQ(here.server.connections, 1U);
  });
}

TEST_CASE("memcached: whoever leaves before the answer keeps no place from the others") {
  run(
      [](place& here) -> task<void> {
        CHECK_EQ(co_await text_of(here.kept, "warm"), "none");
        // Late: the server gives it the place when nobody waits any more.
        here.server.takes = 130_ms;
        CHECK(!co_await here.kept.get("late"));
        here.server.takes = {};
        (void)co_await here.wait(100_ms);
        CHECK(co_await puts(here.kept, "late", "1", 1_min));
        // Stopped on the way.
        io::cancel_source stop;
        const auto ask = [](place& at, io::cancel_token until) -> task<void> {
          (void)co_await at.kept.get("stopped", until);
        };
        co_await vtr::when_all(ask(here, stop.token()), stop_after(here, 0_ms, stop));
        (void)co_await here.wait(10_ms);
        CHECK(co_await puts(here.kept, "stopped", "2", 1_min));
        // The fill was refused, or not answered.
        here.server.full = true;
        CHECK(!co_await puts(here.kept, "refused", "3", 1_min));
        here.server.full = false;
        CHECK(co_await puts(here.kept, "refused", "3", 1_min));
        CHECK_EQ(here.server.connections, 1U);
      },
      {.within = 100_ms});
}

TEST_CASE("memcached: the first sign-out behind an outage waits until the server answers") {
  run([](place& here) -> task<void> {
    CHECK(co_await puts(here.kept, "a", "1", until_evicted));
    here.server.silent = true;
    CHECK(co_await fails_surely(here.kept, "a"));
    (void)co_await here.wait(3_s);
    here.server.silent = false;
    CHECK(!here.kept.stats().connected);
    co_await here.kept.remove_surely("a"); // which opens the connection
    CHECK(here.server.find("a") == nullptr);
    CHECK_EQ(here.server.connections, 2U);
    // While the server is away it costs one wait and no more.
    here.server.silent = true;
    CHECK(co_await fails_surely(here.kept, "a"));
    (void)co_await here.wait(3_s);
    const time::instant from = here.now();
    CHECK(co_await fails_surely(here.kept, "a"));
    CHECK(here.now() - from == 1_s);
  });
}

TEST_CASE("memcached: a place on an earlier connection is not filled") {
  run([](place& here) -> task<void> {
    const auto before = co_await here.kept.get("a");
    here.server.hang_up();
    (void)co_await here.wait(10_ms);
    CHECK(!co_await here.kept.fill(before, "old", 1_min)); // while there is none
    CHECK_EQ(co_await text_of(here.kept, "b"), "none");    // which opens the next
    const std::size_t sent = here.server.log.size();
    CHECK(!co_await here.kept.fill(before, "old", 1_min));
    CHECK_EQ(here.server.log.size(), sent);
    CHECK_EQ(here.kept.stats().unanswered, 2U);
  });
}

TEST_CASE("memcached: a server that nobody can reach is asked once a second, and none waits") {
  const auto told = run([](place& here) -> task<void> {
    cache away(here.net, {.address = "[::1]:1"});
    for (int i = 0; i < 40; ++i) {
      CHECK_EQ(co_await text_of(away, "a"), "none");
      CHECK(!co_await puts(away, "a", "v", 1_s));
      CHECK(!co_await drops(away, "a"));
      CHECK(co_await fails_surely(away, "a"));
      (void)co_await here.wait(100_ms);
    }
    CHECK(away.stats().last_trouble == trouble::nobody_answers);
    CHECK_EQ(away.stats().opened, 0U);
    CHECK_EQ(away.stats().unanswered, 160U);
    CHECK_EQ(away.stats().waited, 4U); // the sure removals, for the connection of their second
  });
  REQUIRE(told.size() == 1);
  CHECK(told[0].starts_with("memcached: ::1, port 1: nobody answers there."));
}

TEST_CASE("memcached: a machine that takes no notice is given up after five seconds") {
  const auto told = run([](place& here) -> task<void> {
    here.net.add_host("cache.example");
    here.net.silence("cache.example");
    cache away(here.net, {.address = "cache.example"});
    const time::instant from = here.now();
    CHECK_EQ(co_await text_of(away, "a"), "none");
    CHECK(here.now() - from == 100_ms);
    (void)co_await here.wait(4800_ms);
    CHECK(here.net.told().empty());
    CHECK(away.stats().last_trouble == trouble::none);
    CHECK_EQ(co_await text_of(away, "a"), "none");
    CHECK(here.now() - from == 4900_ms); // the second did not wait
    (void)co_await here.wait(200_ms);
    CHECK(away.stats().last_trouble == trouble::nobody_answers);
  });
  REQUIRE(told.size() == 1);
  CHECK(told[0].contains("cache.example, port 11211: nobody answers there."));
}

TEST_CASE("memcached: a connection that was slow to open has its time from then on") {
  using memcached::detail::line;
  made_up_network net;
  net::run(net, [](made_up_network& on) -> task<void> {
    line* made = nullptr;
    const memcached::detail::network_calls calls{.net = &made,
                                                 .open = [](void* to, line& one) noexcept -> bool {
                                                   *static_cast<line**>(to) = &one;
                                                   return true;
                                                 },
                                                 .tell = nullptr};
    memcached::detail::keeper kept(on.loop(), calls, {.address = "h", .within = 100_ms});
    (void)co_await kept.find(memcached::detail::keeper::inside(kept), "a", {});
    (void)co_await on.loop().sleep_for(4_s);
    REQUIRE(made != nullptr);
    made->opened();
    (void)co_await on.loop().sleep_for(1099_ms); // the time of a call, and a second
    CHECK(!made->closing());
    (void)co_await on.loop().sleep_for(2_ms);
    CHECK(made->closing());
    made->ended();
  });
}

TEST_CASE("memcached: a server that was started again is asked at once") {
  run([](place& here) -> task<void> {
    CHECK(co_await puts(here.kept, "a", "1", until_evicted));
    here.server.hang_up();
    (void)co_await here.wait(10_ms);
    CHECK(!here.kept.stats().connected);
    CHECK_EQ(co_await text_of(here.kept, "a"), "1");
    CHECK_EQ(here.server.connections, 2U);
    CHECK_EQ(here.kept.stats().waited, 2U);
    CHECK(here.kept.stats().waited_for > time::duration::zero());
    CHECK_EQ(here.kept.stats().unanswered, 0U);
  });
}

TEST_CASE("memcached: a server that ends in the middle of an answer has given none") {
  run([](place& here) -> task<void> {
    here.server.entries["a"] = {.value = std::string(1000, 'v')};
    CHECK_EQ(co_await text_of(here.kept, "b"), "none");
    here.server.instead = [&](std::string_view command, std::string answer) {
      if (command.starts_with("mg a")) {
        answer.resize(500);
        here.scope.start(hang_up_soon(here));
      }
      return answer;
    };
    std::string first, behind;
    co_await vtr::when_all(note(first, here.kept, "a"), note(behind, here.kept, "b"));
    CHECK_EQ(first, "none");
    CHECK_EQ(behind, "none");
    CHECK(here.kept.stats().unanswered >= 1);
    here.server.instead = nullptr;
    CHECK_EQ(co_await text_of(here.kept, "a"), std::string(1000, 'v'));
  });
}

TEST_CASE("memcached: a late answer is nobody else's") {
  run([](place& here) -> task<void> {
    here.server.entries["a"] = {.value = "of a"};
    here.server.entries["b"] = {.value = "of b"};
    CHECK_EQ(co_await text_of(here.kept, "b"), "of b");
    here.server.takes = 1300_ms; // for each batch, so that the second one is on its way meanwhile
    std::string a, b, next;
    const auto ask = [](place& at, time::duration after, std::string_view key,
                        std::string& out) -> task<void> {
      (void)co_await at.wait(after);
      out = co_await text_of(at.kept, key);
    };
    const auto is_fast_again = [](place& at) -> task<void> {
      (void)co_await at.wait(1500_ms);
      at.server.takes = {};
    };
    // Nobody waits for `b` any more when its answer comes, at 2600 ms, but the next one does.
    co_await vtr::when_all(ask(here, 0_ms, "a", a), ask(here, 700_ms, "b", b),
                           ask(here, 1650_ms, "a", next), is_fast_again(here));
    CHECK_EQ(a, "none");
    CHECK_EQ(b, "none");
    CHECK_EQ(next, "of a");
    CHECK_EQ(here.server.log.size(), 4U);
    CHECK_EQ(here.server.connections, 1U);
  });
}

TEST_CASE("memcached: a call that is late leaves its place, and the next one gets its own answer") {
  run([](place& here) -> task<void> {
    for (const char* const key : {"a", "b", "c"})
      here.server.entries[key] = {.value = std::string("of ") + key};
    CHECK_EQ(co_await text_of(here.kept, "c"), "of c");
    // What came with one read takes 600 ms: `a` is answered at 600, and `b` and `c`, which came
    // meanwhile, at 1200, after 1100 and 700 ms.
    here.server.takes = 600_ms;
    std::string a, b, c;
    const auto ask = [](place& at, time::duration after, std::string_view key,
                        std::string& out) -> task<void> {
      (void)co_await at.wait(after);
      out = co_await text_of(at.kept, key);
    };
    co_await vtr::when_all(ask(here, 0_ms, "a", a), ask(here, 100_ms, "b", b),
                           ask(here, 500_ms, "c", c));
    CHECK_EQ(a, "of a");
    CHECK_EQ(b, "none");
    CHECK_EQ(c, "of c");
    CHECK_EQ(here.server.connections, 1U);
    CHECK_EQ(here.kept.stats().unanswered, 1U);
  });
}

TEST_CASE(
    "memcached: behind an answer that is late nothing is asked for, only removed and filled") {
  run(
      [](place& here) -> task<void> {
        here.server.entries["a"] = {.value = "of a"};
        here.server.entries["b"] = {.value = "of b"};
        const auto none = co_await here.kept.get("c");
        here.server.entries["big"] = {.value = std::string(100, 'v')};
        here.server.piece = 1;
        here.server.rests = 8_ms; // the server is heard all the time, for nearly a second
        here.server.log.clear();
        std::string text;
        CHECK(co_await time_of(here, text, "big") == 100_ms);
        CHECK(co_await time_of(here, text, "a") == time::duration::zero());
        CHECK_EQ(text, "none");
        const auto got = co_await here.kept.get("a");
        CHECK(!got);
        CHECK_EQ(here.kept.stats().unanswered, 3U);
        CHECK(!co_await drops(here.kept, "b"));
        CHECK(!co_await here.kept.fill(none, "of c", 1_min));
        CHECK(here.server.find("b") != nullptr); // it is still at the big one

        here.server.rests = {};
        (void)co_await here.wait(10_ms);
        // All that was sent is done, and it is asked again at once.
        // The place of `c` was also given back, which does nothing behind the fill.
        CHECK_EQ(here.server.log.size(), 4U);
        CHECK(here.server.find("b") == nullptr);
        CHECK_EQ(co_await text_of(here.kept, "c"), "of c");
        CHECK_EQ(co_await text_of(here.kept, "a"), "of a");
        CHECK_EQ(here.server.connections, 1U);
      },
      {.within = 100_ms});
}

TEST_CASE("memcached: of what a server is asked beyond its strength it answers most in time") {
  run(
      [](place& here) -> task<void> {
        here.server.entries["a"] = {.value = "1"};
        CHECK_EQ(co_await text_of(here.kept, "a"), "1");
        here.server.log.clear();
        here.server.piece = 100; // some five answers in each millisecond
        here.server.rests = 1_ms;
        std::vector<std::string> all(40'000);
        for (std::size_t i = 0; i < all.size(); ++i) {
          here.scope.start(note(all[i], here.kept, "a"));
          if (i % 8 == 7)
            (void)co_await here.wait(1_ms);
        }
        (void)co_await here.wait(2_s);
        std::size_t in_time = 0;
        for (const std::string& each : all)
          in_time += each == "1" ? 1 : 0;
        const std::size_t asked = here.server.log.size();
        CHECK(asked > 15'000);
        CHECK(asked < 30'000); // so it was more than it could do
        CHECK(in_time * 10 > asked * 6);
        CHECK_EQ(here.server.connections, 1U);
      },
      {.within = 100_ms});
}

TEST_CASE("memcached: a server that is always too slow is asked after each answer, and noticed "
          "when it is fast again") {
  run(
      [](place& here) -> task<void> {
        here.server.entries["a"] = {.value = "1"};
        CHECK_EQ(co_await text_of(here.kept, "a"), "1");
        here.server.log.clear();
        here.server.takes = 150_ms;
        const time::instant from = here.now();
        while (here.now() - from < 3_s) {
          CHECK_EQ(co_await text_of(here.kept, "a"), "none");
          (void)co_await here.wait(10_ms);
        }
        // One waits for a tenth of a second, and those until the answer for nothing.
        CHECK(here.server.log.size() >= 18);
        CHECK(here.server.log.size() <= 20);
        CHECK(here.kept.stats().unanswered > 100);

        here.server.takes = {};
        (void)co_await here.wait(150_ms); // what it still owes
        for (int i = 0; i < 100; ++i)
          CHECK_EQ(co_await text_of(here.kept, "a"), "1");
        CHECK_EQ(here.server.connections, 1U);
      },
      {.within = 100_ms});
}

TEST_CASE(
    "memcached: a call that is stopped leaves its place, and one before it began asks nothing") {
  run([](place& here) -> task<void> {
    here.server.entries["a"] = {.value = "of a"};
    here.server.entries["b"] = {.value = "of b"};
    CHECK_EQ(co_await text_of(here.kept, "b"), "of b");
    const auto none = co_await here.kept.get("c");
    here.server.takes = 100_ms;
    io::cancel_source stop;
    std::string a, b;
    co_await vtr::when_all(note(a, here.kept, "a", stop.token()), note(b, here.kept, "b"),
                           stop_after(here, 50_ms, stop));
    CHECK_EQ(a, "none");
    CHECK_EQ(b, "of b");
    CHECK_EQ(here.kept.stats().unanswered, 0U); // that was not the server's fault
    CHECK_EQ(co_await text_of(here.kept, "a", stop.token()), "none");
    CHECK(!co_await drops(here.kept, "a", stop.token()));
    CHECK(!co_await here.kept.fill(none, "of c", 1_min, stop.token()));
    CHECK_EQ(co_await text_of(here.kept, "a"), "of a");
    CHECK_EQ(here.server.log.size(), 6U); // with the place given back
    CHECK_EQ(here.server.connections, 1U);
  });
}

TEST_CASE("memcached: a server that trickles is given up, and nothing piles up behind it") {
  run([](place& here) -> task<void> {
    CHECK_EQ(co_await text_of(here.kept, "a"), "none");
    here.server.entries["big"] = {.value = std::string(100, 'v')};
    here.server.piece = 1;
    here.server.rests = 100_ms;
    std::vector<std::string> all(40);
    const time::instant from = here.now();
    for (std::string& each : all) {
      here.scope.start(note(each, here.kept, "big"));
      (void)co_await here.wait(100_ms);
      if (!here.kept.stats().connected)
        break;
    }
    CHECK(here.now() - from >= 2_s);
    CHECK(here.now() - from <= 2200_ms);
    CHECK(here.kept.stats().last_trouble == trouble::silent);
    (void)co_await here.wait(2_s);
  });
}

TEST_CASE("memcached: a server that is still sending a value too large is not silent") {
  run(
      [](place& here) -> task<void> {
        here.server.entries["big"] = {.value = std::string(90'000, 'v')};
        here.server.entries["small"] = {.value = "s"};
        CHECK_EQ(co_await text_of(here.kept, "small"), "s");
        here.server.piece = 1000;
        here.server.rests = 20_ms; // so that it takes 1.8 s
        std::string big, behind;
        co_await vtr::when_all(note(big, here.kept, "big"), note(behind, here.kept, "small"));
        CHECK_EQ(big, "none");
        CHECK_EQ(behind, "none"); // a second was over
        (void)co_await here.wait(100_ms);
        CHECK(co_await drops(here.kept, "another"));
        CHECK_EQ(co_await text_of(here.kept, "small"), "s");
        CHECK_EQ(here.server.connections, 1U);
      },
      {.largest_value = 1000});
}

TEST_CASE("memcached: a refusal is one call's, and the connection goes on") {
  run([](place& here) -> task<void> {
    const auto none = co_await here.kept.get("a");
    here.server.full = true;
    CHECK(!co_await here.kept.fill(none, "old", until_evicted));
    CHECK_EQ(here.kept.stats().refused, 1U);
    here.server.full = false;
    CHECK(co_await puts(here.kept, "a", "new", until_evicted));
    CHECK_EQ(co_await text_of(here.kept, "a"), "new");
    CHECK_EQ(here.server.connections, 1U);
    CHECK_EQ(here.kept.stats().refused, 1U);
    CHECK_EQ(here.kept.stats().overtaken, 0U);
    CHECK_EQ(here.kept.stats().unanswered, 0U);
  });
}

TEST_CASE("memcached: a removal that was not confirmed is unsure, and the sure one throws") {
  run([](place& here) -> task<void> {
    here.server.entries["a"] = {.value = "1"};
    CHECK_EQ(co_await text_of(here.kept, "a"), "1");
    here.server.instead = [](std::string_view command, std::string answer) {
      return command.starts_with("md") ? "SERVER_ERROR busy\r\n" : answer;
    };
    CHECK(!co_await drops(here.kept, "a"));
    CHECK(co_await fails_surely(here.kept, "a"));
    here.server.instead = nullptr;
    here.server.silent = true;
    CHECK(co_await fails_surely(here.kept, "a"));
    CHECK(!co_await drops(here.kept, "a"));
  });
}

TEST_CASE("memcached: what does not fit the first command ends the connection") {
  for (const char* const wrong :
       {"HD O2\r\n", "VA 1 ka O3\r\nv\r\n", "VA 1 ka O1\r\nv\r\n", "VA 1 ka\r\nv\r\n", "NF O2\r\n",
        "VA 1 kb O2\r\nv\r\n", "VA 1 O2\r\nv\r\n", "VA 0 kb c1 O2 W\r\n\r\n", "EN O3\r\n",
        "EN kb O2\r\n", "MN\r\n", "ERROR\r\n", "CLIENT_ERROR bad command line format\r\n",
        "ERROR Too many open connections\r\n", "EN\r\nEN\r\n"}) {
    static std::string says;
    says = wrong;
    run([](place& here) -> task<void> {
      CHECK(co_await drops(here.kept, "warm")); // which was number 1
      here.server.instead = [](std::string_view command, std::string answer) {
        return command.starts_with("mg") ? says : answer;
      };
      CHECK_EQ(co_await text_of(here.kept, "a"), "none");
      (void)co_await here.wait(1_ms);
      CHECK(!here.kept.stats().connected);
      CHECK(here.kept.stats().last_trouble == trouble::not_understood);
    });
  }
}

TEST_CASE("memcached: what is no memcached is told to the console, and costs no wait") {
  for (const char* const greeting : {"ERROR\r\n", "220 mail.example ESMTP\r\n", "EN\r\n",
                                     "ERROR Too many open connections\r\n"}) {
    static std::string says;
    says = greeting;
    const auto told = run([](place& here) -> task<void> {
      here.server.instead = [](std::string_view, std::string) { return says; };
      std::string text;
      for (int i = 0; i < 30; ++i) {
        const auto took = co_await time_of(here, text, "a");
        CHECK_EQ(text, "none");
        CHECK(took < 10_ms);
        (void)co_await here.wait(100_ms);
      }
      CHECK(here.server.connections <= 4);
      CHECK_EQ(here.kept.stats().opened, 0U);
    });
    REQUIRE(told.size() == 1);
    CHECK(told[0].contains(says.contains("many")
                               ? "the server takes no more connections (memcached's option -c"
                               : "what answers is no memcached of version 1.6 or later"));
  }
}

TEST_CASE("memcached: a port on which each connection is closed at once is left alone") {
  run([](place& here) -> task<void> {
    here.server.turns_away = true;
    for (int i = 0; i < 300; ++i) {
      CHECK_EQ(co_await text_of(here.kept, "a"), "none");
      (void)co_await here.wait(10_ms);
    }
    CHECK(here.server.connections >= 3);
    CHECK(here.server.connections <= 4);
    CHECK(here.kept.stats().last_trouble == trouble::hung_up);
  });
}

TEST_CASE("memcached: so is a server that says it is alive and hangs up before any answer") {
  const auto told = run([](place& here) -> task<void> {
    here.server.instead = [&](std::string_view command, std::string answer) {
      here.scope.start(hang_up_soon(here));
      return command == "mn" ? answer : "";
    };
    for (int i = 0; i < 300; ++i) {
      CHECK_EQ(co_await text_of(here.kept, "a"), "none");
      (void)co_await here.wait(10_ms);
    }
    CHECK(here.server.connections >= 3);
    CHECK(here.server.connections <= 4);
    CHECK(here.kept.stats().opened >= 3);
  });
  REQUIRE(!told.empty());
  CHECK(told[0].contains("the server hung up"));
}

TEST_CASE("memcached: a server that vanished is noticed by the first call, however long ago") {
  run([](place& here) -> task<void> {
    CHECK(co_await puts(here.kept, "a", "1", until_evicted));
    here.server.vanish();
    (void)co_await here.wait(time::hours(3));
    std::string text;
    const auto took = co_await time_of(here, text, "a");
    CHECK(took == 1_s);
    (void)co_await here.wait(2_s);
    CHECK_EQ(co_await text_of(here.kept, "a"), "none");
    (void)co_await here.wait(1_ms);
    CHECK_EQ(co_await text_of(here.kept, "a"), "1");
  });
}

TEST_CASE("memcached: a cache goes at once when its server is silent, or was never asked") {
  made_up_network net;
  const time::instant from = net.loop().now();
  net::run(net, [](made_up_network& on) -> task<void> {
    server_type server(on);
    server.silent = true;
    co_await exec::with_scope(
        [&](exec::open_scope& scope) { return ask_silence_twice(on, server, scope); });
  });
  CHECK(net.loop().now() - from < 2200_ms);
}

TEST_CASE("memcached: what a connection sends leaves with its turn, not by a flush") {
  io::testing::scripted_stream<> stream;
  std::array<std::byte, 5> question{};
  bool sent = false;
  start_detached([](auto& to, std::span<std::byte> bytes, bool& out) -> task<void> {
    out = co_await vtr::memcached::detail::send_all(to, bytes, {});
  }(stream, question, sent));
  REQUIRE(stream.pending_writes() == 1U);
  CHECK(stream.pending_mode() == io::write);
  stream.complete_write();
  stream.poll();
  CHECK(sent);
}

TEST_CASE("memcached: ten thousand calls at once share one connection") {
  run([](place& here) -> task<void> {
    for (int i = 0; i < 10'000; ++i)
      here.server.entries[std::to_string(i)] = {.value = "of " + std::to_string(i)};
    std::vector<std::string> all(10'000);
    co_await exec::with_scope([&](exec::open_scope& scope) {
      for (int i = 0; i < 10'000; ++i)
        scope.start([](std::string& out, cache& from, int which) -> task<void> {
          out = co_await text_of(from, std::to_string(which));
        }(all[static_cast<std::size_t>(i)], here.kept, i));
    });
    std::size_t right = 0;
    for (int i = 0; i < 10'000; ++i)
      right += all[static_cast<std::size_t>(i)] == "of " + std::to_string(i) ? 1 : 0;
    CHECK_EQ(right, 10'000U);
    CHECK_EQ(here.server.connections, 1U);
    CHECK_EQ(here.kept.stats().behind, 9'999U);
  });
}
