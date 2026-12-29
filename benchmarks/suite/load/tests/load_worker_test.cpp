// What a run says of a server whose every delay is known: on virtual time, so the numbers are
// exact but for the histogram's steps of under 1 %.
#include "../worker.hpp"
#include "stub_server.hpp"

#include <cmath>
#include <cstdint>
#include <string>
#include <utility>
#include <vtr/net/run.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::literals;
using load::testing::behaviour;
using load::testing::good_answer;
using load::testing::served;

namespace {

using network = net::testing::made_up_network;
constexpr std::uint16_t port = 8080;

const load::right_answer hello{.status = 200, .content = "hello"};

load::part a_part() {
  load::part what;
  what.to = io::ipv6_endpoint(io::ipv6_address::loopback(), port);
  what.request = "GET / HTTP/1.1\r\nHost: a\r\n\r\n";
  what.right = &hello;
  what.warm_up = 1_s;
  what.measured = 10_s;
  return what;
}

task<time::instant> after(network& net, time::duration wait) { co_return net.loop().now() + wait; }
// A run alone, whose warm-up begins so long after its connections are open.
task<load::tally> only_load(network& net, const load::part& what, time::duration wait) {
  load::worker<network> work(net, what);
  auto line = [&] { return after(net, wait); };
  co_return co_await work.run(line);
}
task<load::tally> with_server(network& net, const load::part& what, const behaviour& how,
                              served& seen, exec::open_scope& scope) {
  scope.start(load::testing::serve(net, port, how, seen, scope.token()));
  load::tally told = co_await only_load(net, what, 1_s);
  scope.cancel();
  co_return told;
}
// The run and its server on one loop.
task<load::tally> measure(network& net, const load::part& what, const behaviour& how,
                          served& seen) {
  co_return co_await exec::with_scope(
      [&](exec::open_scope& scope) { return with_server(net, what, how, seen, scope); });
}
load::tally run(const load::part& what, const behaviour& how, served& seen) {
  network net;
  return net::run(net, [&](network& on) { return measure(on, what, how, seen); });
}
load::tally run(const load::part& what, const behaviour& how) {
  served seen;
  return run(what, how, seen);
}

double ms(load::histogram::reading read) { return static_cast<double>(read.time.ns) / 1e6; }
bool near(double value, double wanted, double within) { return std::abs(value - wanted) <= within; }
std::uint64_t ends_of(const load::tally& seen) {
  return seen.right + seen.wrong_status + seen.wrong_content + seen.lost + seen.unanswered;
}

// Stands still for a second in the middle of the measured time, which begins 2 s from now.
behaviour stops_for_a_second(network& net) {
  behaviour how;
  how.stands_still = net.loop().now() + 7_s;
  how.stands_still_for = 1_s;
  return how;
}

} // namespace

TEST_CASE("load: with a rate, a server that stands still for a second shows in the percentiles") {
  network net;
  const behaviour how = stops_for_a_second(net);
  load::part what = a_part();
  what.connections = 10;
  what.rate = 1000;
  served seen;
  const load::tally told = net::run(net, [&](network& on) { return measure(on, what, how, seen); });
  CHECK_EQ(told.right, told.asked);
  CHECK(near(static_cast<double>(told.asked), 10'000, 400));
  // A tenth of all came in that second. The ten connections then do 10,000 a second, the oldest
  // first, so who came t seconds after its start waited 1 - 0.9 t: of 10,000 the 500 longest are
  // over 550 ms, and the 100 longest over 910.
  CHECK(near(ms(told.latency.within(500)), 1, 0.05));
  CHECK(near(ms(told.latency.within(950)), 550, 40));
  CHECK(near(ms(told.latency.within(990)), 910, 30));
  CHECK(near(ms(told.latency.most()), 1000, 10));
  CHECK(!told.latency.most().at_least);
  // The tool was never late: that is the server's.
  CHECK_EQ(told.lateness.most().time.ns, 0);
}

TEST_CASE("load: without a rate the same second is ten slow requests, and only the maximum") {
  network net;
  const behaviour how = stops_for_a_second(net);
  load::part what = a_part();
  what.connections = 10;
  served seen;
  const load::tally told = net::run(net, [&](network& on) { return measure(on, what, how, seen); });
  CHECK(near(static_cast<double>(told.done_in_time), 90'000, 30));
  CHECK(near(ms(told.latency.within(990)), 1, 0.05));
  CHECK(near(ms(told.latency.most()), 1001, 1));
}

TEST_CASE("load: a rate over what the server can do is not held, and the waits grow with the run") {
  // One connection and 1 ms each: 1,000 a second of the 2,000 that are due.
  load::part what = a_part();
  what.rate = 2000;
  served seen;
  const load::tally told = run(what, {}, seen);
  // The 1,000 of the warm-up that are behind count too.
  CHECK(near(static_cast<double>(told.asked), 21'000, 500));
  CHECK(near(static_cast<double>(told.done_in_time), 10'000, 5));
  CHECK_EQ(ends_of(told), told.asked);
  // From the warm-up on: 13 s of work done of 22 s.
  CHECK(near(static_cast<double>(told.unanswered), 9'000, 700));
  // One that was due t seconds after the beginning took t seconds. The last that came had waited
  // for 2 s when the run was over, unanswered as 9,000 were, so only a time below that is
  // certain. The tenth part of 21,000 came at 1.55 s, since the first that counts came at 0.5.
  CHECK(!told.latency.within(100).at_least);
  CHECK(near(ms(told.latency.within(100)), 1'550, 60));
  CHECK(told.latency.within(200).at_least);
  CHECK(told.latency.within(990).at_least);
  CHECK(told.latency.most().at_least);
  CHECK_EQ(told.latency.count(), told.asked);
}

TEST_CASE("load: requests at once go out as a pipeline, and each has its own time") {
  load::part what = a_part();
  what.connections = 3;
  what.at_once = 8;
  served seen;
  const load::tally told = run(what, {}, seen);
  CHECK_EQ(seen.connections, 3u);
  CHECK(seen.most_waiting >= 7);
  CHECK(seen.most_waiting <= 8);
  // The next request is there already, so an answer comes every 0.9 ms, and each request stands
  // behind seven others.
  CHECK(near(static_cast<double>(told.done_in_time), 3 * 10'000 / 0.9, 10));
  CHECK(near(ms(told.latency.within(500)), 7.2, 0.1));
  CHECK(near(ms(told.latency.most()), 7.2, 0.1));
  CHECK_EQ(ends_of(told), told.asked);
  CHECK_EQ(told.right, told.asked);
}

TEST_CASE("load: with a rate, each connection has the same share, and a free one comes first") {
  // 4 connections of 4 places, each busy a quarter of the time.
  load::part what = a_part();
  what.connections = 4;
  what.at_once = 4;
  what.rate = 100;
  behaviour how;
  how.takes = 2_ms;
  served seen;
  const load::tally told = run(what, how, seen);
  CHECK_EQ(told.right, told.asked);
  CHECK(near(ms(told.latency.within(990)), 2, 0.05));
  CHECK_EQ(seen.connections, 4u);
  CHECK(seen.requests > 1000);
  CHECK(seen.most_on_one <= seen.requests / 4 + 2);
}

TEST_CASE("load: a wrong status, a wrong byte and a wrong length are counted, not as done") {
  load::part what = a_part();
  behaviour how;
  how.answer = [](std::uint64_t number) -> std::string {
    switch (number % 100) {
    case 10:
      return "HTTP/1.1 503 Busy\r\nContent-Length: 5\r\n\r\nhello";
    case 20:
    case 21:
      return "HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\nhellO";
    case 30:
      return "HTTP/1.1 200 OK\r\nContent-Length: 4\r\n\r\nhell";
    case 40:
      return "HTTP/1.1 200 OK\r\nContent-Length: 6\r\n\r\nhello!";
    default:
      return std::string(good_answer);
    }
  };
  const load::tally told = run(what, how);
  CHECK(near(static_cast<double>(told.wrong_status), 100, 1));
  CHECK_EQ(told.other_status, 503);
  CHECK(near(static_cast<double>(told.wrong_content), 400, 4));
  CHECK(near(static_cast<double>(told.done_in_time), 9'500, 10));
  CHECK_EQ(told.latency.count(), told.right);
  CHECK_EQ(ends_of(told), told.asked);
}

TEST_CASE("load: a page that is another one each time has only its status checked") {
  load::right_answer any = hello;
  any.same_content = false;
  load::part what = a_part();
  what.right = &any;
  behaviour how;
  how.answer = [](std::uint64_t number) -> std::string {
    return number % 2 == 0 ? "HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nab"
                           : "HTTP/1.1 404 No\r\nContent-Length: 2\r\n\r\nab";
  };
  const load::tally told = run(what, how);
  CHECK_EQ(told.wrong_content, 0u);
  CHECK(near(static_cast<double>(told.wrong_status), 5'000, 2));
  CHECK(near(static_cast<double>(told.right), 5'000, 2));
}

TEST_CASE("load: a connection that ends after some answers costs no request") {
  for (const bool says_so : {true, false}) {
    load::part what = a_part();
    what.at_once = 4;
    behaviour how;
    how.answers_each = 10;
    how.answer = [says_so](std::uint64_t number) -> std::string {
      if (says_so && number % 10 == 9)
        return "HTTP/1.1 200 OK\r\nContent-Length: 5\r\nConnection: close\r\n\r\nhello";
      return std::string(good_answer);
    };
    served seen;
    const load::tally told = run(what, how, seen);
    CHECK(seen.connections > 1000);
    CHECK_EQ(told.lost, 0u);
    CHECK_EQ(told.right, told.asked);
    CHECK(told.sent_again >= 3 * (seen.connections - 2));
    CHECK_EQ(told.failed_connects, 0u);
  }
}

TEST_CASE("load: an answer that breaks off, and one that is no HTTP, are lost") {
  for (const std::string_view bad :
       {"HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\nhe", "HTTP/1.1 200 O", "what?\r\n\r\n"}) {
    load::part what = a_part();
    what.at_once = 2;
    behaviour how;
    how.answers_each = 10;
    how.answer = [bad](std::uint64_t number) {
      return std::string(number % 10 == 9 ? bad : good_answer);
    };
    served seen;
    const load::tally told = run(what, how, seen);
    CHECK(told.lost > 500);
    // One for each connection of the measured time.
    CHECK(near(static_cast<double>(told.lost), static_cast<double>(told.right) / 9, 5));
    CHECK_EQ(ends_of(told), told.asked);
    CHECK_EQ(told.latency.count(), told.right);
  }
}

TEST_CASE("load: a server that takes every connection and ends it is tried ever more slowly") {
  for (const double rate : {0.0, 100.0}) {
    load::part what = a_part();
    what.rate = rate;
    behaviour how;
    how.answers_each = 1;
    how.answer = [](std::uint64_t) { return std::string("HT"); };
    served seen;
    const load::tally told = run(what, how, seen);
    CHECK_EQ(told.right, 0u);
    CHECK(told.lost > 5);
    CHECK_EQ(ends_of(told), told.asked);
    CHECK(seen.connections < 40);
  }
}

TEST_CASE("load: where nobody listens each request is lost, and the run ends in time") {
  for (const double rate : {0.0, 1000.0}) {
    network net;
    load::part what = a_part();
    what.connections = 5;
    what.rate = rate;
    const time::instant begun = net.loop().now();
    const load::tally told = net::run(net, [&](network& on) { return only_load(on, what, 0_s); });
    CHECK_EQ(told.right, 0u);
    CHECK_EQ(ends_of(told), told.asked);
    CHECK(told.failed_connects >= 5);
    CHECK(told.failed_connects < 200);
    CHECK((net.loop().now() - begun) < 14_s);
  }
}

TEST_CASE("load: a server that never answers leaves waits of which only the least is known") {
  for (const double rate : {0.0, 10.0}) {
    load::part what = a_part();
    what.connections = 2;
    what.rate = rate;
    behaviour how;
    how.takes = 1000_s;
    const load::tally told = run(what, how);
    CHECK_EQ(told.right, 0u);
    CHECK_EQ(told.done_in_time, 0u);
    CHECK_EQ(told.unanswered, told.asked);
    CHECK_EQ(told.latency.count(), told.asked);
    // Those of the warm-up too, on which nothing comes: in the closed loop there are no others.
    CHECK(near(static_cast<double>(told.asked), rate > 0 ? 110 : 2, rate > 0 ? 30 : 0));
    CHECK(told.latency.within(10).at_least);
    CHECK(near(ms(told.latency.most()), 13'000, 500));
  }
}

TEST_CASE("load: answers in small pieces and in chunks are read as well") {
  for (std::uint64_t seed = 1; seed <= 5; ++seed) {
    network net({.seed = seed, .in_pieces = true});
    load::part what = a_part();
    what.at_once = 3;
    behaviour how;
    how.answer = [](std::uint64_t number) -> std::string {
      if (number % 3 == 0)
        return "HTTP/1.1 200 OK\r\nTransfer-Encoding: "
               "chunked\r\n\r\n2\r\nhe\r\n3\r\nllo\r\n0\r\n\r\n";
      if (number % 3 == 1)
        return "HTTP/1.1 100 Continue\r\n\r\n" + std::string(good_answer);
      return std::string(good_answer);
    };
    served seen;
    const load::tally told =
        net::run(net, [&](network& on) { return measure(on, what, how, seen); });
    CHECK(told.right > 1000);
    CHECK_EQ(told.right, told.asked);
  }
}

TEST_CASE("load: a content that ends with the connection is whole at its end") {
  load::part what = a_part();
  behaviour how;
  how.answers_each = 1;
  how.answer = [](std::uint64_t) { return std::string("HTTP/1.1 200 OK\r\n\r\nhello"); };
  const load::tally told = run(what, how);
  CHECK(told.right > 1000);
  CHECK_EQ(told.right, told.asked);
}
