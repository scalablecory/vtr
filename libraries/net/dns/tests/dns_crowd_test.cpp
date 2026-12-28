// Many lookups through one machine_resolver, when something goes wrong for one of them: with the
// port that it shares, or with the question that others wait for. (That they come out as they
// would alone is dns_shared_ports_test, when their questions leave dns_pace_test, how old their
// ports grow dns_crowd_ports_test.cpp, and all of it at random dns_crowd_model_test.cpp.)
#include "crowd.hpp"

#include <ctime>
#include <vtr/dns/detail/shared_ports.hpp>

using namespace crowds;

namespace {
task<void> all_ten_and(crowd& in, duration wait) {
  for (int i = 0; i < 10; ++i)
    in.start(std::format("name{}.test", i));
  (void)co_await in.bench.loop.sleep_for(wait);
}

// A coroutine that its owner may destroy while it waits.
struct dropped {
  struct promise_type : vtr::async_frame {
    dropped get_return_object() {
      return dropped{std::coroutine_handle<promise_type>::from_promise(*this)};
    }
    static std::suspend_never initial_suspend() noexcept { return {}; }
    static std::suspend_always final_suspend() noexcept { return {}; }
    static void return_void() noexcept {}
    static void unhandled_exception() { throw; }
  };
  explicit dropped(std::coroutine_handle<promise_type> made) : handle(made) {}
  dropped(dropped&& from) noexcept : handle(std::exchange(from.handle, nullptr)) {}
  dropped& operator=(dropped&&) = delete;
  ~dropped() {
    if (handle)
      handle.destroy();
  }
  std::coroutine_handle<promise_type> handle;
};
dropped look_until_dropped(resolver& names) {
  (void)co_await names.resolve("www.test", dns::family::ipv4);
}

// Gives the same number again before each new one.
struct repeating {
  std::uint32_t next32() noexcept { return calls++ / 2; }
  std::uint32_t calls = 0;
};

// A program that asks for a name again at once whenever its short time is over.
task<void> ask_again_and_again(crowd& in, std::string name, duration limit, io::cancel_token stop,
                               int& rounds) {
  while (!stop.requested()) {
    const auto got = co_await in.names.resolve(name, dns::family::ipv4, limit, stop);
    ++rounds;
    if (got.code == status::ok)
      break;
  }
}
task<void> cancel_after(crowd& in, io::cancel_source& what, duration time) {
  (void)co_await in.bench.loop.sleep_for(time);
  what.request_cancel();
}
} // namespace

TEST_CASE(
    "dns crowd: two questions on one port to one server never have one ID, and to two servers "
    "they may") {
  crowd in;
  dns::detail::shared_ports<scripted_sockets, exec::executor> places(
      {&in.bench.network(), &in.sockets}, in.bench.loop, 1);
  dns::name name;
  REQUIRE(name.assign("www.test"));
  repeating random;
  auto first = places.open(server);
  auto second = places.open(server);
  auto elsewhere = places.open(nobody);
  REQUIRE(first && second && elsewhere);
  CHECK_EQ(in.sockets.opened, 1u);
  CHECK_EQ(first->ask_as(random, server, name, dns::type_a), 0u);
  CHECK_EQ(second->ask_as(random, server, name, dns::type_a), 1u); // 0 was drawn again
  CHECK_EQ(elsewhere->ask_as(random, nobody, name, dns::type_a), 1u);
  in.run([](crowd& on) -> task<void> { co_await on.bench.loop.yield(); }(in));
}

TEST_CASE(
    "dns crowd: never more ports are open than it was told, however long the questions stay") {
  crowd in;
  dns::detail::shared_ports<scripted_sockets, exec::executor> places(
      {&in.bench.network(), &in.sockets}, in.bench.loop, 2);
  in.run([](crowd& on, auto& from) -> task<void> {
    std::vector<typename std::remove_reference_t<decltype(from)>::place> held;
    held.reserve(5);
    for (const std::size_t open : {1u, 2u, 2u, 2u, 2u}) {
      auto one = from.open(server);
      REQUIRE(one);
      held.push_back(std::move(*one));
      CHECK_EQ(on.sockets.open_now, open);
      (void)co_await on.bench.loop.sleep_for(seconds(11)); // over a port's youth
    }
  }(in, places));
}

TEST_CASE("dns crowd: when the lookup that reads a port throws, the others on it are answered") {
  crowd in;
  in.sockets.throws = 1;
  in.run(all_ten_and(in, seconds(20)));
  CHECK_EQ(in.sockets.opened, 1u);
  CHECK_EQ(std::ranges::count_if(in.ends, &ending::threw), 1);
  CHECK_EQ(in.found(), 9u);
}

TEST_CASE("dns crowd: a report that a datagram was refused ends nobody's question") {
  crowd in;
  in.sockets.fails = 5;
  in.sockets.failure = io::error::connection_refused;
  in.run(all_ten_and(in, seconds(20)));
  // Each report took the place of an answer, which comes when its lookup asks again.
  CHECK_EQ(in.found(), 10u);
  CHECK_EQ(in.queries.size(), 15u);
  CHECK_EQ(in.sockets.opened, 1u);
}

TEST_CASE("dns crowd: nobody joins a port whose socket has failed") {
  crowd in(2);
  in.sockets.fails = 1;
  in.react = [](const seen_query& query) { // the second one stays on the port
    return reaction{.script = {.any_other = address},
                    .delay = milliseconds(query.name == "second" ? 100 : 10)};
  };
  in.run([](crowd& on) -> task<void> {
    on.start("first.test");
    on.start("second.test");
    (void)co_await on.bench.loop.sleep_for(milliseconds(20)); // the first one saw the failure
    CHECK_EQ(on.sockets.opened, 1u);
    on.start("third.test");
    (void)co_await on.bench.loop.sleep_for(seconds(20));
  }(in));
  CHECK_EQ(in.found(), 3u);
  REQUIRE(in.queries.size() >= 3u);
  CHECK(in.queries[2].name == "third");
  CHECK(in.queries[2].port != in.queries[0].port);
}

TEST_CASE("dns crowd: without any socket a lookup ends at once, and with one all are answered") {
  for (const std::size_t limit : {0uz, 1uz}) {
    crowd in(12);
    in.sockets.limit = limit;
    in.run(all_ten_and(in, seconds(1)));
    for (const ending& each : in.ends) {
      CHECK(each.code == (limit == 0 ? status::no_resources : status::ok));
      CHECK(each.took <= (limit == 0 ? duration{} : milliseconds(12)));
    }
  }
}

TEST_CASE("dns crowd: truncated answers on a shared port are asked for again over TCP, each by its "
          "own lookup") {
  crowd in;
  in.script.mode = dns::testing::server_script::reply::truncated;
  in.run(all_ten_and(in, seconds(1)));
  CHECK_EQ(in.found(), 10u);
  CHECK_EQ(in.queries.size(), 10u);
  CHECK_EQ(in.tcp.connects, 10u);
}

TEST_CASE("dns crowd: a name is asked for once however many want it, whatever the case of its "
          "letters, and each kind of address by itself") {
  crowd in(12);
  in.run([](crowd& on) -> task<void> {
    for (int i = 0; i < 100; ++i)
      on.start(i % 2 == 0 ? "www.test" : "WWW.Test");
    on.start("www.test", {}, dns::family::ipv6);
    on.start("www2.test");
    (void)co_await on.bench.loop.sleep_for(seconds(1));
  }(in));
  CHECK_EQ(in.queries.size(), 3u);
  CHECK_EQ(in.found(), 101u);
  for (const ending& each : in.ends)
    CHECK(each.took == milliseconds(12));
}

TEST_CASE(
    "dns crowd: when the lookup that began a question is canceled the others have its answer, and "
    "when the question throws one lookup does, and it is asked anew for the others") {
  for (const bool throws : {false, true}) {
    crowd in(12);
    if (throws) { // at its connection, 12 ms after the first question
      in.script.mode = dns::testing::server_script::reply::truncated;
      in.tcp.throws = 1;
    }
    in.run([](crowd& on, bool by_throw) -> task<void> {
      io::cancel_source stop;
      on.start("www.test", stop.token());
      for (int i = 0; i < 9; ++i)
        on.start("www.test");
      (void)co_await on.bench.loop.sleep_for(milliseconds(5));
      if (!by_throw)
        stop.request_cancel();
      (void)co_await on.bench.loop.sleep_for(seconds(1));
    }(in, throws));
    CHECK_EQ(in.queries.size(), throws ? 2u : 1u);
    CHECK(throws ? in.ends[0].threw : in.ends[0].code == status::canceled);
    CHECK(in.ends[0].took == milliseconds(throws ? 12 : 5));
    CHECK_EQ(in.found(), 9u);
    for (std::size_t i = 1; i < in.ends.size(); ++i)
      CHECK(in.ends[i].took == milliseconds(throws ? 24 : 12));
  }
}

TEST_CASE(
    "dns crowd: when the task of the lookup that began a question is destroyed, or of one that "
    "joined it, the others are answered") {
  crowd in(12);
  in.run([](crowd& on) -> task<void> {
    {
      const dropped began = look_until_dropped(on.names);
      const dropped joined = look_until_dropped(on.names);
      for (int i = 0; i < 4; ++i)
        on.start("www.test");
      co_await on.bench.loop.yield();
      const dropped joined_too = look_until_dropped(on.names);
      for (int i = 0; i < 4; ++i)
        on.start("www.test");
      (void)co_await on.bench.loop.sleep_for(milliseconds(5));
    }
    (void)co_await on.bench.loop.sleep_for(seconds(1));
  }(in));
  CHECK_EQ(in.queries.size(), 1u);
  CHECK_EQ(in.found(), 8u);
  for (const ending& each : in.ends)
    CHECK(each.took == milliseconds(12));
}

TEST_CASE("dns crowd: a question ends with the last lookup that wants it, at every moment, whether "
          "that is canceled or its task destroyed") {
  for (const bool destroyed : {false, true})
    for (int at_us = 0; at_us <= 14000; at_us += 250) {
      crowd in(12);
      in.run([](crowd& on, bool by_force, duration when) -> task<void> {
        io::cancel_source stop;
        std::optional<dropped> first, second;
        if (by_force) {
          first.emplace(look_until_dropped(on.names));
          second.emplace(look_until_dropped(on.names));
        } else {
          on.start("www.test", stop.token());
          on.start("www.test", stop.token());
        }
        if (when.ns != 0)
          (void)co_await on.bench.loop.sleep_for(when);
        stop.request_cancel();
        if (by_force) { // the second in the moment in which the first may have been the last
          first.reset();
          second.reset();
          CHECK_EQ(on.sockets.open_now, 0u);
        }
        co_await on.bench.loop.yield();
        on.start("www.test"); // it joins nothing that has ended
        (void)co_await on.bench.loop.sleep_for(seconds(1));
      }(in, destroyed, microseconds(at_us)));
      CHECK(in.ends.back().code == status::ok);
      CHECK_EQ(in.sockets.open_now, 0u);
      if (!destroyed && at_us < 12000)
        for (const std::size_t i : {0uz, 1uz}) {
          CHECK(in.ends[i].code == status::canceled);
          CHECK(in.ends[i].took == microseconds(at_us));
        }
    }
}

TEST_CASE("dns crowd: requests that come one after another with less patience than a lost question "
          "needs find a name as well as if each had one of its own") {
  struct load {
    int apart_ms, server_ms;
    bool at_random;
  };
  for (const load now : {load{100, 300, false}, load{10, 100, true}, load{100, 800, true}}) {
    std::array<std::size_t, 2> missed{};
    for (const bool one_name : {false, true}) {
      crowd in(12);
      in.delay = milliseconds(now.server_ms);
      in.run([](crowd& on, load how, bool same) -> task<void> {
        std::vector<io::cancel_source> ends(6000 / static_cast<std::size_t>(how.apart_ms) * 10);
        on.script.mode = dns::testing::server_script::reply::silent; // the first is lost
        for (std::size_t i = 0; i < ends.size(); ++i) {
          on.bench.loop.spawn(cancel_after(on, ends[i], seconds(1)));
          on.start(same ? "www.test" : std::format("name{}.test", i), ends[i].token());
          std::int64_t gap_us = how.apart_ms * 1000;
          if (how.at_random)
            gap_us = 1 + static_cast<std::int64_t>(
                             on.bench.dice().below(2 * static_cast<std::uint64_t>(gap_us)));
          (void)co_await on.bench.loop.sleep_for(microseconds(gap_us));
          on.script.mode = {};
        }
        (void)co_await on.bench.loop.sleep_for(seconds(5));
      }(in, now, one_name));
      missed[one_name] = in.ends.size() - in.found();
    }
    CHECK_EQ(missed[0], 1u); // the first, whose question was lost
    // One name's question goes out again after 2 s. Until then those miss it that go before its
    // answer: who came in the time of the server and a second.
    const auto until_then = static_cast<std::size_t>((1000 + now.server_ms) / now.apart_ms);
    CHECK(missed[1] >= until_then * 3 / 4);
    CHECK(missed[1] <= until_then * 5 / 4 + 1);
  }
}

TEST_CASE(
    "dns crowd: beside a dead server a lookup that joins another's question waits for half as "
    "long again, and a second, as it would alone, and no longer") {
  for (int joins_ms = 0; joins_ms < 11500; joins_ms += 100) {
    crowd in(12);
    in.script.mode = dns::testing::server_script::reply::silent;
    in.run([](crowd& on, duration later) -> task<void> {
      on.start("www.test");
      if (later.ns != 0)
        (void)co_await on.bench.loop.sleep_for(later);
      on.start("www.test");
      (void)co_await on.bench.loop.sleep_for(seconds(40));
    }(in, milliseconds(joins_ms)));
    CHECK(in.ends[0].code == status::timed_out);
    CHECK(in.ends[0].took == seconds(10));
    CHECK(in.ends[1].code == status::timed_out);
    // Half of the question's 10 s, the second in which it may not be asked, and 10 s more.
    CHECK(in.ends[1].took <= seconds(16));
    if (joins_ms <= 5000)
      CHECK(in.ends[1].took == milliseconds(10000 - joins_ms));
    else if (joins_ms < 10000)
      CHECK(in.ends[1].took == milliseconds(21000 - joins_ms));
  }
}

TEST_CASE("dns crowd: one that waits for another's answer ends when it is told to, and the others "
          "do not") {
  crowd in(12);
  in.run([](crowd& on) -> task<void> {
    io::cancel_source stop;
    on.start("www.test");
    on.start("www.test", stop.token());
    on.start("www.test");
    (void)co_await on.bench.loop.sleep_for(milliseconds(5));
    stop.request_cancel();
    (void)co_await on.bench.loop.sleep_for(seconds(1));
  }(in));
  CHECK(in.ends[1].code == status::canceled);
  CHECK(in.ends[1].took == milliseconds(5));
  CHECK_EQ(in.found(), 2u);
  CHECK_EQ(in.queries.size(), 1u);
}

/// The processor time to cancel 32,000 lookups of one name: in sixteen crowds of 2,000, since a
/// clock may count whole milliseconds, and in one.
std::array<std::clock_t, 2> time_to_cancel() {
  std::array<std::clock_t, 2> took{};
  for (int round = 0; round < 17; ++round) {
    const std::size_t count = round < 16 ? 2'000 : 32'000;
    crowd in(12);
    in.run([](crowd& on, std::size_t lookups, std::clock_t& sum) -> task<void> {
      io::cancel_source all;
      for (std::size_t i = 0; i < lookups; ++i)
        on.start("www.test", all.token());
      (void)co_await on.bench.loop.sleep_for(milliseconds(5));
      const std::clock_t from = std::clock();
      all.request_cancel();
      (void)co_await on.bench.loop.sleep_for(milliseconds(1));
      sum += std::clock() - from;
      (void)co_await on.bench.loop.sleep_for(seconds(1));
    }(in, count, took[round / 16]));
    CHECK(std::ranges::all_of(in.ends,
                              [](const ending& each) { return each.code == status::canceled; }));
    CHECK_EQ(in.ends.size(), count);
  }
  return took;
}

TEST_CASE("dns crowd: canceling all who want one name costs each the same, however many they are") {
  // The one crowd would cost sixteen times as much, if each lookup went through the others. What
  // else runs on the machine can lengthen one reading, so one good reading of five is enough.
  bool the_same = false;
  for (int reading = 0; reading < 5 && !the_same; ++reading) {
    const auto took = time_to_cancel();
    the_same = took[1] < took[0] * 6 + CLOCKS_PER_SEC / 100;
  }
  CHECK(the_same);
}

TEST_CASE("dns crowd: a patient lookup is answered beside programs that ask for the same name "
          "again and again with less patience than the server needs") {
  crowd in(12);
  in.delay = milliseconds(1200);
  std::array<int, 3> rounds{};
  in.run([](crowd& on, std::array<int, 3>& count) -> task<void> {
    io::cancel_source stop;
    for (int& each : count) {
      on.bench.loop.spawn(ask_again_and_again(on, "www.test", seconds(1), stop.token(), each));
      (void)co_await on.bench.loop.sleep_for(milliseconds(100));
    }
    on.start("www.test");
    (void)co_await on.bench.loop.sleep_for(milliseconds(150));
    on.start("www.test");
    (void)co_await on.bench.loop.sleep_for(seconds(60));
    stop.request_cancel();
    (void)co_await on.bench.loop.sleep_for(seconds(1));
  }(in, rounds));
  // The three that came before give up within a second of their start, and their question goes on.
  CHECK(in.ends[0].took == milliseconds(1202 - 300));
  CHECK(in.ends[1].took == in.ends[0].took - milliseconds(150));
  for (const int each : rounds)
    CHECK(each >= 2);
}

TEST_CASE("dns crowd: that a server did not answer in time is told to those that waited as long, "
          "and the others ask it anew when the failure is forgotten") {
  crowd in(12);
  in.script.mode = dns::testing::server_script::reply::silent;
  in.run([](crowd& on) -> task<void> {
    on.start("www.test");
    (void)co_await on.bench.loop.sleep_for(seconds(1));
    on.start("www.test"); // it has waited for more than half of the time
    (void)co_await on.bench.loop.sleep_for(milliseconds(8900));
    on.script.mode = {};
    on.start("www.test");
    on.start("www.test");
    (void)co_await on.bench.loop.sleep_for(seconds(20));
  }(in));
  CHECK(in.ends[0].code == status::timed_out);
  CHECK(in.ends[1].code == status::timed_out);
  CHECK(in.ends[1].took == seconds(9));
  CHECK_EQ(in.found(), 2u);
  // 100 ms to the end of the first, and a second in which no server may be asked (RFC 9520 3.2).
  CHECK(in.ends[2].took == milliseconds(100 + 1000 + 12));
  CHECK(in.ends[3].took == in.ends[2].took);
  CHECK_EQ(in.queries.size(), 4u);
}

TEST_CASE("dns crowd: a name is asked for anew once the servers are forgotten or others") {
  for (const bool others : {false, true}) {
    crowd in(12);
    in.run([](crowd& on, bool by_others) -> task<void> {
      on.start("www.test");
      (void)co_await on.bench.loop.sleep_for(milliseconds(5));
      const std::array<io::ipv4_endpoint, 2> now{server, nobody};
      if (by_others)
        on.names.take_servers(now);
      else
        on.names.flush();
      on.start("www.test");
      on.start("www.test");
      (void)co_await on.bench.loop.sleep_for(seconds(1));
    }(in, others));
    CHECK_EQ(in.queries.size(), 2u);
    CHECK_EQ(in.found(), 3u);
  }
}
