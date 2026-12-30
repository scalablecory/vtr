// joined_network.hpp with a joiner that this file plays: what a connect to a database gets from it,
// and what a stranger at the same port gets.
#include "../joined_network.hpp"

#include <array>
#include <coroutine>
#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/coro/when_all.hpp>
#include <vtr/exec/when_all.hpp>
#include <vtr/exec/when_any.hpp>
#include <vtr/net/network.hpp>
#include <vtr/net/run.hpp>
#include <vtr/net/testing/made_up_network.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;

namespace {

using machine = shop::joined_network<net::testing::made_up_network>;
using stream = machine::stream_type;
using places = shop::waiting_connections<stream>;

static_assert(net::network<machine>);

constexpr io::ipv6_endpoint door{io::ipv6_address::mapped(*io::parse_ipv4("127.0.0.1")), 5900};
const std::string joiners(32, 'J'), machines(32, 'M');

shop::joining_secrets secrets() {
  std::string text;
  for (int i = 0; i < 32; ++i)
    text += "4a"; // J
  for (int i = 0; i < 32; ++i)
    text += "4D"; // M
  return *shop::joining_secrets::from_text(text);
}

task<stream> call(machine& net) {
  auto made = co_await net.connect(door);
  REQUIRE(made.has_value());
  co_return std::move(*made);
}

task<void> say(stream& to, std::string text) {
  auto bytes = lease::borrow(std::as_writable_bytes(std::span(text)));
  bytes.commit(text.size());
  const auto sent = co_await io::write_all(to, std::move(bytes), {}, io::write_option::flush);
  CHECK(sent.status.has_value());
}

// What comes until there are `size` bytes, or the other side has hung up.
task<std::string> hear(stream& from, std::size_t size) {
  std::string out;
  while (out.size() < size) {
    std::array<std::byte, 64> room;
    const std::size_t most = std::min(room.size(), size - out.size());
    std::size_t got = 0;
    try {
      got = (co_await from.read(lease::borrow(std::span(room).first(most)))).status.value_or(0);
    } catch (const connection_failure&) {
    }
    if (got == 0)
      break;
    out.append(reinterpret_cast<const char*>(room.data()), got);
  }
  co_return out;
}

// The joiner's side up to where it waits.
task<stream> wait_there(machine& net, char which) {
  stream mine = co_await call(net);
  co_await say(mine, joiners + which);
  co_return std::move(mine);
}

// The joiner's side of a connect that takes this one.
task<void> agree(stream& mine) {
  CHECK_EQ(co_await hear(mine, 32), machines);
  co_await say(mine, "K");
}

// Runs `program` beside the port, and until it ends.
template <class Program>
void with_the_port(machine& net, Program program) {
  net::run(net, [&](machine& on) -> task<void> {
    auto listener = on.listen(door);
    co_await exec::when_any(
        [&](io::cancel_token stop) { return on.waiting().serve(listener, stop); },
        [&](io::cancel_token) { return program(on); });
  });
}

// How a connect ended, and after how long.
struct ended {
  std::string how;
  time::duration after;
  bool operator==(const ended&) const = default;
};
task<ended> try_to_connect(machine& net, io::ipv6_endpoint to, io::cancel_token stop = {}) {
  const time::instant begun = net.loop().now();
  std::string how;
  try {
    const auto made = co_await net.connect(to, stop);
    how = made ? "connected" : made.error() == io::error::canceled ? "stopped" : "no room";
  } catch (const connection_failure& e) {
    how = e.is(errc::timed_out) ? "timed out" : e.is(errc::connection_refused) ? "refused" : "?";
  }
  co_return ended{how, net.loop().now() - begun};
}

task<void> pause(machine& net, time::duration how_long) {
  (void)co_await net.loop().sleep_for(how_long);
}

// The first one that is asked has an end that came at that very moment: a read that is stopped then
// tells the end. The made-up network never has both at once.
struct ends_when_asked : stream {
  using base = machine::stream_type;
  ends_when_asked(base&& from, bool* first) : base(std::move(from)), first_(first) {}
  struct reading {
    decltype(std::declval<base&>().read(lease(), io::cancel_token())) inner;
    bool* first;
    bool await_ready() noexcept { return inner.await_ready(); }
    auto await_suspend(std::coroutine_handle<> who) noexcept { return inner.await_suspend(who); }
    io::completion<std::size_t> await_resume() {
      auto got = inner.await_resume();
      if (!got.status && got.status.error() == io::error::canceled && std::exchange(*first, false))
        got.status = 0;
      return got;
    }
  };
  reading read(lease into, io::cancel_token stop = {}) {
    return {base::read(std::move(into), stop), first_};
  }

private:
  bool* first_;
};
struct doorman {
  machine::listener_type at;
  bool first = true;
  task<io::outcome<ends_when_asked>> accept(io::cancel_token stop) {
    auto caller = co_await at.accept(stop);
    if (!caller)
      co_return std::unexpected(caller.error());
    co_return ends_when_asked(std::move(*caller), &first);
  }
};

} // namespace

TEST_CASE("joined network: a connect to the database takes a connection that waits, and the bytes "
          "go both ways") {
  machine net(secrets());
  with_the_port(net, [](machine& on) -> task<void> {
    stream joiner = co_await wait_there(on, 'p');
    co_await pause(on, 5_s);
    CHECK_EQ(on.waiting().waiting(), 1u);
    auto [made, agreed] = co_await when_all(on.connect(machine::postgres), agree(joiner));
    REQUIRE(made.has_value());
    CHECK_EQ(on.waiting().waiting(), 0u);
    co_await say(*made, "select");
    CHECK_EQ(co_await hear(joiner, 6), "select");
    co_await say(joiner, "42 rows");
    CHECK_EQ(co_await hear(*made, 7), "42 rows");
    joiner.close(); // the database has hung up
    CHECK_EQ(co_await hear(*made, 1), "");
  });
}

TEST_CASE("joined network: connects that come before the joiner wait for it, and get theirs in the "
          "order they came") {
  machine net(secrets());
  with_the_port(net, [](machine& on) -> task<void> {
    std::vector<int> order;
    const auto connects = [&](int which) -> task<void> {
      co_await pause(on, time::milliseconds(which));
      const auto made = co_await on.connect(machine::postgres);
      CHECK(made.has_value());
      order.push_back(which);
    };
    const auto joins = [&](int which) -> task<void> {
      co_await pause(on, time::seconds(1 + which));
      stream joiner = co_await wait_there(on, 'p');
      co_await agree(joiner);
      co_await pause(on, 1_s);
    };
    co_await when_all(connects(0), connects(1), connects(2), joins(0), joins(1), joins(2));
    CHECK(order == (std::vector{0, 1, 2}));
  });
}

TEST_CASE("joined network: each database has its own waiting connections") {
  machine net(secrets());
  with_the_port(net, [](machine& on) -> task<void> {
    stream for_postgres = co_await wait_there(on, 'p');
    stream for_memcached = co_await wait_there(on, 'm');
    co_await pause(on, 1_s);
    auto [made, agreed] = co_await when_all(on.connect(machine::memcached), agree(for_memcached));
    CHECK(made.has_value());
    CHECK_EQ(on.waiting().waiting(), 1u);
    // None is left for memcached, and PostgreSQL's is not taken for it.
    CHECK(co_await try_to_connect(on, machine::memcached) == ended({"timed out", 10_s}));
    CHECK_EQ(on.waiting().waiting(), 1u);
  });
}

TEST_CASE(
    "joined network: who does not know the secret, or says less or something else, is hung up "
    "on and learns nothing") {
  machine net(secrets());
  with_the_port(net, [](machine& on) -> task<void> {
    std::string last_wrong = joiners, first_wrong = joiners;
    last_wrong.back() = 'K';
    first_wrong.front() = 'K';
    for (const std::string& said : {std::string(), joiners, machines + "p", last_wrong + "p",
                                    first_wrong + "p", joiners + "x", joiners + '\0',
                                    std::string("GET / HTTP/1.1\r\nHost: shop.example\r\n\r\n")}) {
      stream stranger = co_await call(on);
      if (!said.empty())
        co_await say(stranger, said);
      const time::instant begun = on.loop().now();
      CHECK_EQ(co_await hear(stranger, 1), "");
      CHECK(on.loop().now() - begun < 1100_ms);
      CHECK_EQ(on.waiting().waiting(), 0u);
    }
    CHECK(co_await try_to_connect(on, machine::postgres) == ended({"timed out", 10_s}));
  });
}

TEST_CASE("joined network: a caller that resets its connection harms nobody else") {
  machine net(secrets());
  with_the_port(net, [](machine& on) -> task<void> {
    for (const std::string& said : {std::string(), joiners, joiners + "p"}) {
      stream caller = co_await call(on);
      if (!said.empty())
        co_await say(caller, said);
      co_await pause(on, 100_ms);
      caller.abort();
      co_await pause(on, 100_ms);
    }
    CHECK_EQ(on.waiting().waiting(), 0u);
    stream joiner = co_await wait_there(on, 'p');
    auto [made, agreed] = co_await when_all(on.connect(machine::postgres), agree(joiner));
    CHECK(made.has_value());
  });
}

TEST_CASE("joined network: a joiner that hangs up, or answers something else, has not reached the "
          "database, and one that is silent has 10 s") {
  machine net(secrets());
  with_the_port(net, [](machine& on) -> task<void> {
    const auto answers = [](stream& joiner, std::string text) -> task<void> {
      CHECK_EQ(co_await hear(joiner, 32), machines);
      if (text.empty())
        joiner.close();
      else
        co_await say(joiner, text);
    };
    for (const std::string text : {"", "k"}) {
      stream joiner = co_await wait_there(on, 'p');
      co_await pause(on, 1_s);
      auto [how, done] =
          co_await when_all(try_to_connect(on, machine::postgres), answers(joiner, text));
      CHECK_EQ(how.how, "refused");
      CHECK(how.after < 100_ms);
    }
    stream silent = co_await wait_there(on, 'p');
    co_await pause(on, 1_s);
    CHECK(co_await try_to_connect(on, machine::postgres) == ended({"timed out", 10_s}));
  });
}

TEST_CASE("joined network: a waiting connection that ended or said something unasked is given to "
          "nobody") {
  machine net(secrets());
  with_the_port(net, [](machine& on) -> task<void> {
    stream gone = co_await wait_there(on, 'p');
    stream loud = co_await wait_there(on, 'p');
    stream good = co_await wait_there(on, 'p');
    co_await pause(on, 1_s);
    gone.close();
    co_await say(loud, "K");
    co_await pause(on, 1_s);
    CHECK_EQ(on.waiting().waiting(), 1u);
    CHECK_EQ(co_await hear(loud, 1), "");
    auto [made, agreed] = co_await when_all(on.connect(machine::postgres), agree(good));
    CHECK(made.has_value());
  });
}

TEST_CASE("joined network: one that ends as it is asked for costs a connect no wait") {
  machine net(secrets());
  with_the_port(net, [](machine& on) -> task<void> {
    // Its end may be on the way when the connect asks: a sweep, as the moment is not known. Asked
    // before its end came, it is refused, and the next connect gets the other one.
    // The way to the machine itself takes 50 us there.
    for (int us = 0; us <= 100; us += 5) {
      stream gone = co_await wait_there(on, 'p');
      stream good = co_await wait_there(on, 'p');
      co_await pause(on, 1_s);
      const auto connects = [&]() -> task<int> {
        for (int tries = 1;; ++tries) {
          const auto how = co_await try_to_connect(on, machine::postgres);
          CHECK(how.after < 100_ms);
          if (how.how == "connected" || tries == 3)
            co_return tries;
          CHECK_EQ(how.how, "refused");
        }
      };
      gone.close();
      co_await pause(on, time::microseconds(us));
      auto [tries, agreed] = co_await when_all(connects(), agree(good));
      CHECK(tries <= 2);
      CHECK_EQ(on.waiting().waiting(), 0u);
    }
  });
}

TEST_CASE("joined network: one whose end is there and not yet seen when it is asked passes the "
          "connect on") {
  machine net(secrets());
  net::run(net, [](machine& on) -> task<void> {
    shop::waiting_connections<ends_when_asked> waiting(on.loop(), secrets());
    doorman listener{on.listen(door)};
    const auto connects = [&](io::cancel_token) -> task<void> {
      stream gone = co_await wait_there(on, 'p');
      stream good = co_await wait_there(on, 'p');
      co_await pause(on, 1_s);
      CHECK_EQ(waiting.waiting(), 2u);
      const time::instant begun = on.loop().now();
      auto [made, agreed] = co_await when_all(waiting.take('p', {}), agree(good));
      CHECK(made.has_value());
      CHECK(on.loop().now() - begun < 100_ms);
      CHECK_EQ(waiting.waiting(), 0u);
    };
    co_await exec::when_any([&](io::cancel_token stop) { return waiting.serve(listener, stop); },
                            connects);
  });
}

TEST_CASE("joined network: a connect that is stopped ends at once, and leaves the waiting one") {
  machine net(secrets());
  with_the_port(net, [](machine& on) -> task<void> {
    const auto stopped_after = [&](time::duration wait) -> task<ended> {
      io::cancel_source stop;
      const exec::executor::deadline then(on.loop(), stop, on.loop().now() + wait);
      co_return co_await try_to_connect(on, machine::postgres, stop.token());
    };
    CHECK(co_await stopped_after(3_s) == ended({"stopped", 3_s})); // nobody is there
    io::cancel_source before;
    before.request_cancel();
    stream joiner = co_await wait_there(on, 'p');
    co_await pause(on, 1_s);
    CHECK(co_await try_to_connect(on, machine::postgres, before.token()) ==
          ended({"stopped", 0_s}));
    co_await pause(on, 1_s);
    CHECK_EQ(on.waiting().waiting(), 1u);
    CHECK(co_await stopped_after(3_s) == ended({"stopped", 3_s})); // it does not say 'K'
  });
}

TEST_CASE(
    "joined network: a connect that is given a connection and stopped at one moment closes it, "
    "and the joiner learns nothing") {
  machine net(secrets());
  with_the_port(net, [](machine& on) -> task<void> {
    int both = 0;
    // The joiner's words take 50 us to the machine: a sweep of the stop around their arrival.
    for (int us = 40; us <= 60; ++us) {
      stream joiner = co_await call(on);
      co_await pause(on, 1_s);
      const auto connects = [&]() -> task<ended> {
        io::cancel_source stop;
        const exec::executor::deadline then(on.loop(), stop,
                                            on.loop().now() + time::microseconds(us));
        co_return co_await try_to_connect(on, machine::postgres, stop.token());
      };
      auto [how, said] = co_await when_all(connects(), say(joiner, joiners + 'p'));
      CHECK_EQ(how.how, "stopped");
      co_await pause(on, 1_s);
      if (on.waiting().waiting() == 0 && (co_await hear(joiner, 1)).empty())
        ++both;
      joiner.close();
      co_await pause(on, 1_s);
      CHECK_EQ(on.waiting().waiting(), 0u);
    }
    CHECK(both > 0);
  });
}

TEST_CASE("joined network: silent strangers keep the joiner out for no more than a second") {
  machine net(secrets());
  with_the_port(net, [](machine& on) -> task<void> {
    std::vector<stream> strangers;
    for (std::size_t i = 0; i < places::most_unproven; ++i)
      strangers.push_back(co_await call(on));
    stream joiner = co_await wait_there(on, 'p');
    co_await pause(on, 500_ms);
    CHECK_EQ(on.waiting().waiting(), 0u); // the bound holds
    co_await pause(on, 600_ms);
    CHECK_EQ(on.waiting().waiting(), 1u);
  });
}

TEST_CASE("joined network: at most 256 wait") {
  machine net(secrets());
  with_the_port(net, [](machine& on) -> task<void> {
    std::vector<stream> all;
    for (std::size_t i = 0; i < places::most_waiting; ++i)
      all.push_back(co_await wait_there(on, i % 2 ? 'p' : 'm'));
    stream one_more = co_await wait_there(on, 'p');
    CHECK_EQ(co_await hear(one_more, 1), "");
    CHECK_EQ(on.waiting().waiting(), places::most_waiting);
  });
}

TEST_CASE("joined network: at the end of `serve` the waiting ones are closed and connects fail") {
  machine net(secrets());
  net::run(net, [](machine& on) -> task<void> {
    std::optional<stream> joiner;
    std::optional<ended> early;
    const auto connects = [&](io::cancel_token) -> task<void> {
      early = co_await try_to_connect(on, machine::memcached);
    };
    {
      auto listener = on.listen(door);
      const auto serves = [&](io::cancel_token) -> task<void> {
        io::cancel_source end;
        const exec::executor::deadline soon(on.loop(), end, on.loop().now() + 2_s);
        co_await on.waiting().serve(listener, end.token());
      };
      const auto joins = [&](io::cancel_token) -> task<void> {
        joiner = co_await wait_there(on, 'p');
      };
      co_await exec::when_all(serves, connects, joins);
    }
    CHECK(early == ended({"refused", 2_s}));
    CHECK_EQ(on.waiting().waiting(), 0u);
    CHECK_EQ(co_await hear(*joiner, 1), "");
    CHECK(co_await try_to_connect(on, machine::postgres) == ended({"refused", 0_s}));
  });
}

TEST_CASE("joined network: it is deserted after a minute without a joiner, 10 s after the last one "
          "went, and at once when the joiner says so") {
  machine net(secrets());
  with_the_port(net, [](machine& on) -> task<void> {
    const auto deserted_after = [&]() -> task<double> {
      const time::instant begun = on.loop().now();
      shop::joiner_patience patience;
      patience.begins(begun);
      co_await on.waiting().until_deserted(patience, {});
      co_return static_cast<double>((on.loop().now() - begun).ns) / 1e9;
    };
    const double nobody = co_await deserted_after();
    CHECK(nobody >= 60 && nobody < 61.5);

    const auto stays = [&](time::duration how_long) -> task<void> {
      stream joiner = co_await wait_there(on, 'p');
      co_await pause(on, how_long);
    };
    auto [after, gone] = co_await when_all(deserted_after(), stays(300_s));
    CHECK(after >= 310 - 1.5 && after < 311.5);

    const auto says_so = [&]() -> task<void> {
      co_await pause(on, 7_s);
      stream joiner = co_await wait_there(on, 'e');
      joiner.close(); // it waits for no answer
    };
    auto [told, said] = co_await when_all(deserted_after(), says_so());
    CHECK(told >= 7 && told < 7.2);
  });
}

TEST_CASE("joined network: a core whose joiner has gone goes on while one waits at another core") {
  machine net(secrets());
  with_the_port(net, [](machine& on) -> task<void> {
    shop::waiting_connections<stream> another_core(on.loop(), secrets());
    shop::joiner_patience patience;
    std::optional<time::instant> ended_at;
    const auto the_other = [&]() -> task<void> {
      co_await another_core.until_deserted(patience, {});
      ended_at = on.loop().now();
    };
    const auto joins = [&]() -> task<void> {
      // Nothing begins before the address is told, however long that takes.
      co_await pause(on, 100_s);
      CHECK(!ended_at.has_value());
      patience.begins(on.loop().now());
      stream joiner = co_await wait_there(on, 'p');
      co_await pause(on, 200_s);
      CHECK(!ended_at.has_value());
    };
    const time::instant begun = on.loop().now();
    co_await when_all(the_other(), on.waiting().until_deserted(patience, {}), joins());
    REQUIRE(ended_at.has_value());
    const double after = static_cast<double>((*ended_at - begun).ns) / 1e9;
    CHECK(after >= 310 - 1.5 && after < 311.5);
  });
}

TEST_CASE("joined network: each core has one of the ports, at which the network finds it") {
  for (std::size_t cores = 1; cores <= shop::most_parked_cores; ++cores)
    for (const std::uint32_t first : {49152u, 49153u, 50007u, 65536u - 8}) {
      const auto port = static_cast<std::uint16_t>(first);
      CHECK(shop::has_parked_ports(port, cores));
      std::vector<bool> taken(cores);
      for (std::size_t core = 0; core < cores; ++core) {
        const std::uint16_t its = shop::parked_port(port, core, cores);
        REQUIRE(its >= first && its < first + cores);
        CHECK(!taken[its - first]);
        taken[its - first] = true;
        CHECK_EQ(its % cores, core);
      }
    }
  CHECK(shop::has_parked_ports(80, 1));
  CHECK(!shop::has_parked_ports(49151, 2));
  CHECK(!shop::has_parked_ports(65535, 2));
  CHECK(shop::has_parked_ports(65534, 2));
  CHECK(!shop::has_parked_ports(50000, 9));
}

TEST_CASE("joined network: without the secrets no connect waits for a joiner") {
  machine net(std::nullopt);
  net::run(net, [](machine& on) -> task<void> {
    auto elsewhere = on.listen({door.address(), 80});
    CHECK_EQ((co_await try_to_connect(on, {door.address(), 80})).how, "connected");
    CHECK((co_await try_to_connect(on, machine::postgres)).how != "connected");
  });
}

TEST_CASE("joined network: every other address is the machine's") {
  machine net(secrets());
  with_the_port(net, [](machine& on) -> task<void> {
    auto elsewhere = on.listen({door.address(), 80});
    CHECK_EQ((co_await try_to_connect(on, {door.address(), 80})).how, "connected");
    CHECK_EQ((co_await try_to_connect(on, {door.address(), 81})).how, "refused");
  });
}

TEST_CASE("joined network: the secrets are 128 hexadecimal digits") {
  const std::string right(128, 'a');
  CHECK(shop::joining_secrets::from_text(right).has_value());
  CHECK(secrets().joiner != secrets().machine);
  CHECK(!shop::joining_secrets::from_text(right + "a"));
  CHECK(!shop::joining_secrets::from_text(std::string_view(right).substr(1)));
  CHECK(!shop::joining_secrets::from_text(""));
  for (const std::size_t at : {0, 63, 64, 127}) {
    std::string wrong = right;
    wrong[at] = 'g';
    CHECK(!shop::joining_secrets::from_text(wrong));
  }
}
