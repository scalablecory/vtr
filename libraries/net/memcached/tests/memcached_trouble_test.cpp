// A cache whose server is away, late, silent, full, or no memcached; and callers that leave.
#include "world.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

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
    for (int i = 0; i < 50; ++i) { // five seconds, with a new connection each second or two
      const auto later = co_await time_of(here, text, "a");
      CHECK_EQ(text, "none");
      CHECK(later == time::duration::zero());
      (void)co_await here.wait(100_ms);
    }
    CHECK(here.server.connections >= 3);
    CHECK(here.server.connections <= 6);
    CHECK_EQ(here.kept.stats().unanswered, 51U);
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

TEST_CASE("memcached: a server that nobody can reach is asked once a second, and none waits") {
  const auto told = run([](place& here) -> task<void> {
    cache away(here.net, {.address = "[::1]:1"});
    for (int i = 0; i < 40; ++i) {
      CHECK_EQ(co_await text_of(away, "a"), "none");
      CHECK(!co_await puts(away, {.key = "a", .value = "v", .keep_for = 1_s}));
      CHECK(!co_await drops(away, "a"));
      (void)co_await here.wait(100_ms);
    }
    CHECK(away.stats().last_trouble == trouble::nobody_answers);
    CHECK_EQ(away.stats().opened, 0U);
    CHECK_EQ(away.stats().unanswered, 120U);
    CHECK_EQ(away.stats().waited, 1U);
  });
  REQUIRE(told.size() == 1);
  CHECK(told[0].starts_with("memcached: ::1, port 1: nobody answers there."));
}

TEST_CASE("memcached: a server that was started again is asked at once") {
  run([](place& here) -> task<void> {
    CHECK(co_await puts(here.kept, {.key = "a", .value = "1", .keep_for = until_evicted}));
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
        here.scope.start([](place& at) -> task<void> {
          (void)co_await at.wait(1_ms);
          at.server.hang_up();
        }(here));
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
    here.server.log.clear();
    std::string a, b;
    co_await vtr::when_all(note(a, here.kept, "a"), [](place& at, std::string& out) -> task<void> {
      (void)co_await at.wait(700_ms);
      out = co_await text_of(at.kept, "b");
    }(here, b));
    // One second without a word is a silent server.
    CHECK_EQ(a, "none");
    CHECK_EQ(b, "none");
    CHECK_EQ(here.server.log.size(), 0U);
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

TEST_CASE("memcached: a call that is stopped leaves its place") {
  run([](place& here) -> task<void> {
    here.server.entries["a"] = {.value = "of a"};
    here.server.entries["b"] = {.value = "of b"};
    CHECK_EQ(co_await text_of(here.kept, "b"), "of b");
    here.server.takes = 100_ms;
    io::cancel_source stop;
    std::string a, b;
    co_await vtr::when_all(note(a, here.kept, "a", stop.token()), note(b, here.kept, "b"),
                           stop_after(here, 50_ms, stop));
    CHECK_EQ(a, "none");
    CHECK_EQ(b, "of b");
    CHECK_EQ(here.kept.stats().unanswered, 0U); // that was not the server's fault
    CHECK_EQ(co_await text_of(here.kept, "a", stop.token()), "none");
    CHECK_EQ(here.server.log.size(), 3U); // one that was stopped before it began sends nothing
    CHECK_EQ(here.server.connections, 1U);
  });
}

TEST_CASE("memcached: a server that trickles is given up, and nothing piles up behind it") {
  run([](place& here) -> task<void> {
    CHECK_EQ(co_await text_of(here.kept, "a"), "none");
    here.server.entries["big"] = {.value = std::string(100, 'v')};
    here.server.piece = 1;
    // The made-up server writes without a pause, so the pauses are made here: it answers each
    // command with one more byte of a value that is never whole.
    here.server.instead = [first = true](std::string_view, std::string) mutable {
      return std::exchange(first, false) ? std::string("VA 100 O1\r\n") : std::string("v");
    };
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

TEST_CASE("memcached: a refusal is one call's, and the connection goes on") {
  run([](place& here) -> task<void> {
    CHECK(co_await puts(here.kept, {.key = "a", .value = "old", .keep_for = until_evicted}));
    here.server.full = true;
    CHECK(!co_await puts(here.kept, {.key = "a", .value = "new", .keep_for = until_evicted}));
    CHECK_EQ(co_await text_of(here.kept, "a"), "none");
    here.server.full = false;
    CHECK(co_await puts(here.kept, {.key = "a", .value = "new", .keep_for = until_evicted}));
    CHECK_EQ(co_await text_of(here.kept, "a"), "new");
    CHECK_EQ(here.server.connections, 1U);
    CHECK_EQ(here.kept.stats().refused, 1U);
    CHECK_EQ(here.kept.stats().unanswered, 0U);
  });
}

TEST_CASE("memcached: what does not fit the first command ends the connection") {
  for (const char* const wrong :
       {"HD O2\r\n", "VA 1 O3\r\nv\r\n", "VA 1 O1\r\nv\r\n", "VA 1\r\nv\r\n", "NF O2\r\n", "MN\r\n",
        "ERROR\r\n", "CLIENT_ERROR bad command line format\r\n", "EN\r\nEN\r\n"}) {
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
  for (const char* const greeting : {"ERROR\r\n", "220 mail.example ESMTP\r\n", "EN\r\n"}) {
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
    CHECK(told[0].contains("what answers is no memcached of version 1.6 or later"));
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

TEST_CASE("memcached: a server that vanished is noticed by the first call, however long ago") {
  run([](place& here) -> task<void> {
    CHECK(co_await puts(here.kept, {.key = "a", .value = "1", .keep_for = until_evicted}));
    here.server.vanish();
    (void)co_await here.wait(time::hours(3));
    std::string text;
    const auto took = co_await time_of(here, text, "a");
    CHECK(took == 1_s);
    (void)co_await here.wait(1_s);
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
    co_await exec::with_scope([&](exec::open_scope& scope) -> task<void> {
      scope.start(server.serve(scope));
      const std::string address = server.address();
      const cache unused(on, {.address = address});
      {
        cache kept(on, {.address = address, .within = 100_ms});
        CHECK_EQ(co_await text_of(kept, "a"), "none");
        (void)co_await on.loop().sleep_for(1_s);
        CHECK_EQ(co_await text_of(kept, "a"), "none"); // opens the next one
      }
      scope.cancel();
    });
  });
  CHECK(net.loop().now() - from < 1200_ms);
}

TEST_CASE("memcached: ten thousand calls at once share one connection") {
  run([](place& here) -> task<void> {
    for (int i = 0; i < 10'000; ++i)
      here.server.entries[std::to_string(i)] = {.value = "of " + std::to_string(i)};
    std::vector<std::string> all(10'000);
    co_await exec::with_scope([&](exec::open_scope& scope) -> task<void> {
      for (int i = 0; i < 10'000; ++i)
        scope.start([](std::string& out, cache& from, int which) -> task<void> {
          out = co_await text_of(from, std::to_string(which));
        }(all[static_cast<std::size_t>(i)], here.kept, i));
      co_return;
    });
    std::size_t right = 0;
    for (int i = 0; i < 10'000; ++i)
      right += all[static_cast<std::size_t>(i)] == "of " + std::to_string(i) ? 1 : 0;
    CHECK_EQ(right, 10'000U);
    CHECK_EQ(here.server.connections, 1U);
    CHECK_EQ(here.kept.stats().behind, 9'999U);
  });
}
