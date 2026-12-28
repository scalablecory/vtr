// A machine beside a home router that was switched on with it: the router gives addresses at
// once, and its name server says that it cannot say (SERVFAIL, REFUSED) until its own line is up.
// When a lookup waits for that, when it does not, and how often it asks.
#include "machine_lab.hpp"
#include <coroutine>
#include <vector>
#include <vtr/coro/async_frame.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/dns/resolver.hpp>

namespace {
using reply = dns::testing::server_script::reply;

// The router's line comes up `then` after the start.
task<void> line_comes_up(office_with_lab& in, time::duration then) {
  (void)co_await in.office.loop.sleep_for(then, in.close.token());
  in.office.name_server.mode = reply::answer;
}

struct looked {
  dns::status code = dns::status::timed_out;
  double seconds = 0;
};
task<looked> looks_up(machine_type& net, const char* name, io::cancel_token stop = {}) {
  auto names = net.resolver();
  const time::instant began = net.loop().now();
  const auto found = co_await names.resolve(name, dns::family::ipv4, stop);
  co_return looked{found.code, since(net, began)};
}

ending connects(office_with_lab& in, const char* name = "lab.example") {
  return net::run(in.net, [name](auto& on) { return try_name(on, name); });
}
} // namespace

TEST_CASE("machine: a name server that cannot say until its line is up costs a program's first "
          "connect the time of that, and nothing else") {
  for (const reply how : {reply::server_failure, reply::refused})
    for (const bool six : {false, true})
      for (const auto up : {10_s, 30_s}) {
        office_with_lab in;
        if (six)
          in.with_router();
        in.office.name_server.mode = how;
        in.office.loop.spawn(line_comes_up(in, up));
        const ending told = connects(in);
        CHECK(!told.error);
        CHECK(told.seconds >= seconds_of(up));
        // The pauses double, so it waits for the line at most twice as long.
        CHECK(told.seconds < 2 * seconds_of(up) + 2);
        // Both kinds of addresses are asked for at first, then one of them five times at most, and
        // the other when the line is up. With IPv6 there the name server has two addresses.
        CHECK(in.office.name_server.queries <= (six ? 16u : 8u));
      }
}

TEST_CASE("machine: a name server that cannot say for longer than the machine is patient ends a "
          "connect, which says that, and the next one at once") {
  for (const reply how : {reply::server_failure, reply::refused}) {
    office_with_lab in;
    in.office.name_server.mode = how;
    in.office.loop.spawn(line_comes_up(in, 100_s));
    const auto told = net::run(in.net, [](auto& on) -> task<std::array<ending, 3>> {
      return [](machine_type& net) -> task<std::array<ending, 3>> {
        const ending first = co_await try_name(net, "lab.example");
        (void)co_await net.loop().sleep_for(5_s);
        const ending second = co_await try_name(net, "lab.example");
        (void)co_await net.loop().sleep_for(70_s);
        const ending third = co_await try_name(net, "lab.example");
        co_return std::array{first, second, third};
      }(on);
    });
    CHECK(told[0].error == net::connect_error::names_failed);
    CHECK(told[0].seconds > 15);
    CHECK(told[0].seconds < 41);
    CHECK(told[1].error == net::connect_error::names_failed);
    CHECK(told[1].seconds < 1);
    CHECK(!told[2].error);
  }
}

TEST_CASE("machine: once a name server has said something in this network, one that cannot say is "
          "believed at once") {
  for (const char* first : {"lab.example", "nobody.example"}) { // an address, or that there is none
    office_with_lab in;
    in.office.name_server.broken = "broken.example";
    const auto told = net::run(in.net, [first](auto& on) -> task<looked> {
      return [](machine_type& net, const char* name) -> task<looked> {
        const looked before = co_await looks_up(net, name);
        CHECK(before.code == dns::status::ok || before.code == dns::status::no_such_name);
        co_return co_await looks_up(net, "broken.example");
      }(on, first);
    });
    CHECK(told.code == dns::status::server_failure);
    CHECK(told.seconds < 0.5);
    CHECK_EQ(in.office.name_server.queries, 2u);
  }
}

TEST_CASE("machine: a name that no server is asked for does not show that the line is up") {
  for (const char* first : {"localhost", "10.0.0.77"}) {
    office_with_lab in;
    in.office.name_server.mode = reply::server_failure;
    in.office.loop.spawn(line_comes_up(in, 10_s));
    const auto told = net::run(in.net, [first](auto& on) -> task<looked> {
      return [](machine_type& net, const char* name) -> task<looked> {
        const looked before = co_await looks_up(net, name);
        CHECK_EQ(before.code, dns::status::ok);
        co_return co_await looks_up(net, "lab.example");
      }(on, first);
    });
    CHECK_EQ(told.code, dns::status::ok);
  }
}

TEST_CASE("machine: lookups that wait for a name server's line at the same time ask no more "
          "often than one, take turns, and all go on when one has its answer") {
  const auto asked_by = [](bool many) {
    office_with_lab in;
    in.office.name_server.hosts[2] = {.name = "two.example", .address = net::testing::addr(78)};
    in.office.name_server.broken = "broken.example";
    in.office.name_server.mode = reply::server_failure;
    in.office.loop.spawn(line_comes_up(in, 10_s));
    net::run(in.net, [many](auto& on) -> task<void> {
      return [](machine_type& net, bool all) -> task<void> {
        if (!all) {
          const looked alone = co_await looks_up(net, "lab.example");
          CHECK_EQ(alone.code, dns::status::ok);
          co_return;
        }
        // The first can never be told, and is not in the others' way.
        const auto [broken, one, two] =
            co_await when_all(looks_up(net, "broken.example"), looks_up(net, "lab.example"),
                              looks_up(net, "two.example"));
        CHECK_EQ(broken.code, dns::status::server_failure);
        CHECK_EQ(one.code, dns::status::ok);
        CHECK_EQ(two.code, dns::status::ok);
        for (const looked& each : {broken, one, two})
          CHECK(each.seconds < 34);
      }(on, many);
    });
    return in.office.name_server.queries;
  };
  const unsigned alone = asked_by(false);
  CHECK_EQ(alone, 4u); // some 4 s after the start, then after 1, 3 and 7 s, when the line is up
  // The first question of each of the other two, and the last; and the broken one's turn.
  CHECK(asked_by(true) <= alone + 5u);
}

namespace {
struct one_look {
  const char* name = nullptr;
  looked got{};
  bool over = false;
};
task<void> looks_later(machine_type& net, one_look& it, time::duration after) {
  (void)co_await net.loop().sleep_for(after);
  it.got = co_await looks_up(net, it.name);
  it.over = true;
}
// So many lookups of a name that is broken for good, one after the other, and behind them, after
// `then`, one of a good name. How that one ended.
task<looked> looks_behind(machine_type& net, int broken, time::duration then = 0_s) {
  std::vector<one_look> all(static_cast<std::size_t>(broken), one_look{"broken.example"});
  all.push_back({"lab.example"});
  for (std::size_t i = 0; i < all.size(); ++i)
    net.loop().spawn(looks_later(
        net, all[i], time::milliseconds(static_cast<int>(i)) + (i + 1 == all.size() ? then : 0_s)));
  for (const one_look& each : all)
    while (!each.over)
      (void)co_await net.loop().sleep_for(10_ms);
  co_return all.back().got;
}
// The same from the start on, with the questions that were asked.
struct behind {
  looked good;
  unsigned questions = 0;
};
behind good_behind(int broken, time::duration then, time::duration up) {
  office_with_lab in;
  in.office.name_server.broken = "broken.example";
  in.office.name_server.mode = reply::server_failure;
  in.office.loop.spawn(line_comes_up(in, up));
  const looked good = net::run(in.net, [&](auto& on) { return looks_behind(on, broken, then); });
  return {good, in.office.name_server.queries};
}
} // namespace

TEST_CASE("machine: a good name is found however many broken ones wait for the name server's line "
          "before it") {
  for (const auto up : {4_s, 7_s, 12_s, 34_s})
    for (const int broken : {1, 3, 5, 8, 12}) {
      const behind told = good_behind(broken, 0_s, up);
      CHECK_EQ(told.good.code, dns::status::ok);
      CHECK(told.good.seconds < 37);
      // Each asks at the start, in the last turn and once more when the line is known to be up,
      // and there are four turns before the last.
      CHECK(told.questions <= 3 * (static_cast<unsigned>(broken) + 1) + 4);
    }
}

TEST_CASE("machine: a lookup that has asked less than the others has its turn before them") {
  // Three broken ones have had a turn each when the good one comes, some 13 s after the start.
  const behind told = good_behind(3, 13_s, 14_s);
  CHECK_EQ(told.good.code, dns::status::ok);
  CHECK(told.good.seconds < 8); // at the turn after some 20 s, and not at the last
}

TEST_CASE("machine: a lookup that has just failed again when another one shows that the line is up "
          "asks once more") {
  office_with_lab in;
  in.office.name_server.hosts[2] = {.name = "two.example", .address = net::testing::addr(78)};
  in.office.name_server.mode = reply::server_failure;
  in.office.loop.spawn(line_comes_up(in, 22_s));
  const auto told = net::run(in.net, [](auto& on) -> task<std::array<looked, 2>> {
    return [](machine_type& net) -> task<std::array<looked, 2>> {
      // The first asked after some 20 s, and its failure is held until some 36 s.
      std::array<one_look, 2> both{one_look{"lab.example"}, one_look{"two.example"}};
      net.loop().spawn(looks_later(net, both[0], 0_s));
      net.loop().spawn(looks_later(net, both[1], 23_s));
      for (const one_look& each : both)
        while (!each.over)
          (void)co_await net.loop().sleep_for(10_ms);
      co_return std::array{both[0].got, both[1].got};
    }(on);
  });
  CHECK_EQ(told[0].code, dns::status::ok);
  CHECK(told[0].seconds < 25);
  CHECK_EQ(told[1].code, dns::status::ok);
}

TEST_CASE("machine: a name server's line that comes up after the last question, some 36 s after "
          "the start, is missed, and a lookup after that finds its name") {
  office_with_lab in;
  in.office.name_server.mode = reply::server_failure;
  in.office.loop.spawn(line_comes_up(in, 38_s));
  net::run(in.net, [](auto& on) -> task<void> {
    return [](machine_type& net) -> task<void> {
      const looked first = co_await looks_up(net, "lab.example");
      CHECK_EQ(first.code, dns::status::server_failure);
      CHECK(first.seconds > 34);
      CHECK(first.seconds < 38);
      (void)co_await net.loop().sleep_for(20_s);
      const looked second = co_await looks_up(net, "lab.example");
      CHECK_EQ(second.code, dns::status::ok);
      CHECK(second.seconds < 1);
    }(on);
  });
  CHECK(in.office.name_server.queries <= 8u);
}

TEST_CASE("machine: a lookup that waits for a name server's line ends at once when it is stopped, "
          "and one beside it has its turn") {
  office_with_lab in;
  in.office.name_server.mode = reply::server_failure;
  in.office.loop.spawn(line_comes_up(in, 10_s));
  net::run(in.net, [](auto& on) -> task<void> {
    return [](machine_type& net) -> task<void> {
      io::cancel_source stop;
      const auto stops = [](machine_type& at, io::cancel_source& it) -> task<double> {
        (void)co_await at.loop().sleep_for(7_s);
        it.request_cancel();
        co_return 0;
      };
      const auto [first, other, unused] =
          co_await when_all(looks_up(net, "lab.example", stop.token()),
                            looks_up(net, "lab.example"), stops(net, stop));
      CHECK_EQ(first.code, dns::status::canceled);
      CHECK(first.seconds < 7.1);
      CHECK_EQ(other.code, dns::status::ok);
      CHECK(other.seconds < 22);
      (void)unused;
    }(on);
  });
}

namespace {
// A lookup that its owner may destroy while it waits.
struct dropped {
  struct promise_type : async_frame {
    dropped get_return_object() {
      return dropped{std::coroutine_handle<promise_type>::from_promise(*this)};
    }
    static std::suspend_never initial_suspend() noexcept { return {}; }
    static std::suspend_always final_suspend() noexcept { return {}; }
    static void return_void() noexcept {}
    static void unhandled_exception() { throw; }
  };
  explicit dropped(std::coroutine_handle<promise_type> made) : handle(made) {}
  dropped(const dropped&) = delete;
  ~dropped() { handle.destroy(); }
  std::coroutine_handle<promise_type> handle;
};
dropped looks_until_dropped(machine_type& net) { (void)co_await looks_up(net, "lab.example"); }
task<double> drops_one(machine_type& net, time::duration after) {
  const dropped first = looks_until_dropped(net);
  (void)co_await net.loop().sleep_for(after);
  co_return 0;
}
} // namespace

TEST_CASE("machine: a lookup that is destroyed while it waits for a name server's line, or asks, "
          "holds up no other") {
  for (time::duration at = 3500_ms; at < 11500_ms; at += 200_ms) {
    office_with_lab in;
    in.office.name_server.mode = reply::server_failure;
    in.office.loop.spawn(line_comes_up(in, 10_s));
    net::run(in.net, [at](auto& on) -> task<void> {
      return [](machine_type& net, time::duration after) -> task<void> {
        const auto [unused, other] =
            co_await when_all(drops_one(net, after), looks_up(net, "lab.example"));
        (void)unused;
        CHECK_EQ(other.code, dns::status::ok);
        CHECK(other.seconds < 22);
      }(on, at);
    });
  }
}

TEST_CASE("machine: in another network its name server's line may not be up yet either") {
  // The first network's server had said something, or could not for longer than anybody waited.
  for (const bool said : {true, false}) {
    office_with_lab in;
    in.office.name_server.mode = said ? reply::answer : reply::server_failure;
    const auto told = net::run(in.net, [&in, said](auto& on) -> task<looked> {
      return [](machine_type& net, office_with_lab& all, bool ok) -> task<looked> {
        const looked before = co_await looks_up(net, "lab.example");
        CHECK_EQ(before.code, ok ? dns::status::ok : dns::status::server_failure);
        net.card().unplug();
        (void)co_await net.loop().sleep_for(15_s);
        all.office.name_server.mode = reply::server_failure;
        net.card().plug_in();
        all.office.loop.spawn(line_comes_up(all, 10_s));
        (void)co_await net.loop().sleep_for(1_s); // until the machine has seen it
        co_return co_await looks_up(net, "lab.example");
      }(on, in, said);
    });
    CHECK_EQ(told.code, dns::status::ok);
    CHECK(told.seconds > 9);
    CHECK(told.seconds < 20);
  }
}

TEST_CASE("machine: lookups that wait for a name server's line after a network whose name server "
          "never could say have their turns as in the first") {
  for (const int broken : {1, 5, 12}) {
    office_with_lab in;
    in.office.name_server.broken = "broken.example";
    in.office.name_server.mode = reply::server_failure;
    const auto told = net::run(in.net, [&in, broken](auto& on) -> task<looked> {
      return [](machine_type& net, office_with_lab& all, int count) -> task<looked> {
        const looked before = co_await looks_up(net, "lab.example");
        CHECK_EQ(before.code, dns::status::server_failure);
        net.card().unplug();
        (void)co_await net.loop().sleep_for(15_s);
        net.card().plug_in();
        all.office.loop.spawn(line_comes_up(all, 30_s));
        (void)co_await net.loop().sleep_for(1_s); // until the machine has seen it
        co_return co_await looks_behind(net, count);
      }(on, in, broken);
    });
    CHECK_EQ(told.code, dns::status::ok);
    CHECK(told.seconds > 28);
  }
}

TEST_CASE("machine: lookups that wait for a name server's line all end when the cable is out for "
          "longer than anybody waits for one") {
  office_with_lab in;
  in.office.name_server.mode = reply::server_failure;
  std::vector<one_look> all(5, one_look{"lab.example"});
  net::run(in.net, [&all](auto& on) -> task<void> { // it waits for whatever is spawned
    return [](machine_type& net, std::vector<one_look>& looks) -> task<void> {
      for (one_look& each : looks)
        net.loop().spawn(looks_later(net, each, 0_s));
      (void)co_await net.loop().sleep_for(9_s);
      net.card().unplug();
    }(on, all);
  });
  for (const one_look& each : all) {
    CHECK_EQ(each.got.code, dns::status::no_servers);
    // The cable is waited for until some 19 s after the start, and then a question may be out.
    CHECK(each.got.seconds < 23);
  }
}

TEST_CASE("machine: a lookup that waits for a name server's line when the machine leaves ends") {
  office_with_lab in;
  in.office.name_server.mode = reply::server_failure;
  one_look left{"lab.example"};
  net::run(in.net, [&left](auto& on) -> task<void> {
    return [](machine_type& net, one_look& it) -> task<void> {
      start_detached(looks_later(net, it, 0_s)); // for a spawned one the machine would stay
      (void)co_await net.loop().sleep_for(13_s); // its next turn is some 20 s after the start
    }(on, left);
  });
  in.office.run_for(1_s);
  CHECK(left.over);
  CHECK_EQ(left.got.code, dns::status::no_servers);
  CHECK(left.got.seconds < 14);
}

TEST_CASE("machine: a pool of servers with IPv6 addresses does not wait for an IPv4 one") {
  office_with_lab in;
  in.with_router();
  in.office.dhcp.now = manner::silent;
  net::run(in.net, [](auto& on) -> task<void> {
    return [](machine_type& net) -> task<void> {
      auto names = net.resolver();
      const time::instant began = net.loop().now();
      dns::named_pool<machine_type::resolver_type> pool(names, "lab.example", 123);
      std::array<io::ipv6_endpoint, 4> out;
      const auto got = co_await pool.resolve_all(out, {});
      REQUIRE(got.has_value());
      CHECK_EQ(got->count, 2u); // the IPv4 one too: it may be of use later
      CHECK(out[0].address() == lab6_address);
      CHECK(out[1].address().is_v4_mapped());
      CHECK(since(net, began) < 6);
    }(on);
  });
}
