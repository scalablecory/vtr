// ntp::ask on a made_up_network.
#include <cstdint>
#include <optional>
#include <string_view>
#include <vtr/exec/with_scope.hpp>
#include <vtr/io/within.hpp>
#include <vtr/net/testing/made_up_network.hpp>
#include <vtr/ntp/ask.hpp>
#include <vtr/ntp/testing/time_server.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::literals;
using net::testing::expect_failure;
using net::testing::made_up_network;
using ntp::ask_error;
using ntp::testing::time_server;
using timebase::ahead;

namespace {

ntp::compared_answer ask(made_up_network& net, std::string_view server, ntp::ask_options how = {}) {
  return net::run(net, [&](auto& on) { return ntp::ask(on, server, how); });
}
bool about(double x, double y) { return x - y < 0.0006 && y - x < 0.0006; }
task<void> ask_often(made_up_network& net, const char* server, double behind) {
  for (int i = 0; i < 20; ++i) {
    const auto told = co_await ntp::ask(net, server);
    CHECK(about(told.offset.behind().seconds(), behind));
  }
}

} // namespace

TEST_CASE("ntp-keeper: a server says how far this computer's clock is behind, or ahead") {
  made_up_network net;
  const time_server right(net, "right.example");
  const time_server early(net, "early.example", {.clock = ahead(1234_ms)});
  const time_server late(net, "late.example", {.clock = timebase::behind(24_h)});
  CHECK(about(ask(net, "right.example").offset.behind().seconds(), 0));
  CHECK(about(ask(net, "early.example").offset.behind().seconds(), 1.234));
  const auto told = ask(net, "late.example");
  CHECK(about(told.offset.ahead().seconds(), 86400));
  CHECK_EQ(told.at(told.when).utc().posix,
           static_cast<std::int64_t>(net.wall_clock().unix_ms() / 1000) - 86400);
  CHECK(told.error > 10_ms && told.error < 13_ms);
  CHECK(told.server == net.address_of("late.example"));
}

TEST_CASE("ntp-keeper: a clock is right when it is off by no more than the answer's error") {
  made_up_network net;
  time_server lab(net, "lab.example");
  CHECK(ask(net, "lab.example").clock_is_right());
  lab.how.clock = ahead(11_ms); // the error is over 12 ms, as the case above has it
  CHECK(ask(net, "lab.example").clock_is_right());
  lab.how.clock = timebase::behind(11_ms);
  CHECK(ask(net, "lab.example").clock_is_right());
  lab.how.clock = ahead(14_ms);
  CHECK(!ask(net, "lab.example").clock_is_right());
  lab.how.clock = timebase::behind(14_ms);
  CHECK(!ask(net, "lab.example").clock_is_right());
}

TEST_CASE("ntp-keeper: an answer takes one datagram and one round trip") {
  made_up_network net;
  const time_server lab(net, "lab.example");
  const time::instant begin = net.loop().now();
  (void)ask(net, "lab.example");
  CHECK_EQ(lab.asked(), 1u);
  CHECK(net.loop().now() - begin < 50_ms); // with the lookup
}

TEST_CASE("ntp-keeper: a lost datagram costs a second, or two where the name has one address") {
  made_up_network net;
  time_server lab(net, "lab.example", {.loses = 1});
  time::instant begin = net.loop().now();
  (void)ask(net, "lab.example");
  CHECK_EQ(lab.asked(), 2u);
  CHECK(net.loop().now() - begin > 1_s && net.loop().now() - begin < 1100_ms);

  lab.how.loses = 1;
  begin = net.loop().now();
  (void)ask(net, "198.18.0.1");
  CHECK_EQ(lab.asked(), 4u);
  CHECK(net.loop().now() - begin > 2_s && net.loop().now() - begin < 2100_ms);
}

TEST_CASE("ntp-keeper: answers that come several times count once") {
  made_up_network net;
  const time_server lab(net, "lab.example", {.times = 3});
  const auto told = ask(net, "lab.example", {.exchanges = 3});
  CHECK(about(told.offset.behind().seconds(), 0));
  CHECK_EQ(lab.asked(), 3u);
}

TEST_CASE("ntp-keeper: a server that thinks for a second is right all the same") {
  made_up_network net;
  const time_server slow(net, "slow.example", {.clock = ahead(5_s), .thinks = 1_s});
  const auto told = ask(net, "slow.example");
  CHECK(about(told.offset.behind().seconds(), 5));
  CHECK(told.round_trip < 25_ms);
}

TEST_CASE("ntp-keeper: a way back that is longer than the way there is within the error") {
  made_up_network net;
  time_server lab(net, "lab.example", {.detour = 100_ms});
  const auto one = ask(net, "lab.example");
  CHECK(about(one.offset.behind().seconds(), -0.05)); // half of the detour
  CHECK(one.error > 60_ms && one.error < 63_ms);
  CHECK(one.clock_is_right());

  lab.how.detour = 100_ms; // of the first answer alone, so another one counts
  const auto best = ask(net, "lab.example", {.exchanges = 2});
  CHECK(about(best.offset.behind().seconds(), 0));
  CHECK(best.error < 13_ms);
}

TEST_CASE("ntp-keeper: the date does not matter,not 2036 either, nor how wrong this clock is") {
  for (const int year : {1980, 2026, 2036, 2099}) {
    made_up_network net;
    net.set_date(year, 2, 7);
    const time_server lab(net, "lab.example", {.clock = ahead(24_h)});
    CHECK(about(ask(net, "lab.example").offset.behind().seconds(), 86400));
  }
}

TEST_CASE("ntp-keeper: each trouble has its own error") {
  made_up_network net;
  net.add_host("silent.example");
  expect_failure(
      net, [](auto& on) { return ntp::ask(on, "silent.example"); }, ask_error::nobody_answers);
  for (const char* none : {"nowhere.example", "", "two words", "255.255.255.255"})
    expect_failure(net, [&](auto& on) { return ntp::ask(on, none); }, ask_error::no_such_name);
  expect_failure(net, [](auto& on) { return ntp::ask(on, "lab.local"); }, ask_error::local_name);

  time_server lab(net, "lab.example");
  const auto asks = [](auto& on) { return ntp::ask(on, "lab.example"); };
  const auto says = [&](ask_error why, const std::function<void(ntp::packet&)>& edit) {
    lab.how.edit = edit;
    expect_failure(net, asks, why);
  };
  says(ask_error::asked_too_often, [](auto& p) { p.stratum = 0, p.reference_id = ntp::rate_code; });
  says(ask_error::refuses, [](auto& p) { p.stratum = 0, p.reference_id = ntp::deny_code; });
  says(ask_error::not_synchronized, [](auto& p) { p.leap = 3; });
  says(ask_error::too_uncertain, [](auto& p) { p.root_dispersion = 5u << 16; });
  says(ask_error::clock_jumped, [](auto& p) { p.transmit.seconds += 9; });
  says(ask_error::broken_answer, [](auto& p) { p.transmit = {}; });
  lab.how = {};
  CHECK(about(ask(net, "lab.example").offset.behind().seconds(), 0));

  net.unplug();
  expect_failure(
      net, [&](auto& on) { return ntp::ask(on, "198.18.0.1"); }, ask_error::nobody_answers);
  net.plug_in();
  net.names_silent();
  expect_failure(net, asks, ask_error::names_silent);
}

TEST_CASE("ntp-keeper: options that cannot be are refused before anything is sent") {
  made_up_network net;
  const time_server lab(net, "lab.example");
  const ntp::ask_options table[] = {{.within = 0_s}, {.exchanges = 0}, {.port = 0}};
  for (const ntp::ask_options& bad : table)
    expect_failure(
        net, [&](auto& on) { return ntp::ask(on, "lab.example", bad); }, ask_error::bad_options);
  CHECK_EQ(lab.asked(), 0u);
}

TEST_CASE("ntp-keeper: the call takes as long as it may, and no longer") {
  made_up_network net;
  net.add_host("silent.example");
  const time::instant begin = net.loop().now();
  expect_failure(
      net, [](auto& on) { return ntp::ask(on, "silent.example", {.within = 1500_ms}); },
      ask_error::nobody_answers);
  CHECK_EQ((net.loop().now() - begin).ns, (1500_ms).ns);
}

TEST_CASE("ntp-keeper: another port, another resolver, and an address in place of a name") {
  made_up_network net;
  const time_server lab(net, "lab.example", {.clock = ahead(7_s)}, 1123);
  CHECK(about(ask(net, "lab.example", {.port = 1123}).offset.behind().seconds(), 7));
  CHECK(about(ask(net, "198.18.0.1", {.port = 1123}).offset.behind().seconds(), 7));
  CHECK(about(ask(net, io::text(net.address_of("lab.example")).c_str(), {.port = 1123})
                  .offset.behind()
                  .seconds(),
              7));

  struct one_name { // it finds the lab, whatever it is asked for
    made_up_network::resolver_type below;
    task<dns::result> resolve(const char*, std::uint16_t type, io::cancel_token stop) {
      return below.resolve("lab.example", type, stop);
    }
  };
  const auto told = net::run(net, [](auto& on) -> task<ntp::compared_answer> {
    one_name names{on.resolver()};
    co_return co_await ntp::ask(on, names, "anything", {.port = 1123});
  });
  CHECK(about(told.offset.behind().seconds(), 7));
}

TEST_CASE("ntp-keeper: a call that is stopped gives nothing, at once") {
  made_up_network net;
  net.add_host("silent.example");
  const time_server lab(net, "lab.example");
  net::run(net, [](auto& on) -> task<void> {
    io::cancel_source stop;
    const time::instant begin = on.loop().now();
    {
      exec::executor::deadline soon(on.loop(), stop, begin + 700_ms);
      const auto none = co_await ntp::ask(on, "silent.example", {}, stop.token());
      CHECK(!none.has_value());
      CHECK_EQ((on.loop().now() - begin).ns, (700_ms).ns);
    }
    const auto stopped = co_await ntp::ask(on, "lab.example", {}, stop.token());
    CHECK(!stopped.has_value());
    io::cancel_source not_stopped;
    const auto some = co_await ntp::ask(on, "lab.example", {}, not_stopped.token());
    CHECK(some.has_value());
    const auto by_limit = co_await io::within(on.loop(), 300_ms, [&](io::cancel_token either) {
      return ntp::ask(on, "silent.example", {}, either);
    });
    CHECK(!by_limit.has_value());
  });
}

TEST_CASE("ntp-keeper: many calls at once, each with its own answer") {
  made_up_network net;
  const time_server one(net, "one.example", {.clock = ahead(1_s)});
  const time_server two(net, "two.example", {.clock = ahead(2_s), .thinks = 100_ms});
  net::run(net, [](auto& on) -> task<void> {
    co_await exec::with_scope([&](exec::open_scope& scope) {
      for (int i = 0; i < 5; ++i) {
        scope.start(ask_often(on, "one.example", 1));
        scope.start(ask_often(on, "two.example", 2));
      }
    });
  });
  CHECK_EQ(one.asked(), 100u);
  CHECK_EQ(two.asked(), 100u);
}
