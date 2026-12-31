// What a person types and what they read: the command line, the first look at a server, and the
// report.
#include "../options.hpp"
#include "../probe.hpp"
#include "../report.hpp"
#include "stub_server.hpp"

#include <cstdint>
#include <expected>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/net/run.hpp>
#include <vtr/net/testing/server.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::literals;
using net::testing::step;

namespace {

std::expected<load::options, std::string> typed(std::vector<const char*> words) {
  return load::read_options(words);
}
std::string refusal(std::vector<const char*> words) {
  const auto read = typed(std::move(words));
  return read ? "taken" : read.error();
}
bool has(std::string_view text, std::string_view part) {
  return text.find(part) != std::string_view::npos;
}

using network = net::testing::made_up_network;

std::expected<load::found, std::string> look_at(network& net, const char* address,
                                                bool elsewhere = false) {
  auto what = typed({address});
  REQUIRE(what);
  what->elsewhere = elsewhere;
  load::belief nobody;
  return net::run(net, [&](network& on) { return load::look(on, *what, nobody); });
}

using looked = std::expected<load::found, std::string>;

task<looked> look_and_stop(network& net, const load::options& what,
                           const load::testing::behaviour& how, load::testing::served& seen,
                           exec::open_scope& scope) {
  scope.start(load::testing::serve(net, 8080, how, seen, scope.token()));
  load::belief nobody;
  auto told = co_await load::look(net, what, nobody);
  scope.cancel();
  co_return told;
}
task<looked> look_with_server(network& net, const load::options& what,
                              const load::testing::behaviour& how) {
  load::testing::served seen;
  co_return co_await exec::with_scope(
      [&](exec::open_scope& scope) { return look_and_stop(net, what, how, seen, scope); });
}

// A server on this machine, and the look at it.
std::expected<load::found, std::string> look_here(const load::testing::behaviour& how) {
  network net;
  const auto what = typed({"http://localhost:8080/"});
  REQUIRE(what);
  return net::run(net, [&](network& on) { return look_with_server(on, *what, how); });
}

// Ten seconds in which `right` requests a second were answered, each in this time.
load::tally ten_seconds(std::uint64_t right, time::duration took) {
  load::tally seen;
  seen.asked = seen.right = seen.done_in_time = seen.due_in_time = seen.ended_in_time = right * 10;
  for (std::uint64_t i = 0; i < seen.right; ++i) {
    seen.latency.add(took);
    seen.lateness.add(1_us);
  }
  seen.used.computed = 1_s;
  return seen;
}
std::string told(const load::options& what, std::vector<load::tally> runs, bool same = true,
                 const load::server_use& server = {}) {
  return load::report(what, 1, same, runs, server);
}

} // namespace

TEST_CASE("load: an address is read as a browser has it") {
  const auto all = typed({"HTTP://[::1]:8080/a/b?c=d", "--connections", "10", "--at-once=4",
                          "--rate", "2500.5", "--seconds", "7", "--warm-up", "0", "--runs", "1",
                          "--threads", "2", "--elsewhere", "--built-elsewhere"});
  REQUIRE(all);
  CHECK_EQ(all->to.host, "::1");
  CHECK_EQ(all->to.port, 8080);
  CHECK_EQ(all->to.request(), "GET /a/b?c=d HTTP/1.1\r\nHost: [::1]:8080\r\n\r\n");
  CHECK_EQ(all->connections, 10u);
  CHECK_EQ(all->at_once, 4u);
  CHECK_EQ(all->rate, 2500.5);
  CHECK_EQ(all->seconds, 7u);
  CHECK_EQ(all->warm_up, 0u);
  CHECK_EQ(all->runs, 1u);
  CHECK_EQ(all->threads, 2u);
  CHECK(all->elsewhere);
  CHECK(all->built_elsewhere);
  const auto least = typed({"localhost"});
  REQUIRE(least);
  CHECK_EQ(least->to.port, 80);
  CHECK_EQ(least->to.request(), "GET / HTTP/1.1\r\nHost: localhost\r\n\r\n");
  CHECK_EQ(least->rate, 0.0);
  CHECK(!least->elsewhere);
  CHECK(!least->built_elsewhere);
  const auto short_form = typed({"localhost:8080"});
  REQUIRE(short_form);
  CHECK_EQ(short_form->to.host, "localhost");
  CHECK_EQ(short_form->to.port, 8080);
}

TEST_CASE("load: what cannot be done is refused with the reason") {
  CHECK(has(refusal({}), "which server?"));
  CHECK(has(refusal({"--rate", "5"}), "which server?"));
  CHECK(has(refusal({"ftp://localhost/"}), "does not begin with http:// or https://"));
  CHECK(has(refusal({"http://"}), "names no server"));
  CHECK(has(refusal({"http://a b/"}), "is no address"));
  CHECK(has(refusal({"http://me:word@localhost/"}), "leave it out"));
  CHECK(has(refusal({"http://localhost:0/"}), "is no port"));
  CHECK(has(refusal({"http://localhost:65536/"}), "is no port"));
  CHECK(has(refusal({"localhost", "8080"}), "one address at a time"));
  CHECK(has(refusal({"localhost", "--conections", "8"}), "there is no --conections"));
  CHECK(has(refusal({"localhost", "--rate"}), "needs a number"));
  CHECK(has(refusal({"localhost", "--rate", "50%"}), "it is --server-cpu 50%"));
  for (const char* const bad : {"0", "-5", "nan", "inf", "10k", "", "1e9", "0x10"})
    CHECK(has(refusal({"localhost", "--rate", bad}), "--rate takes requests a second"));
  for (const char* const name :
       {"--connections", "--at-once", "--seconds", "--runs", "--threads"}) {
    for (const char* const bad : {"0", "-1", "1.5", "many", "", "99999999999999999999"})
      CHECK(has(refusal({"localhost", name, bad}), "takes a whole number from 1"));
  }
  CHECK(has(refusal({"localhost", "--warm-up", "-1"}), "takes a whole number from 0"));
  CHECK_EQ(refusal({"localhost", "--at-once", "101", "--http2"}),
           "with HTTP/2 at most 100 requests are at once on a connection, for every server alike: "
           "ASP.NET Core takes no more. Give more --connections");
  CHECK(typed({"localhost", "--at-once", "100", "--http2"}).has_value());
  CHECK(has(refusal({"https://localhost", "--at-once", "101", "--http3"}),
            "with HTTP/3 at most 100 requests are at once on a connection"));
  CHECK(typed({"https://localhost", "--at-once", "100", "--http3"}).has_value());
  CHECK(has(refusal({"localhost", "--http3"}), "--http3 is for an https:// address"));
  CHECK(has(refusal({"https://localhost", "--http2", "--http3"}), "one protocol at a time"));
  CHECK(has(refusal({"https://localhost", "--http3", "--http2"}), "one protocol at a time"));
  CHECK(typed({"localhost", "--at-once", "101"}).has_value());
  CHECK(has(refusal({"https://localhost", "--h3-to-machine"}), "is for --http3"));
  CHECK(typed({"https://localhost", "--http3", "--h3-to-machine"})->h3_to_machine);
  CHECK(!typed({"https://localhost", "--http3"})->h3_to_machine);
  const auto help = typed({"--help"});
  REQUIRE(help);
  CHECK(help->help);
}

TEST_CASE("load: a header goes with each request, wherever it is typed") {
  const auto what =
      typed({"--header", "Authorization:  Bearer a:b= ", "localhost", "--header=X-a:1"});
  REQUIRE(what);
  CHECK_EQ(what->to.request(), "GET / HTTP/1.1\r\nHost: localhost\r\n"
                               "Authorization: Bearer a:b=\r\nX-a: 1\r\n\r\n");

  // The quotes forgotten, in both orders.
  CHECK(has(refusal({"localhost", "--header", "Authorization:", "Bearer", "abc"}),
            "--header \"Authorization\" has no value. The whole goes in one pair of quotes"));
  CHECK(has(refusal({"--header", "Authorization", "localhost"}), "a colon and a value"));
  CHECK(has(refusal({"localhost", "--header", ": abc"}), "a colon and a value"));
  CHECK(has(refusal({"localhost", "--header"}), "needs a name, a colon and a value"));
  CHECK(has(refusal({"localhost", "--header", "A b: c"}), "is no name of a header"));
  // What would be another request, or none. The value is not repeated.
  for (const char* const cut : {"A: secret\r\nB: c", "A: secret\nB", "A: secret\x7f"}) {
    const std::string why = refusal({"localhost", "--header", cut});
    CHECK(has(why, "has a line break or the like in it"));
    CHECK(!has(why, "secret"));
  }
  CHECK(has(refusal({"localhost", "--header", "HOST: a"}), "it is that of the address"));
  for (const char* const own :
       {"Connection: close", "content-length: 5", "Expect: 100-continue", "HTTP2-Settings: a",
        "Keep-Alive: 5", "Proxy-Connection: close", "TE: trailers", "Transfer-Encoding: chunked",
        "Trailer: a", "Upgrade: h2c"})
    CHECK(has(refusal({"localhost", "--header", own}), "is this program's own to say"));

  CHECK_EQ(load::odd_status(204), "");
  CHECK(has(load::odd_status(300), "with status 300. Is it the right page?"));
  CHECK(has(load::odd_status(401), "It wants a sign-in: --header \"Authorization: Bearer abc\""));
}

TEST_CASE("load: a quarter of the processors make the load, and no more than have a connection") {
  load::options what;
  CHECK_EQ(load::threads_for(what, 32), 8u);
  CHECK_EQ(load::threads_for(what, 3), 1u);
  what.threads = 6;
  CHECK_EQ(load::threads_for(what, 4), 6u);
  what.connections = 5;
  CHECK_EQ(load::threads_for(what, 4), 5u);
}

TEST_CASE("load: the first look keeps the right answer, or finds that there is none") {
  const auto same = look_here({});
  REQUIRE(same);
  CHECK_EQ(same->right.status, 200);
  CHECK_EQ(same->right.content, "hello");
  CHECK(same->right.same_content);
  CHECK_EQ(same->at.port(), 8080);

  load::testing::behaviour changes;
  changes.answer = [](std::uint64_t number) {
    return "HTTP/1.1 404 No\r\nContent-Length: 1\r\n\r\n" + std::to_string(number);
  };
  const auto other = look_here(changes);
  REQUIRE(other);
  CHECK_EQ(other->right.status, 404);
  CHECK(!other->right.same_content);

  load::testing::behaviour slow;
  slow.takes = 6_s;
  const auto late = look_here(slow);
  REQUIRE(!late);
  CHECK(has(late.error(), "gave no answer in 5 seconds"));

  load::testing::behaviour odd;
  odd.answer = [](std::uint64_t) { return std::string("+PONG\r\n\r\n"); };
  const auto strange = look_here(odd);
  REQUIRE(!strange);
  CHECK(has(strange.error(), "gave no HTTP/1.1 answer"));
}

TEST_CASE("load: a page longer than the room for a head is kept whole") {
  load::testing::behaviour how;
  const std::string page(3 * load::answer_reader::head_room, 'x');
  how.answer = [&page](std::uint64_t) {
    return "HTTP/1.1 200 OK\r\nContent-Length: " + std::to_string(page.size()) + "\r\n\r\n" + page;
  };
  const auto told = look_here(how);
  REQUIRE(told);
  CHECK(told->right.content == page);
}

TEST_CASE("load: nobody there is said at once, and so is a name that nobody has") {
  network net;
  const auto nobody = look_at(net, "localhost:81");
  REQUIRE(!nobody);
  CHECK_EQ(nobody.error(), "localhost:81: nobody answers there");
  const auto no_name = look_at(net, "nowhere.example");
  REQUIRE(!no_name);
  CHECK_EQ(no_name.error(), "nowhere.example: there is no such name");
}

TEST_CASE("load: a server on another computer gets no request unless --elsewhere is said") {
  network net;
  net::testing::server far(
      net, "far.example", 80,
      {step::hears("\r\n\r\n"), step::says(std::string(load::testing::good_answer))});
  const auto refused = look_at(net, "far.example");
  REQUIRE(!refused);
  CHECK(has(refused.error(), "is another computer"));
  CHECK_EQ(far.heard(), "");
  const auto taken = look_at(net, "far.example", true);
  REQUIRE(taken);
  CHECK_EQ(taken->right.content, "hello");
}

TEST_CASE("load: a stream that knows its own end tells without a socket where it leads") {
  struct no_sockets {
  } net; // it has no bind(), so this case compiles only while none is asked for
  struct stream {
    io::ipv6_address own;
    io::ipv6_address other;
    [[nodiscard]] io::ipv6_endpoint local_endpoint() const { return {own, 50'000}; }
    [[nodiscard]] io::ipv6_endpoint peer_endpoint() const { return {other, 80}; }
  };
  const auto four = [](int a, int b, int c, int d) {
    return io::ipv6_address::mapped(
        io::ipv4_address::from_octets(static_cast<std::uint8_t>(a), static_cast<std::uint8_t>(b),
                                      static_cast<std::uint8_t>(c), static_cast<std::uint8_t>(d)));
  };
  const auto here = [&](const io::ipv6_address& own, const io::ipv6_address& other) {
    return load::detail::leads_here(net, stream{own, other});
  };
  CHECK(here(four(127, 0, 0, 1), four(127, 0, 0, 9)));
  CHECK(here(io::ipv6_address{}, io::ipv6_address::loopback()));
  CHECK(here(four(192, 0, 2, 7), four(192, 0, 2, 7)));
  CHECK(!here(four(192, 0, 2, 7), four(192, 0, 2, 8)));
}

TEST_CASE("load: numbers are written with three digits that count") {
  const auto text = [](time::duration time, bool at_least = false) {
    return load::time_text({time, at_least});
  };
  CHECK_EQ(text(0_ns), "0.00 us");
  CHECK_EQ(text(7_us), "7.00 us");
  CHECK_EQ(text(9'996_ns), "10.0 us");
  CHECK_EQ(text(99'960_ns), "100 us");
  CHECK_EQ(text(999_us), "999 us");
  CHECK_EQ(text(999'600_ns), "1.00 ms");
  CHECK_EQ(text(12'340_us), "12.3 ms");
  CHECK_EQ(text(2100_ms, true), "> 2.10 s");
  CHECK_EQ(text(100_s), "100 s");
  CHECK_EQ(load::with_commas(0), "0");
  CHECK_EQ(load::with_commas(999), "999");
  CHECK_EQ(load::with_commas(1000), "1,000");
  CHECK_EQ(load::with_commas(1'234'567), "1,234,567");
}

TEST_CASE("load: the table has the median of the runs, the lowest and the highest") {
  load::options what = *typed({"localhost:8080"});
  const std::string text =
      told(what, {ten_seconds(3000, 3_ms), ten_seconds(1000, 1_ms), ten_seconds(2000, 7_ms)}, true,
           {.before = {.seconds = 17, .steady = true}});
  CHECK(has(text, "http://localhost:8080/\n"
                  "HTTP/1.1, 64 connections, 1 at once on each, as many requests as are answered\n"
                  "3 runs of 10 s after 17 s of warm-up, 1 thread makes the load\n"));
  CHECK(has(text, "                         median       lowest      highest\n"
                  "requests a second         2,000        1,000        3,000\n"
                  "latency P50             3.00 ms      1.00 ms      7.00 ms\n"));
  CHECK(has(text, "the times of a full server"));
  CHECK(!has(text, "busy"));
  CHECK(!has(text, "not count as done"));
  CHECK(!has(text, "differed"));
  CHECK(has(told(what, {ten_seconds(10, 1_ms)}, false), "The first two answers differed"));
  CHECK_EQ(load::run_line(what, 2, ten_seconds(1234, 1_ms)),
           "run 2 of 3: 1,234 requests a second, P50 1.00 ms, P99 1.00 ms\n");
}

TEST_CASE("load: a server that still changed at the end of the warm-up is told, and marked") {
  const load::options what = *typed({"localhost"});
  const std::vector<load::tally> runs = {ten_seconds(1000, 1_ms)};
  const std::string_view line = "At the end of the warm-up the server's times or answers still";
  for (const bool steady : {true, false}) {
    const load::server_use server{.before = {.seconds = 60, .steady = steady}};
    CHECK_EQ(has(told(what, runs, true, server), line), !steady);
    const auto marks = load::flaws(what, 1, runs, server);
    CHECK_EQ(std::count(marks.begin(), marks.end(), "not warmed up"), steady ? 0 : 1);
  }
  CHECK(has(told(what, runs), "3 runs of 10 s without a warm-up, 1 thread makes the load\n"));
}

TEST_CASE("load: of an even number of runs the median is the mean of the middle two") {
  const load::options what = *typed({"localhost", "--runs", "4"});
  const std::string text = told(what, {ten_seconds(4000, 9_ms), ten_seconds(1000, 1_ms),
                                       ten_seconds(2000, 2_ms), ten_seconds(3000, 4_ms)});
  CHECK(has(text, "requests a second         2,500        1,000        4,000\n"
                  "latency P50             3.00 ms      1.00 ms      9.00 ms\n"));
  CHECK_EQ(load::median({4, 1, 3, 2}), 2.5);
  CHECK_EQ(load::median({4, 1, 3}), 3.0);
}

TEST_CASE("load: a run's line says how many requests went wrong, in whatever way") {
  const load::options what = *typed({"localhost"});
  load::tally seen = ten_seconds(1234, 1_ms);
  seen.wrong_status = 1000;
  seen.wrong_content = 200;
  seen.changed = 30;
  seen.lost = 4;
  seen.right_late = 50'000; // answered in the end
  CHECK(has(load::run_line(what, 1, seen), ", P99 1.00 ms; 51,234 went wrong\n"));
  seen.malformed = 100'000;
  seen.cut_off = 2'000'000;
  CHECK(has(load::run_line(what, 1, seen), ", P99 1.00 ms; 2,151,234 went wrong\n"));
}

TEST_CASE("load: the report says who broke a rule, refused a request or lost a datagram") {
  const load::options what = *typed({"localhost"});
  load::tally seen = ten_seconds(1000, 1_ms);
  seen.malformed = 100;
  seen.cut_off = 200;
  seen.reset_with = "H3_INTERNAL_ERROR";
  seen.refused = seen.refused_requests = 300;
  seen.broke_rules = 1;
  seen.broke_rule = "H3_FRAME_ERROR";
  seen.unanswered = 500;
  seen.never_sent = 400;
  seen.datagrams_lost = 1538;
  // The numbers of the first run go into the sum, and the words come from the last that has any.
  const std::string text = told(what, {seen, ten_seconds(1000, 1_ms)});
  CHECK(has(text, "\n100 requests (0.50 %) got an answer that breaks the rules of the protocol, or "
                  "has a head over 16 KB, and do not count as done.\n"));
  CHECK(has(text, "\nThe server's reason, the last time: H3_INTERNAL_ERROR.\n"));
  CHECK(has(text, "\n300 requests (1.5 %) were refused by the server before it had begun with "
                  "them. They were sent again, after a pause when it refused one after another,"));
  CHECK(has(text, "\n1 connection was ended by this program, since the server broke a rule: "
                  "H3_FRAME_ERROR.\n"));
  CHECK(has(text, "\n400 requests (2.0 %) of these never got a stream: the server took no more at "
                  "once on their connection.\n"));
  CHECK(has(text, "\n1,538 datagrams of the server got lost in this program, which did not read "
                  "them in time."));
  const std::string fine = told(what, {ten_seconds(1000, 1_ms)});
  CHECK(!has(fine, "rule"));
  CHECK(!has(fine, "reason"));
  CHECK(!has(fine, "datagram"));
  CHECK(!has(fine, "stream"));
}

TEST_CASE("load: requests that were dropped have a line, and those sent again as usual another") {
  const load::options what = *typed({"localhost"});
  load::tally seen = ten_seconds(1000, 1_ms);
  seen.dropped = seen.dropped_requests = 500;
  CHECK(has(told(what, {seen}),
            "\n500 requests (5.0 %) were dropped: the server ended the connection without a word"));
  CHECK(!has(told(what, {seen}), "ordinary"));
  seen.dropped = seen.dropped_requests = 0;
  seen.sent_again = seen.sent_again_requests = 500;
  CHECK(has(told(what, {seen}), "\n500 requests (5.0 %) were sent again, as the server had said"));
  CHECK(!has(told(what, {seen}), "dropped"));
  // Which it was nobody knows, so it is not said to be ordinary.
  seen.sent_again = seen.sent_again_requests = 0;
  seen.idle_dropped = seen.idle_requests = 20;
  CHECK(has(told(what, {seen}), "\n20 requests (0.20 %) were sent again: their connection ended "
                                "just after it had been idle"));
  CHECK(!has(told(what, {seen}), "ordinary"));
}

TEST_CASE("load: a request that went out again and again is one request, and its times are told") {
  const load::options what = *typed({"localhost"});
  load::tally seen = ten_seconds(1000, 1_ms);
  seen.refused_requests = 1;
  seen.refused = 4200;
  seen.dropped_requests = 2;
  seen.dropped = 4300;
  seen.sent_again_requests = 3;
  seen.sent_again = 4400;
  seen.thrown_back_requests = 4;
  seen.thrown_back = 4500;
  const std::string text = told(what, {seen});
  CHECK(has(text, "\n1 request (0.01 %) were refused by the server before it had begun with them, "
                  "4,200 times in all. They"));
  CHECK(has(text, "\n2 requests (0.02 %) were dropped, 4,300 times in all: the server"));
  CHECK(has(text, "\n3 requests (0.03 %) were sent again, 4,400 times in all, as the server"));
  CHECK(has(text, "\n4 requests (0.04 %) were thrown back by that, 4,500 times in all. They"));
  CHECK_EQ(seen.went_wrong(), 0u); // which of them had an answer is counted by itself
}

TEST_CASE("load: without a rate the tool's own delay is told too, and the server is not full") {
  const load::options what = *typed({"localhost"});
  load::tally seen = ten_seconds(1000, 40_ms);
  seen.lateness = {};
  for (int i = 0; i < 200; ++i)
    seen.lateness.add(21_ms);
  const auto late = [&](const load::server_use& server) {
    return told(what, {seen}, true, server);
  };
  const std::string alone = late({});
  CHECK(has(alone,
            "\nOf these times the tool itself took at least P50 21.0 ms, P99 21.0 ms, so the "
            "server may be able to do more.\n\"<\" before a time: the server was faster than that, "
            "and nobody can say by how much, since the tool's own delay is over half of it. Two "
            "servers cannot be told apart by such a time.\n"));
  CHECK(!has(alone, "all that it could do"));
  // Idle processors are no word of a disk then, and full ones are the server's all the same.
  CHECK(!has(late({"shop", 4, {0.3}}), "waited for something else"));
  CHECK(has(late({"shop", 4, {0.97}}), "all that it could do"));
  CHECK(!has(told(what, {ten_seconds(1000, 40_ms)}), "the tool itself"));
}

TEST_CASE("load: datagrams that a server of HTTP/3 lost are told of its side, or as not known") {
  const std::vector<load::tally> runs = {ten_seconds(1000, 1_ms)};
  const load::options quic = *typed({"https://localhost/", "--http3"});
  const auto text = [&](std::optional<std::uint64_t> lost) {
    return told(quic, runs, true, {.datagrams_lost = lost});
  };
  CHECK(has(text(61'000), "\n61,000 datagrams that came for the server found no more room in its "
                          "sockets, and the system threw them away. This program sent the same "
                          "again after a while, and that wait is in the times above.\n"));
  CHECK(has(text(1), "\n1 datagram that came for the server found no more room in its sockets, and "
                     "the system threw it away."));
  CHECK(!has(text(0), "datagram"));
  CHECK(has(text(std::nullopt), "\nWhether datagrams for the server got lost is not known: "));
  CHECK(!has(told(*typed({"localhost"}), runs), "datagram")); // TCP has none
}

TEST_CASE("load: a server that takes only some of the connections: how many would do") {
  const load::options what = *typed({"localhost"});
  load::tally seen = ten_seconds(1000, 1_ms);
  CHECK(!has(told(what, {seen}), "never had an answer"));
  seen.silent = 30;
  CHECK(has(told(what, {ten_seconds(1000, 1_ms), seen}),
            "\n30 of the 64 connections never had an answer: the server seems to take no more than "
            "34 at a time. Fewer would do: try --connections 34.\n"));
  seen.right = 0; // it answers nobody
  CHECK(!has(told(what, {seen}), "never had an answer"));
}

TEST_CASE("load: a page that changes is said to, and what alone was checked") {
  const load::options what = *typed({"localhost"});
  load::tally seen = ten_seconds(1000, 1_ms);
  CHECK(!has(told(what, {seen}), "The page changes"));
  seen.page_changes = true;
  CHECK(has(told(what, {seen}), "\nThe page changes: "));
}

TEST_CASE("load: a tool that stood still for as long as the P99 needs says so, by any load") {
  using flaws = std::vector<std::string>;
  // Of 10 s, `times` standstills so long, and a server that takes `each` for a request.
  const auto with = [](int times, time::duration late, time::duration each) {
    load::tally seen = ten_seconds(1000, each);
    for (int i = 0; i < times; ++i)
      seen.stands.add(late);
    return seen;
  };
  for (const load::options& what :
       {*typed({"localhost"}), *typed({"localhost", "--rate", "1000"})}) {
    const load::tally seen = with(10, 16_ms, 1_ms);
    CHECK(has(told(what, {seen}),
              "\nFor 1.6 % of the time the tool itself stood still, at most 16.0 ms at once: what "
              "waited meanwhile is among the slowest answers, so the P99 is the tool's as much as "
              "the server's.\n"));
    CHECK(load::flaws(what, 1, {&seen, 1}, {}) == flaws{"the tool stood still"});
    CHECK(has(told(what, {seen}), "\nlatency P90             1.00 ms\nlatency P99           < "));
    CHECK(has(told(what, {seen}), "\n\"<\" before a time: "));
    CHECK(!has(told(what, {with(6, 16_ms, 1_ms)}), "stood still"));   // under one in a hundred
    CHECK(!has(told(what, {with(10, 16_ms, 40_ms)}), "stood still")); // the server's own time
    CHECK(has(told(what, {with(10, 16_ms, 30_ms)}), "stood still"));
    CHECK(!has(told(what, {seen, ten_seconds(1000, 1_ms)}), "stood still")); // half of the time
    CHECK(!has(load::report(what, 2, true, {{seen}}, {}), "stood still"));   // of one of two
  }
}

TEST_CASE("load: a thread stood still when it was 2 ms late, and of several the longest is told") {
  load::stand_stills one;
  one.add(2_ms - 1_us);
  CHECK_EQ(one.together.ns, 0);
  one.add(2_ms);
  one.add(5_ms);
  one.add(3_ms);
  load::stand_stills other;
  other.add(4_ms);
  other.add(one);
  CHECK_EQ(other.together.ns, (14_ms).ns);
  CHECK_EQ(other.longest.ns, (5_ms).ns);
}

TEST_CASE("load: a rate that was not held, and what went wrong, stand under the table") {
  const load::options what = *typed({"localhost", "--rate", "1000"});
  const std::string held = told(what, {ten_seconds(1000, 1_ms)});
  CHECK(!has(held, "not held"));
  CHECK(!has(held, "<"));
  CHECK(has(held, "Of it the tool itself took at least P50 1.00 us, P99 1.00 us."));
  CHECK(has(held, "due a second              1,000\nrequests a second         1,000\n"));

  load::tally seen = ten_seconds(810, 1_ms);
  seen.wrong_status = 3;
  seen.wrong_content = 100;
  seen.lost = 1000;
  seen.unanswered = 797;
  seen.asked = seen.due_in_time = 10'000;
  seen.ended_in_time = 9'203;
  seen.failed_connects = 12;
  seen.not_taken_since = "CONNECTION_REFUSED";
  seen.other_status = 500;
  const std::string text = told(what, {seen});
  CHECK(has(text, "due a second              1,000\nrequests a second           810\n"));
  CHECK(has(text, "The rate was not held: 1,000 requests were due a second, and 920 ended, so the "
                  "times grow with the length of the run.\n"));
  CHECK(has(text, "\n3 requests (0.03 %) got another status than the first answer had, as 500, "
                  "and do not count as done.\n"));
  CHECK(!has(text, "fewer --connections"));
  CHECK(has(text, "\n100 requests (1.0 %) got a content of another length"));
  CHECK(has(text, "\n1,000 requests (10.0 %) got lost"));
  CHECK(has(text, "\n797 requests (8.0 %) never had an answer: after the end this program waited "
                  "until none had come for 5 seconds. The wait so far is in the times above.\n"));
  CHECK(!has(text, "The last answer came"));
  seen.rest = 30_s;
  seen.rest_went_on = true;
  const std::string slow = told(what, {seen});
  CHECK(has(slow, "\n797 requests (8.0 %) had no answer 30 seconds after the end, while others "
                  "still got theirs. The wait so far is in the times above.\n"));
  CHECK(has(slow, "\nThe last answer came 30.0 s after the end. What came after the end is in the "
                  "times above, and not in the requests a second.\n"));
  CHECK(has(text, "\n12 times the server did not take a connection. Why, the last time: "
                  "CONNECTION_REFUSED.\n"));
  seen.failed_connects = 1;
  CHECK(has(told(what, {seen}), "\n1 time the server did not take a connection. Why"));
  CHECK(!has(text, "not open when the load began"));
  seen.not_open = 1;
  CHECK(has(told(what, {seen}), "\n1 connection was not open when the load began: the server had"));
  seen.not_open = 1136;
  CHECK(has(told(what, {seen}), "\n1,136 connections were not open when the load began"));
}

TEST_CASE("load: a server that refuses at once is told by its refusals: nobody waits") {
  const load::options what = *typed({"localhost", "--rate", "1000"});
  load::tally seen = ten_seconds(400, 1_ms);
  seen.wrong_status = 6000;
  seen.asked = seen.due_in_time = seen.ended_in_time = 10'000;
  seen.other_status = 503;
  const std::string text = told(what, {ten_seconds(1000, 1_ms), seen});
  CHECK(!has(text, "not held"));
  CHECK(has(text, "6,000 requests (30.0 %) got another status"));
  CHECK(has(text, "it may take fewer --connections"));
}

TEST_CASE("load: a slow server that keeps up has held the rate, though many are under way") {
  // 500 ms for each of 1,000 a second: about 500 are under way at either edge.
  load::tally slow;
  slow.due_in_time = 1040;
  slow.asked = 1040 + 480;
  slow.ended_in_time = 975;
  CHECK(load::held(slow));
  // None were at the start, and 1,000 are at the end.
  load::tally behind;
  behind.due_in_time = behind.asked = 2000;
  behind.ended_in_time = 1000;
  CHECK(!load::held(behind));
  // A tenth too few in ten seconds.
  behind.due_in_time = behind.asked = 10'000;
  behind.ended_in_time = 9'000;
  CHECK(!load::held(behind));
}

TEST_CASE("load: a machine whose requests queue is at a limit, though it holds the rate") {
  // 8 can be under way, so at 1,000 a second each may take 8 ms.
  const load::options what =
      *typed({"localhost", "--rate", "1000", "--connections", "4", "--at-once", "2"});
  const load::tally quick = ten_seconds(1000, 7_ms);
  const load::tally slow = ten_seconds(1000, 9_ms);
  CHECK(load::held(slow));
  CHECK(!load::queued(quick, what));
  CHECK(load::queued(slow, what));
  CHECK(load::keeps_up(quick, what, true));
  CHECK(!load::keeps_up(slow, what, true));
  CHECK(load::keeps_up(slow, what, false)); // the system says whether a program is full
  // Two in a hundred may be refused.
  load::tally refused = quick;
  refused.wrong_status = 200;
  CHECK(load::keeps_up(refused, what, false));
  refused.wrong_status = 201;
  CHECK(!load::keeps_up(refused, what, false));

  load::options share = what;
  share.server_cpu = {75};
  load::server_use server{.name = "the machine", .processors = 1, .shares = {0.848}};
  const std::string_view queue = "stood in a queue for them";
  const std::string_view work = "has changed since, or varies";
  for (const bool machine : {false, true}) {
    server.machine = machine;
    const std::string of_slow = told(share, {slow}, true, server);
    CHECK(has(of_slow, "That is not the share that the rate was found for"));
    CHECK_EQ(has(of_slow, queue), machine);
    CHECK_EQ(has(of_slow, work), !machine);
    const std::string of_quick = told(share, {quick}, true, server);
    CHECK(!has(of_quick, queue));
    CHECK(has(of_quick, work));
  }
}

TEST_CASE("load: a time of which the tool took over half is an upper limit, each by itself") {
  const load::options what = *typed({"localhost", "--rate", "1000"});
  // The tool took so long for the last 2 of 100 requests, and hardly anything for the others.
  const auto late_by = [](time::duration took) {
    load::tally seen = ten_seconds(1000, 1_ms);
    for (int i = 0; i < 205; ++i)
      seen.lateness.add(took);
    return seen;
  };
  const load::tally over = late_by(520_us), under = late_by(480_us);
  const std::string text = told(what, {over});
  CHECK(has(text, "\nlatency P50             1.00 ms\nlatency P90             1.00 ms\n"
                  "latency P99           < 1.00 ms\nlatency maximum         1.00 ms\n"));
  CHECK(has(text, "\n\"<\" before a time: the server was faster than that, "));
  CHECK(load::flaws(what, 1, {&over, 1}, {}).empty()); // the time itself says it
  CHECK(!has(told(what, {under}), "<"));
  CHECK(has(load::run_line(what, 1, over), "P50 1.00 ms, P99 < 1.00 ms"));
  CHECK(!has(load::run_line(what, 1, under), "<"));

  // Of several runs: what may be shorter in the slowest one may have been the lowest, and what may
  // be in the fastest one moves neither the median nor the highest.
  const load::tally slow = ten_seconds(1000, 3_ms), slower = ten_seconds(1000, 4_ms);
  load::tally slowest = ten_seconds(1000, 5_ms);
  for (int i = 0; i < 205; ++i)
    slowest.lateness.add(3_ms);
  CHECK(has(told(what, {over, slow, slower}),
            "\nlatency P99             3.00 ms    < 1.00 ms      4.00 ms\n"));
  CHECK(has(told(what, {slow, slower, slowest}),
            "\nlatency P99           < 4.00 ms    < 3.00 ms    < 5.00 ms\n"));

  // Each call has its own times, and the tool's delay is that of all.
  load::tally calls = under;
  calls.calls.resize(2);
  calls.calls[0].name = "GET /quick";
  calls.calls[1].name = "GET /slow";
  for (load::call_tally& each : calls.calls)
    each.done_in_time = 5000;
  calls.calls[0].latency.add(900_us);
  calls.calls[1].latency.add(2_ms);
  const std::string of_calls = told(what, {calls});
  CHECK(has(of_calls, "\nGET /quick                     500     900 us     900 us   < 900 us\n"
                      "GET /slow                      500    2.00 ms    2.00 ms    2.00 ms\n"));
  CHECK(has(of_calls, "\n\"<\" before a time: "));

  // One that had no answer yet may be longer, and then it is no upper limit.
  load::tally open = over;
  for (int i = 0; i < 300; ++i)
    open.latency.add_unfinished(1_ms);
  CHECK(has(told(what, {open}), "\nlatency P99           > 1.00 ms\n"));
  CHECK(!load::of_the_server(open.latency, open.lateness, 990).at_most);

  // The table of the shares has the same.
  load::share_result one{.asked = 25, .missing = "", .runs = {over}, .flaws = {}};
  CHECK(has(load::summary(what, "shop", 4, {&one, 1}), "1.00 ms      1.00 ms    < 1.00 ms\n"));
  one = {.asked = 25, .missing = "", .runs = {under}, .flaws = {"the tool stood still"}};
  CHECK(has(load::summary(what, "shop", 4, {&one, 1}), "1.00 ms      1.00 ms    < 1.00 ms  "));
}

TEST_CASE("load: the tool says when it is full itself") {
  const load::options what = *typed({"localhost", "--rate", "1000"});
  load::tally full = ten_seconds(1000, 1_ms);
  full.used.computed = 7'100_ms;
  CHECK(has(told(what, {full}), "busy for 71 % of the time"));
  full.used.computed = 6'900_ms;
  CHECK(!has(told(what, {full}), "busy"));
  CHECK(!has(told(what, {full}), "stood in line"));
  full.used = {900_ms, 100_ms};
  CHECK(has(told(what, {full}),
            "The tool's threads stood in line for a processor for 10.0 % of the time"));
  full.used = {960_ms, 40_ms};
  CHECK(!has(told(what, {full}), "stood in line"));
}

TEST_CASE("load: shares of the server's processors are read as percents, one or several") {
  using shares = std::vector<std::uint32_t>;
  const auto read = [](const char* text) {
    const auto what = typed({"localhost", "--server-cpu", text});
    return what ? what->server_cpu : shares{};
  };
  CHECK(read("50") == shares{50});
  CHECK(read("50%") == shares{50});
  CHECK(read("25,50%,75") == (shares{25, 50, 75}));
  CHECK(read("1,95") == (shares{1, 95}));
  for (const char* const bad : {"0", "96", "100", "", ",", "25,", "25, 50", "half", "0.5", "-5"})
    CHECK(has(refusal({"localhost", "--server-cpu", bad}), "takes percents from 1 to 95"));
  CHECK(has(refusal({"localhost", "--rate", "5", "--server-cpu", "50"}), "finds the rate itself"));
}

TEST_CASE("load: a run gets longer for a server whose share moves only when that is asked for") {
  CHECK_EQ(typed({"localhost", "--server-cpu", "50"})->seconds_at_most, 0u);
  const auto what =
      typed({"localhost", "--server-cpu", "50", "--seconds", "4", "--seconds-at-most", "20"});
  REQUIRE(what);
  CHECK_EQ(what->seconds, 4u);
  CHECK_EQ(what->seconds_at_most, 20u);
  CHECK(typed({"localhost", "--server-cpu", "50", "--seconds", "4", "--seconds-at-most", "4"}));
  CHECK(
      has(refusal({"localhost", "--server-cpu", "50", "--seconds", "5", "--seconds-at-most", "4"}),
          "is less than --seconds, 5"));
  CHECK(has(refusal({"localhost", "--seconds-at-most", "20"}), "is for --server-cpu"));
  CHECK(has(refusal({"localhost", "--server-cpu", "50", "--seconds-at-most", "0"}),
            "takes a whole number from 1"));
}

TEST_CASE("load: the server's processes and processors can be named") {
  const auto what = typed({"localhost", "--server-pid", "4711,12", "--server-processors", "4"});
  REQUIRE(what);
  CHECK(what->server_pid == (std::vector<int>{4711, 12}));
  CHECK_EQ(what->server_processors, 4u);
  CHECK(typed({"localhost"})->server_pid.empty());
  CHECK_EQ(typed({"localhost"})->server_processors, 0u);
  for (const char* const bad : {"0", "", "12,", "shop", "-5", "99999999999"})
    CHECK(has(refusal({"localhost", "--server-pid", bad}), "--server-pid takes"));
  CHECK(has(refusal({"localhost", "--server-processors", "0"}), "--server-processors takes"));
}

TEST_CASE("load: so little computing that somebody else must do the work is not believed") {
  CHECK(load::believable(1_s, 1'000'000, 1));
  CHECK(!load::believable(999_ms, 1'000'000, 1));
  CHECK(load::believable(100_ms, 1'000'000, 10)); // ten in one piece
  CHECK(!load::believable(99_ms, 1'000'000, 10));
  CHECK(load::believable(0_s, 0, 1));
  const load::options what = *typed({"localhost"});
  const load::server_use other{
      .name = "shop", .processors = 4, .shares = {}, .unknown = load::too_little_text()};
  const std::string text = told(what, {ten_seconds(1000, 1_ms)}, true, other);
  CHECK(has(text, "How much the server computed is not known: the server's processes computed less "
                  "than a microsecond for each request, so another process does its work. Name "
                  "that one with --server-pid.\n"));
  CHECK(!has(text, "waited for something else"));
}

TEST_CASE("load: standing in line is the reason for a small share only when it cost that much") {
  CHECK(load::line_is_why(0.5, 0.5, 0.9));     // half of its processor went to another program
  CHECK(!load::line_is_why(0.002, 0.54, 0.5)); // it waits for its disk, and computes nothing
  CHECK(load::line_is_why(0.4, 0.2, 0.6));     // half of what is missing
  CHECK(!load::line_is_why(0.4, 0.19, 0.6));   // less than that
  CHECK(!load::line_is_why(0.88, 0.04, 0.9));  // hardly any wait
}

TEST_CASE("load: a full thread is named before a wait for processors, and that before the rest") {
  using load::limit;
  const load::server_look full{.share = 0.24, .busiest = 0.93, .in_line = 0.06};
  CHECK(load::what_stops(0.25, full, full, 0.9) == limit::thread);
  const load::server_look taken{.share = 0.5, .busiest = 0.5, .in_line = 0.5};
  CHECK(load::what_stops(0.9, taken, taken, 0.9) == limit::line);
  // One processor, so its one thread is no other limit than that.
  const load::server_look all{.share = 0.92, .busiest = 0.92, .in_line = 0.01};
  CHECK(load::what_stops(0.95, all, all, 0.9) == limit::processors);
  const load::server_look idle{.share = 0.3, .busiest = 0.3, .in_line = 0.01};
  CHECK(load::what_stops(0.5, idle, idle, 0.71) == limit::tool);
  CHECK(load::what_stops(0.5, idle, idle, 0.7) == limit::elsewhere);
}

TEST_CASE("load: the processor of this computer that is busiest with devices is read off twice") {
  using durations = std::vector<time::duration>;
  const durations before = {1_s, 5_s, 2_s};
  const auto most = load::busiest_for_devices(before, durations{1100_ms, 6960_ms, 2_s}, 2_s);
  REQUIRE(most);
  CHECK_EQ(most->number, 1);
  CHECK(most->share > 0.979 && most->share < 0.981);
  // Its clock and ours are not read at one moment.
  CHECK_EQ(load::busiest_for_devices(before, durations{1_s, 5_s, 4050_ms}, 2_s)->share, 1.0);
  CHECK_EQ(load::busiest_for_devices(before, before, 2_s)->share, 0.0);
  // Nobody said it, or of other processors than before.
  CHECK(!load::busiest_for_devices({}, {}, 2_s));
  CHECK(!load::busiest_for_devices(before, {}, 2_s));
  CHECK(!load::busiest_for_devices(before, durations{1_s, 5_s}, 2_s));
}

TEST_CASE("load: a full way to a machine is the reason when the machine is not full") {
  using load::limit;
  const load::device_look full{.number = 5, .share = 0.98};
  const load::device_look busy{.number = 5, .share = 0.9};
  // As a machine on Hyper-V had it with 94,055 requests a second by h2c.
  const load::server_look one{.share = 0.782, .busiest = 0.782};
  CHECK(load::what_stops(0.95, one, one, 0.1, full) == limit::way);
  CHECK(load::what_stops(0.95, one, one, 0.75, full) == limit::way); // that may be; this is
  CHECK(load::what_stops(0.95, one, one, 0.1, busy) == limit::elsewhere);
  CHECK(load::what_stops(0.95, one, one, 0.1, std::nullopt) == limit::elsewhere);
  // 75 % at 0.891 in another look before.
  const load::server_look before{.share = 0.891, .busiest = 0.891};
  CHECK(load::what_stops(0.75, one, before, 0.1, full) == limit::way);
  CHECK(load::what_stops(0.75, one, before, 0.1, busy) == limit::held_up);
  // Four processors by https, and the same with a core that is full.
  const load::server_look four{.share = 0.466, .busiest = 0.897};
  CHECK(load::what_stops(0.5, four, four, 0.1, full) == limit::way);
  CHECK(load::what_stops(0.5, four, four, 0.1, std::nullopt) == limit::elsewhere);
  const load::server_look core{.share = 0.466, .busiest = 0.903};
  CHECK(load::what_stops(0.5, core, core, 0.1, full) == limit::thread);
  const load::server_look all{.share = 0.95, .busiest = 0.95};
  CHECK(load::what_stops(0.95, all, all, 0.1, full) == limit::processors);
  CHECK(load::what_stops(0.75, all, all, 0.1, full) == limit::held_up);
  CHECK(load::what_stops(0.3, core, core, 0.1, full) == limit::held_up);

  CHECK_EQ(load::not_by_way_text(full, 94'055.5, 0.782, 1, std::nullopt),
           "not reached: the way to the machine was full (Windows' processor 5 spent 98 % on the "
           "network) at 94,055 requests a second, the machine at 78.2 % of 1 processor");
  CHECK_EQ(load::not_by_way_text(full, 112'808, 0.466, 4, load::core_look{0, 0.897}),
           "not reached: the way to the machine was full (Windows' processor 5 spent 98 % on the "
           "network) at 112,808 requests a second, the machine at 46.6 % of 4 processors, core 0 "
           "at 89.7 %");
}

TEST_CASE("load: runs whose requests queued before a full way are told so, and no others") {
  load::options what = *typed({"localhost", "--rate", "1000", "--connections", "8"});
  what.server_cpu = {80};
  const load::tally quick = ten_seconds(1000, 7_ms);
  const load::tally slow = ten_seconds(1000, 9_ms);
  const load::device_look full{.number = 5, .share = 0.98};
  const load::server_use its{.name = "the machine",
                             .processors = 1,
                             .shares = {0.708},
                             .busiest = {0.708},
                             .machine = true,
                             .ways = {full}};
  const std::string_view way = "the way to the machine was full (Windows' processor 5";
  const auto missed = [&](const load::tally& run, const load::server_use& use) {
    return load::missed_by_the_way(what, 1, std::vector{run}, use);
  };
  CHECK_EQ(missed(slow, its),
           "not reached: the way to the machine was full (Windows' processor 5 spent 98 % on the "
           "network) at 1,000 requests a second, the machine at 70.8 % of 1 processor");
  const std::string text = told(what, {slow}, true, its);
  CHECK(has(text, "whatever the share says: the way to the machine was full"));
  CHECK_EQ(missed(quick, its), "");
  const auto changed = [&](auto change) {
    load::server_use use = its;
    change(use);
    return use;
  };
  CHECK_EQ(missed(slow, changed([](auto& use) { use.shares = use.busiest = {0.79}; })), "");
  CHECK_EQ(missed(slow, changed([](auto& use) { use.shares = use.busiest = {0.95}; })), "");
  CHECK_EQ(missed(slow, changed([](auto& use) { use.busiest = {0.95}; })), "");
  CHECK_EQ(missed(slow, changed([](auto& use) { use.ways[0].share = 0.9; })), "");
  const load::server_use unread = changed([](auto& use) { use.ways.clear(); });
  CHECK_EQ(missed(slow, unread), "");
  CHECK(has(told(what, {slow}, true, unread), "the machine, what it waits for, its host"));
  // One of two runs says nothing of the other.
  const load::server_use two = changed([](auto& use) {
    use.shares = use.busiest = {0.708, 0.708};
    use.ways.push_back({.number = 5, .share = 0.5});
  });
  CHECK_EQ(load::missed_by_the_way(what, 1, std::vector{slow, slow}, two), "");
  // Of a program it is never said.
  CHECK_EQ(missed(slow, changed([](auto& use) { use.machine = false; })), "");

  // Without a rate the reason is told too.
  const load::options flat = *typed({"localhost", "--connections", "8"});
  const std::string of_flat = told(flat, {quick}, true, its);
  CHECK(has(of_flat, way));
  CHECK(!has(of_flat, "it waited for something else"));
  const std::string of_unread = told(flat, {quick}, true, unread);
  CHECK(!has(of_unread, way));
  CHECK(has(of_unread, "it waited for something else"));
}

TEST_CASE("load: a run that has a fault or reached its share is not missed by a full way") {
  load::options what = *typed({"localhost", "--rate", "1000", "--connections", "8"});
  what.server_cpu = {75};
  load::server_use use{.name = "the machine",
                       .processors = 1,
                       .shares = {0.648},
                       .busiest = {0.648},
                       .machine = true,
                       .ways = {{.number = 5, .share = 0.98}}};
  const load::tally good = ten_seconds(1000, 9_ms);
  const auto missed = [&](auto change) {
    load::tally run = good;
    change(run);
    return !load::missed_by_the_way(what, 1, std::vector{good, run},
                                    [&] {
                                      load::server_use two = use;
                                      two.shares.push_back(use.shares[0]);
                                      two.ways.push_back(use.ways[0]);
                                      return two;
                                    }())
                .empty();
  };
  const auto same = [](auto&) {};
  REQUIRE(missed(same));
  // One wrong answer is enough: the numbers of a run stand on the page, those of a look do not.
  CHECK(!missed([](auto& run) { run.wrong_status = 1; }));
  CHECK(!missed([](auto& run) { run.unanswered = 1; }));
  CHECK(!missed([](auto& run) { run.silent = 1; }));
  CHECK(!missed([](auto& run) { run.not_open = 1; }));
  CHECK(!missed([](auto& run) { run.broken_off = 1; }));
  CHECK(!missed([](auto& run) { run.broke_rules = 1; }));
  // A full thread of the tool, of two whose mean is 45 %.
  CHECK(missed([](auto& run) { run.busiest_thread = 8'400_ms; }));
  CHECK(!missed([](auto& run) { run.busiest_thread = 8'500_ms; }));

  // At the share or above it the miss stays what it is, and the way is told in the report.
  const load::tally behind = [&] {
    load::tally run = good;
    run.due_in_time = run.asked = 20'000;
    return run;
  }();
  for (const double share : {0.75, 0.762, 0.848}) {
    use.shares = use.busiest = {share};
    CHECK_EQ(load::missed_by_the_way(what, 1, std::vector{behind}, use), "");
    CHECK(has(told(what, {behind}, true, use), "whatever the share says: the way to the machine"));
  }
  use.shares = use.busiest = {0.748};
  CHECK(!load::missed_by_the_way(what, 1, std::vector{behind}, use).empty());
}

TEST_CASE("load: a server that was far above a share is not full when it does not hold it") {
  using load::limit;
  const load::server_look still{.share = 0.01, .busiest = 0.02, .in_line = 0};
  const load::server_look one_thread{.share = 0.5, .busiest = 0.99, .in_line = 0.01};
  CHECK(load::what_stops(0.25, still, one_thread, 0.1) == limit::held_up);
  CHECK(load::what_stops(0.46, still, one_thread, 0.1) == limit::thread);
  const load::server_look all{.share = 0.97, .busiest = 0.97, .in_line = 0.01};
  CHECK(load::what_stops(0.75, still, all, 0.1) == limit::held_up);
  CHECK(load::what_stops(0.93, still, all, 0.1) == limit::processors);
  // What held it up is named when it is seen.
  CHECK(load::what_stops(0.75, still, all, 0.9) == limit::tool);
  const load::server_look crowded{.share = 0.4, .busiest = 0.4, .in_line = 0.5};
  CHECK(load::what_stops(0.75, crowded, all, 0.1) == limit::line);
  CHECK_EQ(load::held_up_text(25, 0.497, 2),
           "the server did not hold a rate for 25 %, and it has used 49.7 % of 2 processors "
           "before. So it is not full: something held it up meanwhile, in it or on this computer. "
           "Measure again, and with more --connections when it is the same");
}

TEST_CASE("load: databases or a tool that were full before the server take its place") {
  using load::full_one;
  load::options what = *typed({"localhost"});
  std::vector<load::tally> runs = {ten_seconds(1000, 1_ms)};
  load::server_use use{.name = "shop", .processors = 4, .shares = {0.6}, .busiest = {0.7}};
  use.databases_processors = 2;
  use.databases_shares = {0.93};
  const auto who = [&] { return load::who_was_full(what, 1, runs, use); };
  const auto flaw = [&](std::string_view name) {
    const auto all = load::flaws(what, 1, runs, use);
    return std::find(all.begin(), all.end(), name) != all.end();
  };
  CHECK(who() == full_one::databases);
  std::string text = told(what, runs, true, use);
  CHECK(has(text,
            "\nTHE DATABASES WERE FULL, AND THE SERVER HAD 40 % idle: they computed for 93 % "
            "of the time of 2 processors. So these numbers say what the databases can do, and "
            "nothing of what the server can.\n"));
  CHECK(has(text, "\ndatabases' CPU           93.0 %\n"));
  CHECK(!has(text, "waited for something else"));
  CHECK(flaw("the databases were full, and not the server"));

  use.shares = {0.9}; // both are: it is the server's limit too
  CHECK(who() == full_one::server);
  text = told(what, runs, true, use);
  CHECK(
      has(text, "The databases were full too: they computed for 93 % of the time of 2 processors"));
  CHECK(has(text, "all that it could do"));
  CHECK(flaw("the databases were full"));
  use.shares = {0.4}; // of four processors, with one thread that can do no more
  use.busiest = {0.95};
  CHECK(who() == full_one::server);

  use.busiest = {0.5};
  use.databases_shares = {0.84};
  CHECK(who() == full_one::elsewhere);
  CHECK(!has(told(what, runs, true, use), "databases were full"));
  runs[0].used.computed = 8_s; // of ten: busy, and could do more
  CHECK(who() == full_one::elsewhere);
  text = told(what, runs, true, use);
  CHECK(!has(text, "waited for something else"));
  CHECK(flaw("the tool was busy"));
  runs[0].used.computed = 8'600_ms;
  CHECK(who() == full_one::tool);
  text = told(what, runs, true, use);
  CHECK(has(text, "\nTHIS PROGRAM WAS FULL, AND THE SERVER HAD 60 % idle: "));
  CHECK(flaw("the tool was full, and not the server"));
  CHECK(!flaw("the tool was busy"));

  // memcached's threads, or the one of a connection to PostgreSQL, while other processors idle.
  use.databases_busiest = {0.97};
  CHECK(who() == full_one::tool); // that is sure, and the thread may be of no concern
  runs[0].used.computed = 2_s;
  CHECK(who() == full_one::databases);
  text = told(what, runs, true, use);
  CHECK(has(text, "\nONE THREAD OF THE DATABASES WAS FULL, AND THE SERVER HAD 60 % idle: it "
                  "computed for 97 % of the time, "));
  CHECK(!has(text, "THE DATABASES WERE FULL"));
  CHECK(flaw("the databases were full, and not the server"));
  use.databases_busiest = {0.89};
  CHECK(who() == full_one::elsewhere);
  use.databases_busiest = {};

  // A server that did all that was asked for need not be full, and a full database slows it all
  // the same.
  what.rate = 100;
  runs[0].due_in_time = runs[0].ended_in_time = 1000;
  CHECK(who() == full_one::nobody);
  use.databases_shares = {0.93};
  CHECK(who() == full_one::nobody);
  CHECK(flaw("the databases were full"));
  runs[0].due_in_time = 5000;
  CHECK(who() == full_one::databases);
  use.shares = {}; // a server that is not seen
  CHECK(who() == full_one::nobody);
  CHECK_EQ(load::name_of(full_one::nobody), "");
  CHECK_EQ(load::name_of(full_one::elsewhere), "elsewhere");
}

TEST_CASE("load: a server that just reaches the share is not told that it cannot") {
  CHECK_EQ(load::full_text(75, 0.246, 4, load::limit::thread),
           "  75 % is more than this server can use: it is full at 24.6 % of 4 processors, since "
           "one of its threads computes all the time.\n");
  CHECK_EQ(load::full_text(25, 0.249, 4, load::limit::processors),
           "  25 % is more than this server can use: it is full at 24.9 % of 4 processors.\n");
  CHECK_EQ(load::full_text(25, 0.25, 4, load::limit::processors),
           "  25 % is all that this server can use, so it does not stay there: it is full at "
           "25.0 % of 4 processors.\n");
}

TEST_CASE("load: a share that a server does not reach is told with the most that it did") {
  using load::limit;
  CHECK_EQ(load::not_reached_text(0.332, 4, 8028.4, limit::thread, load::core_look{0, 0.981}),
           "not reached: at most 33.2 % of 4 processors, core 0 full at 98.1 %, 8,028 requests a "
           "second");
  CHECK_EQ(load::core_text(load::core_look{2, 0.897}), ", core 2 at 89.7 %");
  CHECK_EQ(load::core_text(std::nullopt), "");
  // Of a machine: how far the other two were from their limits.
  CHECK_EQ(load::others_text(0.681, load::device_look{.number = 5, .share = 0.86}),
           ", the load tool at 68.1 %, Windows' processor 5 at 86.0 % for devices");
  CHECK_EQ(load::others_text(0.681, std::nullopt), ", the load tool at 68.1 %");
  CHECK_EQ(load::not_reached_text(0.429, 4, 114'448, limit::thread, load::core_look{0, 0.934},
                                  load::others_text(0.681, std::nullopt)),
           "not reached: at most 42.9 % of 4 processors, core 0 full at 93.4 %, the load tool at "
           "68.1 %, 114,448 requests a second");
  CHECK_EQ(load::not_reached_text(0.246, 4, 900, limit::thread, std::nullopt),
           "not reached: at most 24.6 % of 4 processors, one of its threads full, 900 requests a "
           "second");
  CHECK_EQ(load::not_reached_text(0.93, 1, 900, limit::processors, std::nullopt),
           "not reached: at most 93.0 % of 1 processor, all full, 900 requests a second");
}

TEST_CASE("load: that nobody was full is said of a machine alone, when all else was looked at") {
  using load::limit;
  const load::looked_at all{.machine = true,
                            .processors = 4,
                            .scenario = "cached-queries",
                            .way_known = true,
                            .wanted = 0.5,
                            .at_most = 0.429};
  CHECK(load::nobody_was_full(limit::elsewhere, all));
  // Somebody was full, or held it up, or the tool was busy.
  for (const limit why : {limit::thread, limit::line, limit::processors, limit::way, limit::tool,
                          limit::held_up, limit::unsure})
    CHECK(!load::nobody_was_full(why, all));
  const auto without = [&](auto change) {
    load::looked_at at = all;
    change(at);
    return load::nobody_was_full(limit::elsewhere, at);
  };
  CHECK(!without([](auto& at) { at.machine = false; }));
  CHECK(!without([](auto& at) { at.processors = 1; }));
  CHECK(without([](auto& at) { at.processors = 2; }));
  for (const std::string_view asks : {"me", "browse", "db", "queries", "updates", "fortunes", ""})
    CHECK(!without([&](auto& at) { at.scenario = asks; }));
  CHECK(!without([](auto& at) { at.way_known = false; }));
  CHECK(!without([](auto& at) { at.at_most = 0.5; })); // it had the share once

  CHECK_EQ(load::nobody_full_text("42.9 % of 4 processors, core 0 at 87.2 %", 512, 108'349.6),
           "not reached: nobody was full: at most 42.9 % of 4 processors, core 0 at 87.2 %, with "
           "up to 512 connections, 108,349 requests a second");
}

TEST_CASE("load: a rate that a little more or less of the server's CPU changes a lot is told") {
  CHECK_EQ(load::rough_rate(0.2), "1 point of its CPU is 20 % of the rate");
  CHECK_EQ(load::rough_rate(0.04), "");
}

TEST_CASE("load: requests that were perhaps dropped are marked on the run's line too") {
  const load::options what = *typed({"localhost"});
  load::tally seen = ten_seconds(1000, 1_ms);
  CHECK(!has(load::run_line(what, 1, seen), "perhaps"));
  seen.idle_requests = 12;
  CHECK(has(load::run_line(what, 1, seen), "; 12 perhaps dropped\n"));
  CHECK(load::flaws(what, 1, {&seen, 1}, {}) == std::vector<std::string>{"12 perhaps dropped"});
}

TEST_CASE("load: a full thread in a server that is not full is told, and sockets not seen") {
  load::options what = *typed({"localhost"});
  const std::vector<load::tally> runs = {ten_seconds(1000, 1_ms)};
  load::server_use one{.name = "shop", .processors = 4, .shares = {0.26}, .busiest = {0.97}};
  const std::string text = told(what, runs, true, one);
  CHECK(has(text, "One thread of the server computed for 97 % of the time: it is full, though the "
                  "server's processors are not.\n"));
  CHECK(!has(text, "waited for something else"));
  CHECK(!has(text, "Beside it"));
  one.shares = {0.96}; // all are
  CHECK(!has(told(what, runs, true, one), "One thread"));
  one.shares = {0.26};
  one.busiest = {0.86}; // not full, and near enough to it to be seen in the table
  one.hidden = 2;
  CHECK(!has(told(what, runs, true, one), "One thread"));
  CHECK(has(told(what, runs, true, one), "\nits busiest thread       86.0 %\n"));
  CHECK(has(told(what, runs, true, one), "Beside it 2 more sockets listen there"));
  what.server_processors = 4;
  CHECK(has(told(what, runs, true, one), "of 4 processors, as --server-processors says. Its"));
}

TEST_CASE("load: the smaller the share, the nearer the runs have to be to it") {
  const std::vector<load::tally> runs = {ten_seconds(1000, 1_ms)};
  const auto moved = [&](const char* wanted, double share) {
    return has(
        told(*typed({"localhost", "--server-cpu", wanted}), runs, true, {"shop", 4, {share}}),
        "That is not the share");
  };
  CHECK(!moved("25", 0.274));
  CHECK(moved("25", 0.276));
  CHECK(!moved("75", 0.795));
  CHECK(moved("75", 0.805));
  CHECK(!moved("5", 0.059));
  CHECK(moved("5", 0.061));
}

TEST_CASE("load: the table has the server's share, of what, and whether it is the wanted one") {
  load::options what = *typed({"localhost", "--server-cpu", "50"});
  what.rate = 1000;
  const std::vector<load::tally> runs(3, ten_seconds(1000, 1_ms));
  const std::string right = told(what, runs, true, {"shop (process 7)", 4, {0.49, 0.53, 0.512}});
  CHECK(has(right, "1,000 requests a second for 50 % of the server's processors\n"));
  CHECK(has(right, "server's CPU             51.2 %       49.0 %       53.0 %\n"));
  CHECK(has(right, "what shop (process 7) computed, of the time of 4 processors, on which it may "
                   "run. Its busiest thread is told of one processor: near 100 % its"));
  CHECK(!has(right, "not the share"));
  CHECK(!has(right, "stood in line"));
  CHECK(
      has(told(what, runs, true, {"shop", 4, {0.5, 0.5, 0.5}, 0.19}),
          "Its threads stood in line for a processor for 19.0 % of the time that they wanted one, "
          "so the times are longer than its own.\n"));
  const std::string moved = told(what, runs, true, {"shop", 1, {0.56, 0.57, 0.58}});
  CHECK(has(moved, "of the time of 1 processor, on"));
  CHECK(has(moved, "That is not the share that the rate was found for"));
  CHECK(!has(told(what, runs), "server's CPU"));
}

TEST_CASE("load: a server that is not full without a rate is not said to be") {
  const load::options what = *typed({"localhost"});
  const std::vector<load::tally> runs = {ten_seconds(1000, 1_ms)};
  const std::string waits = told(what, runs, true, {"shop", 4, {0.3}});
  CHECK(has(waits, "The server's processors were not full"));
  CHECK(!has(waits, "all that it could do"));
  // One that waits for its processors does not wait for something else.
  const std::string crowded = told(what, runs, true, {"shop", 4, {0.3}, 0.8});
  CHECK(!has(crowded, "waited for something else"));
  CHECK(!has(crowded, "all that it could do"));
  CHECK(has(crowded, "Its threads stood in line for a processor for 80.0 %"));
  const std::string full = told(what, runs, true, {"shop", 4, {0.97}});
  CHECK(!has(full, "were not full"));
  CHECK(has(full, "all that it could do"));
}

TEST_CASE("load: several shares stand under each other, with what is wrong with each") {
  const load::options what = *typed({"localhost"});
  const std::vector<load::share_result> all = {
      {.asked = 25,
       .missing = "",
       .share = 0.251,
       .busiest = 0.3,
       .runs = {ten_seconds(900, 3_ms), ten_seconds(1100, 1_ms), ten_seconds(1000, 2_ms)},
       .flaws = {}},
      {.asked = 50,
       .missing = "",
       .share = 0.448,
       .busiest = 0.86,
       .seconds = 20, // so the rate is of these, not of the ten that were asked for
       .connections = 256,
       .runs = {ten_seconds(24'000, 7_ms)},
       .flaws = {"12 went wrong", "rate not held"}},
      {.asked = 75, .missing = "full at 46 % of 4 processors", .runs = {}, .flaws = {}}};
  CHECK_EQ(load::summary(what, "shop (process 7)", 4, all),
           "\nThe CPU that shop (process 7) used, of 4 processors\n"
           "asked for      used    its busiest thread    requests a second          P50          "
           "P90          P99\n"
           "     25 %    25.1 %                30.0 %                1,000      2.00 ms      "
           "2.00 ms      2.00 ms\n"
           "     50 %    44.8 %                86.0 %               12,000      7.00 ms      "
           "7.00 ms      7.00 ms    with 256 connections, 12 went wrong, rate not held\n"
           "     75 %         -    full at 46 % of 4 processors\n"
           "Two servers at the same share do not answer as many requests a second. To compare "
           "their times, measure both at one --rate as well.\n");
}

TEST_CASE("load: each warning under a table has its words for the summary's row") {
  using words = std::vector<std::string>;
  load::options what = *typed({"localhost", "--server-cpu", "50"});
  what.rate = 1000;
  const load::server_use fine{.name = "shop", .processors = 4, .shares = {0.5}, .busiest = {0.6}};
  const auto flaws = [&](const load::tally& run, const load::server_use& server) {
    return load::flaws(what, 1, {&run, 1}, server);
  };
  const load::tally good = ten_seconds(1000, 1_ms);
  CHECK(flaws(good, fine) == words{});
  load::tally bad = good;
  bad.right_late = 1200;
  CHECK(flaws(bad, fine) == words{"1,200 went wrong"});
  bad = good;
  bad.unanswered = 7;
  CHECK(flaws(bad, fine) == words{"7 unanswered"});
  bad = good;
  bad.broke_rules = 1;
  CHECK(flaws(bad, fine) == words{"the server broke a rule"});
  bad = good;
  bad.datagrams_lost = 1;
  CHECK(flaws(bad, fine) == words{"the tool lost datagrams"});
  bad = good;
  bad.ended_in_time = 5000;
  CHECK(flaws(bad, fine) == words{"rate not held"});
  bad = good;
  bad.used = {8_s, 0_s};
  CHECK(flaws(bad, fine) == words{"the tool was busy"});
  bad.used = {1_s, 1_s};
  CHECK(flaws(bad, fine) == words{"the tool stood in line"});
  load::server_use server = fine;
  server.shares = {0.4};
  CHECK(flaws(good, server) == words{"not the share asked for"});
  server = fine;
  server.busiest = {0.95};
  CHECK(flaws(good, server) == words{"a thread of the server was full"});
  server = fine;
  server.in_line = 0.2;
  CHECK(flaws(good, server) == words{"the server stood in line"});
}

TEST_CASE("load: the file for a result has a name, or there is none") {
  const auto kept = typed({"localhost", "--result=a.json"});
  REQUIRE(kept);
  CHECK_EQ(kept->result, "a.json");
  const auto told = typed({"localhost"});
  REQUIRE(told);
  CHECK(told->result.empty());
  CHECK_EQ(refusal({"localhost", "--result"}), "--result needs a file after it");
  CHECK_EQ(refusal({"localhost", "--result="}), "--result needs a file after it");
}

TEST_CASE("load: a scenario is read with its count") {
  const auto shop = typed({"localhost:8080", "--scenario", "browse"});
  REQUIRE(shop);
  CHECK_EQ(shop->mix.name, "browse");
  CHECK_EQ(shop->mix.count, 0u);
  const auto rows = typed({"--count=500", "localhost:8080/", "--scenario=queries"});
  REQUIRE(rows);
  CHECK_EQ(rows->mix.count, 500u);
  CHECK(typed({"localhost", "--scenario", "json", "--header", "Authorization: a"}).has_value());

  CHECK(refusal({"localhost", "--scenario", "Browse"})
            .starts_with("there is no scenario \"Browse\". There are browse, browse-login, "));
  CHECK(refusal({"localhost", "--scenario"}).ends_with("cached-queries, fortunes"));
  CHECK(has(refusal({"localhost", "--scenario="}), "needs a name after it, one of browse, "));
  CHECK_EQ(refusal({"localhost", "--count", "5"}), "--count belongs to a --scenario");
  CHECK(
      has(refusal({"localhost", "--scenario", "db", "--count", "5"}), "db has no number of rows"));
  CHECK(has(refusal({"localhost", "--scenario", "queries", "--count", "501"}), "from 1 to 500"));
  CHECK_EQ(refusal({"localhost/products", "--scenario", "products"}),
           "a --scenario has pages of its own: give the server's address alone, without "
           "\"/products\"");
  CHECK(has(refusal({"localhost", "--scenario", "me", "--header", "Authorization: Bearer a"}),
            "the scenario me sends its own Authorization: leave that --header out"));
  CHECK(has(refusal({"localhost", "--scenario", "json", "--header", "content-type: a"}),
            "sends its own content-type"));

  const std::string help = load::help_text();
  for (const load::scenario_line& each : load::scenarios())
    CHECK(has(help, "\n  " + std::string(each.name) + " "));
}

TEST_CASE("load: the table of a scenario has a line for each call that was made") {
  const load::options what = *typed({"localhost:8080", "--scenario", "queries", "--count", "7"});
  load::tally seen = ten_seconds(1000, 2_ms);
  seen.calls.resize(3);
  seen.calls[0].name = "GET /products/{id}";
  seen.calls[0].done_in_time = 9000;
  seen.calls[0].latency.add(1_ms);
  seen.calls[1].name = "POST /orders";
  seen.calls[1].done_in_time = 14;
  seen.calls[1].not_right = 3;
  seen.calls[1].latency.add(5_ms);
  seen.calls[2].name = "POST /login";
  seen.wrong_content = 3;
  seen.asked = seen.right + 3;
  CHECK(!has(told(what, {seen, seen}), "never got a place"));
  load::tally short_of_places = seen;
  short_of_places.asked += 2; // of which nobody knows which calls they would have been
  short_of_places.unanswered = 2;
  CHECK(has(told(what, {seen, short_of_places}),
            "\n2 requests never got a place on a connection, so nobody drew which call it would "
            "be: only the numbers of all calls together have that.\n"));
  const std::string text = told(what, {seen, seen});
  CHECK(has(text, "\nhttp://localhost:8080/, the scenario queries with 7 rows\n"));
  CHECK(has(text, "\nof these                  a second        P50        P90        P99\n"
                  "GET /products/{id}             900    1.00 ms    1.00 ms    1.00 ms\n"
                  "POST /orders                     1    5.00 ms    5.00 ms    5.00 ms"
                  "    6 without a right answer\n\n"));
  CHECK(!has(text, "POST /login"));
  CHECK(has(text, "got another content than the right one has, and do not count as done."));
  CHECK(!has(text, "goes alone"));
  seen.waited_for_acts = true;
  CHECK(has(told(what, {ten_seconds(1, 1_ms), seen}), "goes alone on its connection"));

  // One call alone is the whole table.
  seen.calls.resize(1);
  CHECK(!has(told(what, {seen}), "of these "));
}

TEST_CASE("load: what the databases lack stands before all that is said of the numbers") {
  const load::options what = *typed({"localhost:8080", "--scenario", "buy"});
  load::server_use use;
  use.cache_text = "memcached was asked.";
  const load::tally seen = ten_seconds(1000, 2_ms);
  const std::vector<load::tally> runs = {seen};
  const std::string good = load::report(what, 1, true, runs, use);
  CHECK(has(good, "\nmemcached was asked.\n"));
  CHECK(!has(good, "DATABASE"));
  const auto flaw = [&](std::string_view name) {
    for (const std::string& each : load::flaws(what, 1, runs, use))
      if (each == name)
        return true;
    return false;
  };
  CHECK(!flaw("the database does not have the work"));
  CHECK(!flaw("not the cache's usual work"));
  use.not_kept = {"it has 0 orders more", "and no lines"};
  use.cache_doubt = "Hardly.";
  const std::string bad = load::report(what, 1, true, runs, use);
  CHECK(has(bad, "\nTHE DATABASE DOES NOT HAVE THIS WORK, so these numbers are not the shop's:\n"
                 "  it has 0 orders more\n  and no lines\nmemcached was asked. Hardly.\n"));
  CHECK(flaw("the database does not have the work"));
  CHECK(flaw("not the cache's usual work"));
}

TEST_CASE("load: orders that crossed with an idle connection's end have a line of their own") {
  const load::options what = *typed({"localhost:8080", "--scenario", "buy"});
  load::tally seen = ten_seconds(1000, 2_ms);
  seen.asked += 3;
  seen.idle_lost = 3;
  const std::string text = told(what, {seen});
  CHECK(has(text, "that change something got lost with a connection that ended just after it had "
                  "been idle"));
  CHECK(has(text, "does not send such a request twice."));
  CHECK_EQ(seen.went_wrong(), 0u);
  CHECK(has(load::run_line(what, 1, seen), "; 3 perhaps lost by the server\n"));
  CHECK(!has(load::run_line(what, 1, ten_seconds(1000, 2_ms)), "perhaps"));
}

TEST_CASE("load: without a right answer there is no table of zeros") {
  const load::options what = *typed({"localhost"});
  load::tally none;
  none.asked = none.lost = 50;
  const std::string text = told(what, {none, none, none});
  CHECK(has(text, "No right answer came.\n150 requests (100.0 %) got lost"));
  none.lost = 49;
  none.wrong_content = 1;
  CHECK(has(told(what, {none}), "\n1 request (2.0 %) got a content of another length"));
  CHECK(!has(text, "latency"));
}
