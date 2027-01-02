// HTTP/3: whole runs on virtual time over vtr's own QUIC, against a server whose every stream has a
// known delay, and which breaks what a server can break.
#include "../probe.hpp"
#include "http3_runs.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/net/run.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/tls/testing/test_credentials.hpp>

using namespace vtr;
using namespace vtr::literals;
using load::testing::ends_of;
using load::testing::h3_answer;
using load::testing::h3_frame;
using load::testing::h3_section;
using load::testing::has;
using load::testing::http3_behaviour;
using load::testing::http3_reply;
using load::testing::http3_served;
using load::testing::ms;
using load::testing::near;
using load::testing::network;
using load::testing::speaks_h3;
using load::testing::words_of;
using h3 = http3::error_code;

namespace {

const std::string& settings = load::testing::h3_settings;

load::part a_part() { return load::testing::http3_part(); }
load::tally run(const load::part& mine, const http3_behaviour& how, http3_served& seen,
                double rate = 0) {
  return load::testing::run_http3(mine, how, seen, {.rate = rate});
}

} // namespace

TEST_CASE("load: with HTTP/3 a slow answer holds no other, and each has its own time and verdict") {
  load::part what = a_part();
  what.at_once = 4;
  http3_behaviour how;
  how.answer = [](std::uint64_t number) {
    http3_reply out;
    if (number % 5 == 0) {
      out.takes = 101_ms;
      out.status = "503";
    }
    return out;
  };
  http3_served seen;
  const load::tally told = run(what, how, seen);
  CHECK_EQ(seen.connections, 1u);
  CHECK_EQ(seen.most_open, 4u);
  CHECK_EQ(told.asked, ends_of(told));
  CHECK_EQ(told.other_status, 503);
  CHECK_EQ(told.right + told.wrong_status, told.asked);
  CHECK(near(static_cast<double>(told.wrong_status) / static_cast<double>(told.asked), 0.2, 0.01));
  CHECK(near(ms(told.latency.within(500)), 1, 0.02));
  CHECK(near(static_cast<double>(told.done_in_time), 4 * 4 * 2'000 / 105.0, 15));
  CHECK_EQ(seen.goodbyes, 1u);
  CHECK_EQ(seen.last_code, http3::code(h3::no_error));
}

TEST_CASE("load: with a rate too, HTTP/3 answers as many at once as there are streams") {
  load::part what = a_part();
  what.connections = 2;
  what.at_once = 20;
  http3_behaviour how;
  how.answer = [](std::uint64_t) {
    http3_reply out;
    out.takes = 10_ms;
    return out;
  };
  http3_served seen;
  const load::tally told = run(what, how, seen, 1000);
  CHECK_EQ(told.right, told.asked);
  CHECK(near(static_cast<double>(told.asked), 2'000, 180));
  CHECK(near(ms(told.latency.within(500)), 10, 0.2));
  CHECK(near(ms(told.latency.within(990)), 10, 0.2));
  CHECK(seen.most_open > 5);
}

TEST_CASE("load: a server of HTTP/3 that takes fewer streams than --at-once does them in turn") {
  load::part what = a_part();
  what.at_once = 6;
  http3_behaviour how;
  how.streams = 2;
  http3_served seen;
  const load::tally told = run(what, how, seen);
  CHECK_EQ(told.right, told.asked);
  CHECK_EQ(seen.most_open, 2u);
  CHECK_EQ(told.least_at_once, 2u);
  // 2 in each 1.2 ms: the next stream is granted when the server has heard that the last answer
  // came, and not 25 ms later.
  CHECK(told.done_in_time > 3'000);
}

TEST_CASE("load: streams of HTTP/3 that the server resets are counted apart, and all goes on") {
  load::part what = a_part();
  what.at_once = 4;
  http3_behaviour how;
  how.answer = [](std::uint64_t number) {
    http3_reply out;
    out.reset = number % 10 == 3;
    return out;
  };
  http3_served seen;
  const load::tally told = run(what, how, seen);
  CHECK_EQ(seen.connections, 1u);
  CHECK_EQ(told.lost, 0u);
  CHECK_EQ(told.right + told.cut_off, told.asked);
  CHECK(has(words_of(told), "\nThe server's reason, the last time: H3_INTERNAL_ERROR.\n"));
  CHECK(near(static_cast<double>(told.cut_off) / static_cast<double>(told.asked), 0.1, 0.01));
}

TEST_CASE("load: a server that ends its connections as HTTP/3 has it costs no request") {
  load::part what = a_part();
  what.at_once = 4;
  what.settles = {};
  http3_behaviour how;
  how.goes_after = 50;
  http3_served seen;
  const load::tally told = run(what, how, seen);
  CHECK(seen.connections > 100);
  CHECK_EQ(told.failed_connects, 0u);
  CHECK_EQ(told.right, told.asked);
  CHECK_EQ(told.went_wrong() + told.broken_off, 0u);
}

TEST_CASE("load: a server that ends a connection of HTTP/3 with an error is told by its name") {
  load::part what = a_part();
  what.at_once = 4;
  http3_behaviour how;
  how.goes_after = 50;
  how.goes_with = http3::code(h3::excessive_load);
  http3_served seen;
  const load::tally told = run(what, how, seen);
  CHECK(seen.connections > 100);
  CHECK_EQ(told.right, told.asked);
  CHECK(told.thrown_back > 100);
  CHECK_EQ(told.went_wrong(), told.thrown_back_requests);
  CHECK(has(words_of(told), " connections were ended by the server with an error: "
                            "H3_EXCESSIVE_LOAD.\n"));
}

TEST_CASE("load: a server that ends a connection of HTTP/3 without a word has dropped requests") {
  load::part what = a_part();
  what.at_once = 4;
  http3_behaviour how;
  how.drops_at = 50;
  http3_served seen;
  const load::tally told = run(what, how, seen);
  CHECK(seen.connections > 100);
  CHECK_EQ(told.right, told.asked);
  CHECK(told.dropped > 100);
  CHECK_EQ(told.broken_off, 0u);

  how.drops_at = 1;
  http3_served none;
  const load::tally nothing = run(what, how, none);
  CHECK_EQ(nothing.right, 0u);
  CHECK(nothing.lost > 0);
  CHECK_EQ(ends_of(nothing), nothing.asked);
}

TEST_CASE("load: datagrams that get lost cost time and no request") {
  load::part what = a_part();
  what.at_once = 4;
  http3_behaviour how;
  how.loses_each = 19; // it sends 5 in a millisecond, so each kind of them has its turn
  http3_served seen;
  const load::tally told = run(what, how, seen);
  CHECK_EQ(seen.connections, 1u);
  CHECK(told.asked > 1000);
  CHECK_EQ(told.right, told.asked);
  CHECK(near(ms(told.latency.within(500)), 1, 0.1));
  CHECK(ms(told.latency.within(990)) > 2); // those that came by a second try
}

TEST_CASE("load: a request that got lost goes out again as soon as QUIC allows it") {
  // Two datagrams with two requests each. When the first is lost, the server's word that it has the
  // second says so, and 1 ms after its sending (RFC 9002 6.1.2) it goes out again. When the second
  // is lost, nothing says so for 25 ms. No answer comes meanwhile, which would wake this side.
  load::part what = a_part();
  what.at_once = 4;
  what.page.headers.push_back({.name = "filler", .value = std::string(700, '~')});
  http3_behaviour how;
  how.misses_each = 29; // now a first one, now a second
  how.answer = [](std::uint64_t) {
    http3_reply out;
    out.takes = 20_ms;
    return out;
  };
  http3_served seen;
  const load::tally missed = run(what, how, seen);
  CHECK_EQ(missed.right, missed.asked);
  CHECK(near(ms(missed.latency.within(500)), 20, 0.2));
  // The slowest are those that wait for the 25 ms, and these come before them.
  CHECK(near(ms(missed.latency.within(970)), 21, 0.2));
}

TEST_CASE("load: what else may be in an answer of HTTP/3 changes nothing") {
  const std::string early = h3_frame(http3::frame_type::headers, h3_section({{":status", "103"}}));
  const std::string unknown = h3_frame(0x21, "whatever");
  const std::string late = h3_frame(http3::frame_type::headers, h3_section({{"sum", "1"}}));
  http3_behaviour how;
  how.answer = [&](std::uint64_t number) {
    http3_reply out;
    const std::array<std::string, 4> all{
        early + h3_answer("200", "hello"), unknown + h3_answer("200", "hello") + unknown,
        h3_answer("200", "hello") + late,
        h3_answer("200", "he") + h3_frame(http3::frame_type::data, "llo")};
    out.raw = all[number % all.size()];
    return out;
  };
  // Streams of a kind that nobody knows, and the two of QPACK.
  how.control = settings + unknown;
  how.others = {std::string("\x21"
                            "abc"),
                "\x02", "\x03"};
  http3_served seen;
  const load::tally told = run(a_part(), how, seen);
  CHECK_EQ(seen.connections, 1u);
  CHECK(told.asked > 1000);
  CHECK_EQ(told.right, told.asked);
}

TEST_CASE("load: a server that breaks the rules of HTTP/3 loses its connection, and is no answer") {
  const std::string data = h3_frame(http3::frame_type::data, "hello");
  const std::string head = h3_frame(http3::frame_type::headers, h3_section({{":status", "200"}}));
  const auto fields = [](const load::testing::h3_fields& all) {
    return h3_frame(http3::frame_type::headers, h3_section(all));
  };
  struct wrong {
    std::string raw;
    h3 told; // no_error: the stream alone is given up
  };
  const std::vector<wrong> bad{
      {data, h3::frame_unexpected},            // content before a head
      {settings + head, h3::frame_unexpected}, // of the control stream
      {head + data + fields({{"a", "b"}}) + data, h3::frame_unexpected},
      {head + h3_frame(http3::frame_type::push_promise, "\x01"), h3::id_error},
      {h3_frame(http3::frame_type::headers, std::string("\xff\xff", 2)),
       h3::qpack_decompression_failed},
      {head + data.substr(0, 4), h3::frame_error}, // cut off in a frame
      {fields({{"a", "b"}}), h3::no_error},        // no status
      {fields({{":status", "200"}, {":status", "200"}}) + data, h3::no_error},
      // "A: b", by hand: the encoder makes every name lower case (RFC 9204 4.5.6).
      {h3_frame(http3::frame_type::headers, std::string("\0\0\xd9\x21\x41\x01\x62", 7)) + data,
       h3::no_error},
      {fields({{":status", "200"}, {"content-length", "4"}}) + data, h3::no_error},
      {fields({{":status", "200"}, {"long", std::string(17'000, 'x')}}) + data, h3::no_error},
      {"", h3::no_error},
  };
  for (const auto& [raw, code] : bad) {
    http3_behaviour how;
    how.answer = [&](std::uint64_t) {
      http3_reply out;
      out.raw = raw;
      out.empty = raw.empty();
      return out;
    };
    load::part what = a_part();
    what.settles = {};
    what.measured = 300_ms;
    http3_served seen;
    const load::tally told = run(what, how, seen);
    CHECK_EQ(told.right, 0u);
    CHECK(told.asked > 0);
    CHECK_EQ(ends_of(told), told.asked);
    CHECK_EQ(seen.last_code, http3::code(code));
    if (code == h3::no_error) {
      CHECK_EQ(seen.connections, 1u);
      CHECK_EQ(raw.empty() ? told.cut_off : told.malformed, told.asked);
    } else {
      CHECK_EQ(told.malformed, told.asked);
      CHECK(seen.connections < 30); // the pauses grow
    }
  }
}

TEST_CASE("load: a control stream of HTTP/3 that begins wrongly, or ends, ends the connection") {
  const auto code_after = [](std::string control, std::vector<std::string> others = {}) {
    http3_behaviour how;
    how.control = std::move(control);
    how.others = std::move(others);
    load::part what = a_part();
    what.settles = {};
    what.measured = 300_ms;
    http3_served seen;
    const load::tally told = run(what, how, seen);
    CHECK_EQ(ends_of(told), told.asked);
    CHECK(seen.goodbyes > 0);
    return seen.last_code;
  };
  CHECK_EQ(code_after(h3_frame(http3::frame_type::goaway, "\x04")),
           http3::code(h3::missing_settings));
  CHECK_EQ(code_after(settings + settings), http3::code(h3::frame_unexpected));
  CHECK_EQ(code_after(settings, {std::string(1, '\0') + settings}),
           http3::code(h3::stream_creation_error));
  // A push, which nobody asked for.
  CHECK_EQ(code_after(settings, {std::string("\x01\x00", 2)}), http3::code(h3::id_error));

  const std::string control = std::string(1, '\0') + settings;
  load::http3_server_streams theirs;
  CHECK(theirs.feed(3, std::as_bytes(std::span(control))) == h3::no_error);
  CHECK(theirs.feed(7, std::as_bytes(std::span("\x21", 1))) == h3::no_error);
  CHECK(theirs.ended(7) == h3::no_error);
  CHECK(theirs.ended(3) == h3::closed_critical_stream);
}

TEST_CASE("load: a head of HTTP/3 that comes in several datagrams is read as one") {
  http3_behaviour how;
  how.answer = [](std::uint64_t) {
    http3_reply out;
    out.raw = h3_frame(http3::frame_type::headers,
                       h3_section({{":status", "200"}, {"long", std::string(5'000, 'x')}})) +
              h3_frame(http3::frame_type::data, "hello");
    return out;
  };
  http3_served seen;
  const load::tally told = run(a_part(), how, seen);
  CHECK(told.asked > 100);
  CHECK_EQ(told.right, told.asked);
}

TEST_CASE("load: a connection of HTTP/3 goes on after more content than its first window has") {
  const load::right_answer page{.status = 200, .content = std::string(300'000, 'z')};
  load::part what = a_part();
  what.right = &page;
  what.at_once = 3;
  http3_behaviour how;
  how.answer = [&](std::uint64_t) {
    http3_reply out;
    out.content = page.content;
    return out;
  };
  http3_served seen;
  what.settles = {};
  what.measured = 200_ms;
  const load::tally told = run(what, how, seen);
  CHECK_EQ(seen.connections, 1u);
  CHECK(told.right > 10); // 3 MB: the window for the whole connection is under 1 MB
  CHECK_EQ(told.right, told.asked);
}

TEST_CASE("load: a server without room for a connection is told by its own word, and none waits") {
  load::part what = a_part();
  what.connections = 9; // of which the server has places for 6
  http3_behaviour how;
  how.answer = [](std::uint64_t) {
    http3_reply out;
    out.takes = 10_ms;
    return out;
  };
  http3_served seen;
  const load::tally told = run(what, how, seen);
  CHECK_EQ(seen.connections, 6u);
  CHECK_EQ(told.done_in_time, 6u * 200);
  CHECK_EQ(ends_of(told), told.asked);
  CHECK(told.failed_connects >= 3);
  CHECK(told.failed_connects < 100); // the pauses grow
  CHECK_EQ(told.not_taken_since, "CONNECTION_REFUSED");
  CHECK(has(words_of(told), " times the server did not take a connection. Why, the last time: "
                            "CONNECTION_REFUSED.\n"));
  CHECK_EQ(told.not_open, 3u);
  CHECK(has(words_of(told), "\n3 connections were not open when the load began: "));
}

TEST_CASE("load: the load begins when a server that refuses for a while has taken all") {
  // For the second time none has opened for longer than the run waits for the next one.
  for (const auto& [refuses, not_open] : {std::pair(2'000_ms, 0u), std::pair(20'000_ms, 6u)}) {
    load::part what = a_part();
    what.connections = 6;
    http3_behaviour how;
    how.refuses_for = refuses;
    http3_served seen;
    const load::tally told = run(what, how, seen);
    CHECK(told.failed_connects > 6);
    CHECK_EQ(told.not_open, not_open);
    CHECK_EQ(told.lost == 0, not_open == 0);
    CHECK_EQ(told.connected_in_time, 0u);
    CHECK_EQ(seen.connections, 6u - not_open);
    CHECK_EQ(has(words_of(told), "not open when the load began"), not_open != 0);
  }
}

TEST_CASE("load: a connection of HTTP/3 with nothing to do stays, by a sign now and then") {
  load::part what = a_part();
  what.measured = 60_s;
  http3_behaviour how;
  how.idle = 5_s;
  http3_served seen;
  const load::tally told = run(what, how, seen, 0.05); // one in 20 s
  CHECK_EQ(told.right, told.asked);
  CHECK(told.asked >= 1);
  CHECK_EQ(seen.connections, 1u);
}

namespace {

using looked = std::expected<load::found, std::string>;

task<looked> look_and_stop(network& net, const load::options& what, load::belief& whom,
                           load::testing::http3_server<>& server, exec::open_scope& scope) {
  scope.start(server.serve(scope));
  auto told = co_await load::look(net, what, whom);
  scope.cancel();
  co_return told;
}
task<looked> look_with_server(network& net, const load::options& what, load::belief& whom,
                              const http3_behaviour& how, http3_served& seen) {
  load::testing::http3_server<> server(net, what.to.port, how, seen);
  co_return co_await exec::with_scope(
      [&](exec::open_scope& scope) { return look_and_stop(net, what, whom, server, scope); });
}
looked look(std::vector<const char*> typed, http3_behaviour how, http3_served& seen,
            std::span<const std::string_view> speaks = speaks_h3) {
  network net;
  const tls::testing::test_credentials papers;
  const auto who = papers.who(speaks);
  how.who = &who;
  load::belief whom;
  whom.exactly = tls::exact_certificate(who.chain.front());
  const auto what = load::read_options(typed);
  REQUIRE(what);
  return net::run(net, [&](network& on) { return look_with_server(on, *what, whom, how, seen); });
}

} // namespace

TEST_CASE("load: the first look by HTTP/3 sends the page's address and headers") {
  http3_served seen;
  const looked told =
      look({"https://localhost:8443/a?b", "--http3", "--header", "X-Me: 1"}, {}, seen);
  REQUIRE(told);
  CHECK_EQ(told->right.status, 200);
  CHECK_EQ(told->right.content, "hello");
  CHECK_EQ(seen.requests, 2u);
  CHECK_EQ(seen.scheme, "https");
  CHECK_EQ(seen.authority, "localhost:8443");
  CHECK_EQ(seen.path, "/a?b");
  CHECK_EQ(seen.fields, "x-me: 1\n");
}

TEST_CASE("load: silence by QUIC is told with the datagrams that had no answer, sent again too") {
  http3_behaviour how;
  how.loses_each = 1; // it hears all, and nothing that it says arrives
  http3_served seen;
  const looked told = look({"https://localhost:8443/", "--http3"}, how, seen);
  REQUIRE(!told);
  // At once, after a second and after two more, two of them each time but the first (RFC 9002 6.2).
  CHECK(has(told.error(), "localhost:8443: nobody answers there: "));
  CHECK(has(told.error(), " datagrams got no answer in 5 seconds. Perhaps it does not speak HTTP/3 "
                          "here. Without --http3 "));
  CHECK(!has(told.error(), "there: 0 "));
  CHECK(!has(told.error(), "there: 1 "));
  CHECK_EQ(load::detail::how_silent({.sent = 1, .came = 0}),
           "nobody answers there: 1 datagram got no answer in 5 seconds");
  CHECK_EQ(load::detail::how_silent({.sent = 3, .came = 2}),
           "the handshake did not end in 5 seconds: 3 datagrams went there, and 2 came back");
}

TEST_CASE("load: more at once than a server of HTTP/3 takes is refused with its number") {
  http3_served seen;
  http3_behaviour how;
  how.streams = 7;
  const looked told = look({"https://localhost:8443/", "--http3", "--at-once=8"}, how, seen);
  REQUIRE(!told);
  CHECK_EQ(told.error(), "localhost:8443 takes 7 requests at once on a connection, not 8: give "
                         "more --connections, and --at-once 7");
  CHECK(look({"https://localhost:8443/", "--http3", "--at-once=7"}, how, seen).has_value());
}

TEST_CASE("load: a server by QUIC that does not speak HTTP/3 is told, with the way out") {
  constexpr std::array<std::string_view, 1> other{"hq-interop"};
  http3_served seen;
  const looked told = look({"https://localhost:8443/", "--http3"}, {}, seen, other);
  REQUIRE(!told);
  CHECK(has(told.error(), "Perhaps it does not speak HTTP/3 here. Without --http3 the requests go "
                          "by HTTP/1.1"));
  CHECK_EQ(seen.requests, 0u);
}
