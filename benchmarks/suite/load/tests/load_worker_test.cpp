// What a run says of a server whose every delay is known: on virtual time, so the numbers are
// exact but for the histogram's steps of under 1 %.
#include "../worker.hpp"
#include "stub_server.hpp"

#include <algorithm>
#include <atomic>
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

// A network on which a new connection takes so long, beside what the road takes.
struct network : net::testing::made_up_network {
  using made_up_network::made_up_network;
  time::duration connects_in{};

  task<io::outcome<stream_type>> connect(io::ipv6_endpoint to, io::cancel_token stop = {}) {
    (void)co_await loop().sleep_for(connects_in, stop);
    co_return co_await made_up_network::connect(to, stop);
  }
};
constexpr std::uint16_t port = 8080;

const load::right_answer hello{.status = 200, .content = "hello"};

load::part a_part() {
  load::part what;
  what.to = io::ipv6_endpoint(io::ipv6_address::loopback(), port);
  what.page.authority = "a";
  what.right = &hello;
  what.settles = 1_s;
  what.measured = 10_s;
  return what;
}

// How a load comes: its rate, 0 for the closed loop, and the threads that share it.
struct pacing {
  double rate = 0;
  std::size_t threads = 1;
};

// The warm-up begins so long after the first thread's connections are open.
task<time::instant> after(network& net, time::duration wait, time::instant& start) {
  if (start == time::instant{})
    start = net.loop().now() + wait;
  co_return start;
}
task<void> one_thread(network& net, load::part mine, time::duration wait, time::instant& start,
                      load::tally& all) {
  load::worker<network> work(net, std::move(mine));
  auto line = [&] { return after(net, wait, start); };
  all.add(co_await work.run(line));
}
// What `threads` threads do, on one loop here.
task<void> all_threads(network& net, const load::part& what, pacing load, time::duration wait,
                       load::arrivals& due, time::instant& start, load::tally& all,
                       exec::open_scope& scope) {
  for (std::size_t i = 0; i < load.threads; ++i) {
    load::part mine = what;
    mine.connections = what.connections / load.threads;
    mine.due = load.rate > 0 ? &due : nullptr;
    mine.thread = i;
    scope.start(one_thread(net, std::move(mine), wait, start, all));
  }
  co_return;
}
task<load::tally> only_load(network& net, const load::part& what, pacing load,
                            time::duration wait) {
  load::arrivals due(std::max(load.rate, 1.0), 1, load.threads);
  time::instant start{};
  load::tally all;
  co_await exec::with_scope([&](exec::open_scope& scope) {
    return all_threads(net, what, load, wait, due, start, all, scope);
  });
  co_return all;
}
task<load::tally> with_server(network& net, const load::part& what, const behaviour& how,
                              served& seen, pacing load, exec::open_scope& scope) {
  scope.start(load::testing::serve(net, port, how, seen, scope.token()));
  load::tally told = co_await only_load(net, what, load, 1_s);
  scope.cancel();
  co_return told;
}
// The run and its server on one loop.
task<load::tally> measure(network& net, const load::part& what, const behaviour& how, served& seen,
                          pacing load = {}) {
  co_return co_await exec::with_scope(
      [&](exec::open_scope& scope) { return with_server(net, what, how, seen, load, scope); });
}
load::tally run(const load::part& what, const behaviour& how, served& seen, pacing load = {}) {
  network net;
  return net::run(net, [&](network& on) { return measure(on, what, how, seen, load); });
}
load::tally run(const load::part& what, const behaviour& how, pacing load = {}) {
  served seen;
  return run(what, how, seen, load);
}

double ms(load::histogram::reading read) { return static_cast<double>(read.time.ns) / 1e6; }
bool near(double value, double wanted, double within) { return std::abs(value - wanted) <= within; }
std::uint64_t ends_of(const load::tally& seen) {
  return seen.right + seen.wrong_status + seen.wrong_content + seen.changed + seen.malformed +
         seen.lost + seen.unanswered;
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
  served seen;
  const load::tally told =
      net::run(net, [&](network& on) { return measure(on, what, how, seen, {.rate = 1000}); });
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
  const load::tally told = run(what, {}, {.rate = 2000});
  CHECK(near(static_cast<double>(told.due_in_time), 20'000, 500));
  CHECK_EQ(told.ended_in_time, told.done_in_time);
  // The 1,000 of the warm-up that are behind count too.
  CHECK(near(static_cast<double>(told.asked), 21'000, 500));
  CHECK(near(static_cast<double>(told.done_in_time), 10'000, 5));
  CHECK_EQ(ends_of(told), told.asked);
  // From the warm-up on 11 s of 22 s of work were done, and the rest is waited for.
  CHECK_EQ(told.right, told.asked);
  CHECK(near(static_cast<double>(told.rest.ns) / 1e9, 11, 0.7));
  CHECK(!told.rest_went_on);
  // One that was due t seconds after the beginning took t seconds. The tenth part of 21,000 came
  // at 1.55 s, since the first that counts came at 0.5.
  CHECK(near(ms(told.latency.within(100)), 1'550, 60));
  CHECK(near(ms(told.latency.most()), 11'000, 700));
  CHECK(!told.latency.most().at_least);
  CHECK_EQ(told.latency.count(), told.asked);
}

TEST_CASE("load: answers after the end are waited for as long as they come, and for 30 s at most") {
  // 55,000 are due from the warm-up on, and 1,000 a second is all that the server can do.
  const load::tally told = run(a_part(), {}, {.rate = 5000});
  CHECK(told.rest_went_on);
  CHECK(near(static_cast<double>(told.rest.ns) / 1e9, 30, 0.01));
  CHECK_EQ(ends_of(told), told.asked);
  CHECK(near(static_cast<double>(told.unanswered), 14'000, 1'000));
  // The last that came was due 8.2 s after the beginning, and how much longer the others take
  // nobody knows.
  CHECK(!told.latency.within(500).at_least);
  CHECK(told.latency.within(900).at_least);
  CHECK(told.latency.most().at_least);

  // Two of three connections get their answers 4 s after the end, and the third never one: the
  // wait is over 5 s after those.
  behaviour how;
  how.takes = 14_s;
  how.serves_only = 2;
  load::part what = a_part();
  what.connections = 3;
  what.settles = {};
  network net;
  served seen;
  const time::instant begun = net.loop().now();
  const load::tally late = net::run(net, [&](network& on) { return measure(on, what, how, seen); });
  CHECK_EQ(late.asked, 3u);
  CHECK_EQ(late.right, 2u);
  CHECK_EQ(late.unanswered, 1u);
  CHECK_EQ(late.silent, 1u);
  CHECK(!late.rest_went_on);
  CHECK(near(static_cast<double>(late.rest.ns) / 1e9, 4, 0.01));
  CHECK(near(static_cast<double>((net.loop().now() - begun).ns) / 1e9, 1 + 14 + 5, 0.1));

  load::tally both = told; // of two threads
  both.add(late);
  CHECK(both.rest == told.rest);
  CHECK(both.rest_went_on);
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
  behaviour how;
  how.takes = 2_ms;
  served seen;
  const load::tally told = run(what, how, seen, {.rate = 100});
  CHECK_EQ(told.right, told.asked);
  CHECK(near(ms(told.latency.within(990)), 2, 0.05));
  CHECK_EQ(seen.connections, 4u);
  CHECK(seen.requests > 1000);
  CHECK(seen.most_on_one <= seen.requests / 4 + 2);
}

TEST_CASE("load: with a rate the number of the tool's threads changes no time") {
  // Eight connections of 10 ms each do 800 a second, so at 640 requests stand in line now and
  // then: were each thread to have a line of its own, some would wait beside a free connection.
  load::part what = a_part();
  what.connections = 8;
  behaviour how;
  how.takes = 10_ms;
  const load::tally one = run(what, how, {.rate = 640});
  CHECK(ms(one.latency.within(990)) > 15); // they do stand in line
  for (const std::size_t threads : {2U, 8U}) {
    const load::tally told = run(what, how, {.rate = 640, .threads = threads});
    CHECK_EQ(told.asked, one.asked);
    CHECK_EQ(told.due_in_time, one.due_in_time);
    CHECK_EQ(told.right, told.asked);
    for (const std::uint32_t place : {500U, 900U, 990U, 1000U})
      CHECK(near(ms(told.latency.within(place)), ms(one.latency.within(place)), 0.3));
  }
}

TEST_CASE("load: several requests at once on a connection wait only when each has one") {
  // Of 8 connections one is seldom without a request, so hardly anybody stands behind another,
  // whichever thread the free connection belongs to.
  load::part what = a_part();
  what.connections = 8;
  what.at_once = 4;
  behaviour how;
  how.takes = 10_ms;
  for (const std::size_t threads : {1U, 2U, 8U}) {
    const load::tally told = run(what, how, {.rate = 300, .threads = threads});
    CHECK_EQ(told.right, told.asked);
    CHECK(near(ms(told.latency.within(900)), 10, 0.3));
  }
}

TEST_CASE("load: requests that a server drops without a word are told, and those of an old "
          "connection apart") {
  load::part what = a_part();
  what.connections = 4;
  behaviour how;
  how.drops_each = 20;
  const load::tally told = run(what, how);
  CHECK_EQ(told.right, told.asked);
  CHECK(near(static_cast<double>(told.dropped), static_cast<double>(told.right) / 19, 5));
  CHECK_EQ(told.sent_again, 0u);
  // The server said before that it ends the connection.
  how = {};
  how.answers_each = 20;
  how.answer = [](std::uint64_t number) {
    return number % 20 != 19 ? std::string(good_answer)
                             : "HTTP/1.1 200 OK\r\nContent-Length: 5\r\nConnection: close\r\n\r\n"
                               "hello";
  };
  what.connections = 1;
  what.at_once = 4;
  const load::tally announced = run(what, how);
  CHECK(announced.sent_again > 100);
  CHECK_EQ(announced.dropped, 0u);
}

TEST_CASE("load: requests dropped after a long idle time are dropped, but for one in a hundred") {
  // Each of 64 connections has a request every 128 ms.
  load::part what = a_part();
  what.connections = 64;
  behaviour how;
  how.drops_each = 20;
  load::tally told = run(what, how, {.rate = 500});
  CHECK(told.idle_sent > told.asked / 4);
  CHECK(told.idle_dropped > 50); // after an idle time: 5 in a hundred
  told.settle();
  CHECK_EQ(told.idle_dropped, 0u);
  CHECK(near(static_cast<double>(told.dropped), static_cast<double>(told.right) / 19, 30));
  CHECK_EQ(told.dropped_requests, told.dropped);
  CHECK_EQ(told.went_wrong(), told.dropped);
  // As many as can cross with the end of an idle connection.
  load::tally rare;
  rare.idle_sent = 3000;
  rare.idle_dropped = 30;
  rare.settle();
  CHECK_EQ(rare.idle_dropped, 30u);
  CHECK_EQ(rare.dropped, 0u);
  rare.idle_dropped = 31;
  rare.settle();
  CHECK_EQ(rare.dropped, 31u);
  // One alone says nothing, however few there were.
  load::tally one;
  one.idle_sent = 5;
  one.idle_dropped = 1;
  one.settle();
  CHECK_EQ(one.dropped, 0u);
  // The server thinks for a while before it ends: that is no crossing, whatever the share.
  what.connections = 1;
  what.measured = 100_s;
  how.drops_each = 0;
  how.ends_when_idle_for = 200_ms;
  how.ends_after = 300_ms;
  const load::tally slow = run(what, how, {.rate = 2});
  CHECK(slow.dropped > 50);
  CHECK_EQ(slow.idle_dropped, 0u);
}

TEST_CASE("load: a page that changes hides no request that was dropped before its answer") {
  // Of 100 right answers 60 are other pages, 5 of them after a drop and 3 after an idle time.
  load::tally told;
  told.asked = 100;
  told.right = 40;
  told.right_late = 2;
  told.right_after_idle = 1;
  told.changed = 60;
  told.changed_late = 5;
  told.changed_after_idle = 3;
  told.dropped = told.dropped_requests = 7;
  told.idle_sent = 1000;
  told.idle_dropped = told.idle_requests = 4;
  load::tally sum; // two threads
  sum.add(told);
  sum.add(told);
  told.settle(); // as few as can have crossed with the end
  CHECK_EQ(told.went_wrong(), 7u);
  CHECK_EQ(told.right_after_idle, 4u);
  sum.idle_sent = 10;
  sum.settle();
  CHECK_EQ(sum.right, 200u);
  CHECK_EQ(sum.went_wrong(), 22u);
  CHECK_EQ(sum.dropped_requests, 22u);
}

TEST_CASE("load: a broken answer loses those behind it in a pipeline, and is a word all the same") {
  load::part what = a_part();
  what.at_once = 4;
  behaviour how;
  how.answer = [](std::uint64_t) { return std::string("what?\r\n\r\n"); };
  const load::tally told = run(what, how);
  CHECK(told.malformed > 5);
  CHECK_EQ(told.lost, 3 * told.malformed); // nobody knows whether the server did them
  CHECK_EQ(told.thrown_back + told.dropped, 0u);
  CHECK_EQ(ends_of(told), told.asked);
  CHECK_EQ(told.silent, 0u);
}

TEST_CASE("load: connections that never get an answer while others do are counted") {
  load::part what = a_part();
  what.connections = 64;
  behaviour how;
  how.serves_only = 34;
  CHECK_EQ(run(what, how).silent, 30u);
  CHECK_EQ(run(what, how, {.rate = 1000}).silent, 30u);
  how.serves_only = 0;
  CHECK_EQ(run(what, how).silent, 0u);
  // A connection that no request went to is not silent.
  what.measured = 1_s;
  CHECK_EQ(run(what, how, {.rate = 5}).silent, 0u);
}

TEST_CASE("load: without a rate the time for a new connection is the request's too") {
  load::part what = a_part();
  behaviour how;
  how.answers_each = 1;
  how.answer = [](std::uint64_t) {
    return std::string("HTTP/1.1 200 OK\r\nContent-Length: 5\r\nConnection: close\r\n\r\nhello");
  };
  network net;
  net.connects_in = 3_ms;
  served seen;
  const load::tally told = net::run(net, [&](network& on) { return measure(on, what, how, seen); });
  // One after another on one connection: the times fill the whole run.
  CHECK(told.right > 1000);
  CHECK(ms(told.latency.within(500)) >= 4);
  CHECK(near(static_cast<double>(told.right) * ms(told.latency.within(500)), 10'000, 120));
}

TEST_CASE("load: a page with a clock in it is counted by its status and length") {
  load::part what = a_part();
  behaviour how;
  how.answer = [](std::uint64_t number) {
    return "HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\n" +
           std::string(number < 1500 ? "hello" : "jello");
  };
  load::tally told = run(what, how);
  CHECK(told.changed > 9'000);
  CHECK(told.right > 100);
  told.settle();
  CHECK(told.page_changes);
  CHECK_EQ(told.right, told.asked);
  CHECK_EQ(told.latency.count(), told.asked);
  CHECK(near(static_cast<double>(told.done_in_time), 10'000, 5));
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
  load::tally told = run(what, how);
  told.settle();
  CHECK(!told.page_changes);
  CHECK(near(static_cast<double>(told.wrong_status), 100, 1));
  CHECK_EQ(told.other_status, 503);
  CHECK(near(static_cast<double>(told.wrong_content), 200, 2));
  CHECK(near(static_cast<double>(told.changed), 200, 2));
  CHECK(near(static_cast<double>(told.ended_in_time), 10'000, 10));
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
    // All four go out again at each end, and one of eleven ends is in the warm-up, which does not
    // count: 3.64 for each connection.
    const auto again = static_cast<double>(says_so ? told.sent_again : told.dropped);
    CHECK(near(again / static_cast<double>(seen.connections), 40.0 / 11, 0.1));
    CHECK_EQ(says_so ? told.dropped : told.sent_again, 0u);
    CHECK_EQ(told.failed_connects, 0u);
  }
}

TEST_CASE("load: an answer that breaks off is lost, and one that is no HTTP is told as such") {
  for (const std::string_view bad :
       {"HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\nhe", "HTTP/1.1 200 O", "what?\r\n\r\n"}) {
    const bool by_us = bad.starts_with("what");
    load::part what = a_part();
    what.at_once = 2;
    behaviour how;
    how.answers_each = 10;
    how.answer = [bad](std::uint64_t number) {
      return std::string(number % 10 == 9 ? bad : good_answer);
    };
    served seen;
    const load::tally told = run(what, how, seen);
    const std::uint64_t failed = by_us ? told.malformed : told.lost;
    CHECK(failed > 500);
    // One for each connection of the measured time.
    CHECK(near(static_cast<double>(failed), static_cast<double>(told.right) / 9, 5));
    CHECK_EQ(told.lost + told.malformed, failed);
    CHECK_EQ(ends_of(told), told.asked);
    // The one behind it goes out again, and what for is said by whoever ended the connection.
    CHECK_EQ(told.broke_rules, by_us ? failed : 0);
    CHECK_EQ(told.broke_rule, by_us ? "an answer that is no HTTP/1.1, or a head over 16 KB" : "");
    CHECK_EQ(by_us ? told.dropped : told.thrown_back, 0u);
    CHECK_EQ(by_us ? told.thrown_back : told.dropped, failed);
    CHECK_EQ(told.latency.count(), told.right);
  }
}

TEST_CASE("load: a server that takes every connection and ends it is tried ever more slowly") {
  for (const double rate : {0.0, 100.0}) {
    load::part what = a_part();
    behaviour how;
    how.answers_each = 1;
    how.answer = [](std::uint64_t) { return std::string("HT"); };
    served seen;
    const load::tally told = run(what, how, seen, {.rate = rate});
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
    const time::instant begun = net.loop().now();
    const load::tally told =
        net::run(net, [&](network& on) { return only_load(on, what, {.rate = rate}, 0_s); });
    CHECK_EQ(told.right, 0u);
    CHECK_EQ(ends_of(told), told.asked);
    CHECK(told.failed_connects >= 5);
    CHECK(told.failed_connects < 200);
    CHECK_EQ(told.not_taken_since, "connection refused");
    CHECK_EQ(told.not_open, 5u);
    // 3 s in which nobody opens, and a loss is no answer, so 5 s after the end.
    CHECK((net.loop().now() - begun) < 20_s);
  }
}

TEST_CASE("load: a server that never answers leaves waits of which only the least is known") {
  for (const double rate : {0.0, 10.0}) {
    load::part what = a_part();
    what.connections = 2;
    behaviour how;
    how.takes = 1000_s;
    const load::tally told = run(what, how, {.rate = rate});
    CHECK_EQ(told.right, 0u);
    CHECK_EQ(told.done_in_time, 0u);
    CHECK_EQ(told.unanswered, told.asked);
    CHECK_EQ(told.latency.count(), told.asked);
    CHECK_EQ(told.silent, 2u);
    // Those of the warm-up too, on which nothing comes: in the closed loop there are no others.
    CHECK(near(static_cast<double>(told.asked), rate > 0 ? 110 : 2, rate > 0 ? 30 : 0));
    CHECK(told.latency.within(10).at_least);
    CHECK(near(ms(told.latency.most()), 16'000, 500));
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

TEST_CASE("load: answers and heads that fill the room to read into are read as well") {
  // From one that just fits the first room to a head of nearly all that a head may have, some
  // behind others in one piece. With 985 to 1000 the first room ends within "Content-Length: 5".
  for (const std::size_t extra : {900, 985, 990, 995, 1000, 1024, 3000, 16'000}) {
    load::part what = a_part();
    what.at_once = 3;
    what.settles = {}; // the room grows with the first answers, and these count
    behaviour how;
    how.answer = [extra](std::uint64_t) {
      return "HTTP/1.1 200 OK\r\nX: " + std::string(extra, 'x') +
             "\r\nContent-Length: 5\r\n\r\nhello";
    };
    const load::tally told = run(what, how);
    CHECK(told.right > 1000);
    CHECK_EQ(told.right, told.asked);
  }
  const std::string large(100'000, 'y');
  const load::right_answer page{.status = 200, .content = large};
  load::part what = a_part();
  what.right = &page;
  behaviour how;
  how.answer = [&](std::uint64_t) {
    return "HTTP/1.1 200 OK\r\nContent-Length: 100000\r\n\r\n" + large;
  };
  const load::tally told = run(what, how);
  CHECK(told.right > 1000);
  CHECK_EQ(told.right, told.asked);
}

TEST_CASE("load: the addresses behind one are counted on from it, at the same port") {
  const auto at = [](std::uint8_t third, std::uint8_t last) {
    return io::ipv6_endpoint(
        io::ipv4_endpoint(io::ipv4_address::from_octets(127, 0, third, last), port));
  };
  CHECK(load::address_behind(at(0, 1), 0) == at(0, 1));
  CHECK(load::address_behind(at(0, 1), 2) == at(0, 3));
  CHECK(load::address_behind(at(0, 255), 1) == at(1, 0));
  const io::ipv6_endpoint six(io::ipv6_address::loopback(), port);
  CHECK(load::address_behind(six, 0) == six);
}

TEST_CASE("load: each piece of a run has the answers that came in it, and those that were wrong") {
  load::part what = a_part();
  what.settles = 1_s;
  what.measured = 10_s;
  what.pieces = 20;
  behaviour how;
  how.takes = 10_ms;
  const load::tally even = run(what, how);
  REQUIRE(even.pieces.size() == 20);
  std::uint64_t all = 0;
  for (const load::piece_tally& each : even.pieces) {
    CHECK(each.latency.count() >= 49); // one at a time for half a second
    CHECK(each.latency.count() <= 51);
    CHECK_EQ(each.wrong, 0u);
    all += each.latency.count();
  }
  CHECK_EQ(all, even.done_in_time);

  // The measured time begins at 2 s, and the server stands still from 3 s to 5 s.
  how.stands_still = time::instant{} + 3_s;
  how.stands_still_for = 2_s;
  const load::tally gap = run(what, how);
  CHECK(gap.pieces[1].latency.count() > 40);
  CHECK_EQ(gap.pieces[3].latency.count(), 0u);
  CHECK_EQ(gap.pieces[5].latency.count(), 0u);
  CHECK(gap.pieces[6].latency.count() > 40);
  load::tally two;
  two.add(gap);
  two.add(even);
  CHECK_EQ(two.pieces[5].latency.count(), even.pieces[5].latency.count());
  CHECK_EQ(two.pieces[9].latency.count(),
           gap.pieces[9].latency.count() + even.pieces[9].latency.count());

  how = {};
  how.takes = 10_ms;
  how.answer = [good = how.answer](std::uint64_t number) {
    return number > 600 ? "HTTP/1.1 500 X\r\nContent-Length: 0\r\n\r\n" : good(number);
  };
  const load::tally broken = run(what, how); // from 6 s on
  CHECK_EQ(broken.pieces[5].wrong, 0u);
  CHECK(broken.pieces[15].wrong >= 49);
  CHECK_EQ(broken.pieces[15].latency.count(), 0u);
  two.add(broken);
  CHECK_EQ(two.pieces[15].wrong, broken.pieces[15].wrong);
}

TEST_CASE("load: a run that is watched tells each answer and its time, and can be ended early") {
  load::part what = a_part();
  load::pulse beats;
  std::atomic<bool> enough{false};
  what.settles = {};
  what.beats = &beats;
  what.enough = &enough;
  what.connections = 4;
  behaviour how;
  how.takes = 20_ms;
  const load::tally told = run(what, how);
  CHECK_EQ(told.asked, 2000u); // nobody ended it, so it is a run as any other
  const auto answers = static_cast<std::int64_t>(beats.answers.load());
  CHECK(answers > 1900); // 4 at once for 10 s
  CHECK(answers <= 2000);
  CHECK(beats.waited_ns.load() / answers >= (20_ms).ns);
  CHECK(beats.waited_ns.load() / answers < (21_ms).ns);
  enough.store(true);
  const std::uint64_t before = beats.answers.load();
  CHECK_EQ(run(what, how).asked, 0u);
  CHECK(beats.answers.load() - before <= 4);
}

TEST_CASE("load: the connections stay until the server has been looked at, and not for ever") {
  load::part what = a_part();
  what.settles = {};
  behaviour how;
  how.takes = 20_ms;
  std::atomic<bool> looked{true};
  what.looked = &looked;
  const auto lasts = [&] {
    network net({.seed = 1});
    served seen;
    return net::run(net, [&](network& on) -> task<time::duration> {
      const load::tally told = co_await measure(on, what, how, seen);
      CHECK_EQ(told.asked, told.right);
      co_return on.loop().now() - time::instant{};
    });
  };
  const time::duration at_once = lasts();
  looked.store(false);
  const time::duration longer = lasts() - at_once; // the last answers took 20 ms of the patience
  CHECK(longer > what.patience - 50_ms);
  CHECK(longer <= what.patience);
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
