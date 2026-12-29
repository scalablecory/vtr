// HTTP/3: what a server, somebody else and this program itself can do wrong, and whom the report
// names for it. Whole runs on virtual time.
#include "http3_runs.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::literals;
using namespace load::testing;
using h3 = http3::error_code;

namespace {

load::part four_at_once() {
  load::part what = http3_part();
  what.at_once = 4;
  return what;
}

// A network whose every socket says that it had no room for seven datagrams.
struct leaky : network {
  struct socket_type : network::socket_type {
    [[nodiscard]] static std::uint64_t datagrams_lost() noexcept { return 7; }
  };
  socket_type bind(const io::ipv6_endpoint& at) { return {network::bind(at)}; }
};

} // namespace

TEST_CASE("load: somebody else's datagram in between costs a connection of HTTP/3 nothing") {
  for (const double rate : {0.0, 100.0}) {
    http3_behaviour how;
    how.stranger_after = 1_s;
    http3_served seen;
    const load::tally told = run_http3(http3_part(), how, seen, {.rate = rate});
    CHECK_EQ(seen.connections, 1u);
    CHECK(told.asked > 100);
    CHECK_EQ(told.right, told.asked);
  }
}

TEST_CASE("load: requests that a server never gives a stream to are waited for, and named") {
  http3_behaviour how;
  how.keeps_streams = true;
  load::part what = http3_part();
  what.settles = {};
  what.connections = 2;
  http3_served seen;
  const load::tally told = run_http3(what, how, seen);
  // Each connection has had its 100 streams, and the next request waits from then on.
  CHECK_EQ(told.right, 200u);
  CHECK_EQ(told.asked, 202u);
  CHECK_EQ(told.unanswered, 2u);
  CHECK_EQ(told.never_sent, 2u);
  CHECK(told.latency.within(995).at_least);
  CHECK(ms(told.latency.within(995)) > 3'800);
  CHECK(has(words_of(told), "\n2 requests (0.99 %) of these never got a stream: the server took no "
                            "more at once on their connection.\n"));

  // Requests that are only slow have no answer either, but they have their streams.
  how.answer = [](std::uint64_t) {
    http3_reply out;
    out.takes = 60_s;
    return out;
  };
  http3_served slow;
  const load::tally waits = run_http3(what, how, slow);
  CHECK_EQ(waits.unanswered, 2u);
  CHECK_EQ(waits.never_sent, 0u);
}

TEST_CASE("load: the wait for a stream of HTTP/3 is in a request's time, and is the server's") {
  http3_behaviour how;
  how.keeps_streams = true;
  how.lets_go = 20_ms; // the answer is there after 1 ms
  how.streams = 1;
  http3_served seen;
  const load::tally told = run_http3(http3_part(), how, seen);
  CHECK_EQ(told.right, told.asked);
  CHECK(near(ms(told.latency.within(500)), 20.2, 0.5));

  http3_served paced;
  const load::tally due = run_http3(http3_part(), how, paced, {.rate = 30});
  CHECK_EQ(due.right, due.asked);
  CHECK(ms(due.latency.within(990)) > 10);
  CHECK(ms(due.lateness.within(990)) < 0.1);
}

TEST_CASE("load: too few places for streams in this program are not said to be the server's") {
  load::part what = http3_part();
  what.at_once = 8;
  http3_behaviour how;
  how.answer = [](std::uint64_t) {
    http3_reply out;
    out.takes = 10_ms;
    return out;
  };
  http3_served seen;
  const load::tally told = run_http3(what, how, seen, {.held = 1});
  CHECK(seen.most_open < 4);
  CHECK(ms(told.lateness.within(500)) > 5);
  CHECK_EQ(told.never_sent, 0u);
}

TEST_CASE("load: an answer that breaks a rule of HTTP/3 counts as wrong, and the rule is named") {
  http3_behaviour how;
  how.answer = [](std::uint64_t number) {
    http3_reply out;
    if (number % 50 == 49)
      out.raw = h3_frame(http3::frame_type::data, "hello"); // without a head
    return out;
  };
  load::part what = four_at_once();
  what.settles = {};
  http3_served seen;
  const load::tally told = run_http3(what, how, seen);
  CHECK_EQ(told.right + told.malformed, told.asked);
  CHECK_EQ(told.malformed, seen.requests / 50);
  CHECK_EQ(told.broke_rules, told.malformed);
  CHECK(told.thrown_back > 0); // those beside it
  CHECK_EQ(told.dropped + told.broken_off + told.lost, 0u);
  const std::string words = words_of(told);
  CHECK(has(words, " connections were ended by this program, since the server broke a rule: "
                   "H3_FRAME_UNEXPECTED.\n"));
  CHECK(has(words,
            " got an answer that breaks the rules of the protocol, or has a head over 16 KB, "
            "and do not count as done.\n"));
  CHECK(!has(words, "without a word"));
}

TEST_CASE("load: a number that no rule of HTTP/3 names is no error of the server's") {
  http3_behaviour how;
  how.goes_after = 50;
  how.goes_with = 0x1f * 1000 + 0x21; // RFC 9114 8.1
  http3_served seen;
  const load::tally told = run_http3(four_at_once(), how, seen);
  CHECK(seen.connections > 100);
  CHECK_EQ(told.right, told.asked);
  CHECK_EQ(told.broken_off + told.thrown_back, 0u);
  CHECK(told.dropped > 100);
}

TEST_CASE("load: a request that a server of HTTP/3 rejects goes out again, in the same time") {
  http3_behaviour how;
  how.answer = [](std::uint64_t number) {
    http3_reply out;
    if (number % 2 == 0) {
      out.takes = 10_ms;
      out.reset = true;
      out.reset_code = http3::code(h3::request_rejected);
    }
    return out;
  };
  http3_served seen;
  const load::tally told = run_http3(http3_part(), how, seen);
  CHECK_EQ(seen.connections, 1u);
  CHECK_EQ(told.right, told.asked);
  CHECK(near(static_cast<double>(told.refused), static_cast<double>(told.asked), 2));
  CHECK(near(ms(told.latency.within(500)), 11, 0.2));
  CHECK_EQ(told.went_wrong(), told.refused);
  CHECK(has(words_of(told), " were refused by the server before it had begun with them."));
}

TEST_CASE("load: a request that an old connection gives back goes out on the new one at once") {
  // The last request of each connection has no answer: the connection ends when the next one is
  // there and at rest.
  http3_behaviour how;
  how.goes_after = 50;
  how.answer = [](std::uint64_t number) {
    http3_reply out;
    if (number % 50 == 49) {
      out.takes = 100_ms;
      out.reset = true;
    }
    return out;
  };
  http3_served seen;
  const load::tally told = run_http3(http3_part(), how, seen);
  CHECK(seen.connections > 10);
  CHECK_EQ(told.dropped, 14u); // 150 ms for each connection
  CHECK_EQ(told.right, told.asked);
  CHECK(near(ms(told.latency.most()), 101, 2));
}

TEST_CASE("load: a request of HTTP/3 whose answer had begun is lost with its connection") {
  // One answer of each connection stays without its end until the connection is over.
  http3_behaviour how;
  how.goes_after = 50;
  how.goes_with = http3::code(h3::excessive_load);
  how.answer = [](std::uint64_t number) {
    http3_reply out;
    out.stays_open = number % 50 == 20;
    return out;
  };
  http3_served seen;
  const load::tally told = run_http3(four_at_once(), how, seen);
  CHECK(told.lost > 50);
  CHECK(told.thrown_back > 50);
  CHECK_EQ(told.right + told.lost + told.unanswered, told.asked);
  CHECK(told.unanswered <= 1); // on the last connection, which goes on
}

TEST_CASE("load: a server that was started again is told by its stateless reset") {
  http3_behaviour how;
  how.forgets_after = 1_s;
  load::part what = http3_part();
  what.settles = {};
  http3_served seen;
  const load::tally told = run_http3(what, how, seen);
  CHECK_EQ(seen.connections, 2u);
  CHECK_EQ(told.broken_off, 1u);
  CHECK_EQ(told.broken_off_with,
           "a stateless reset: the server does not know the connection any more");
  CHECK_EQ(told.right, told.asked);
}

TEST_CASE("load: a GOAWAY of HTTP/3 that takes streams back that an earlier one let go is wrong") {
  const auto goaway = [](char first) {
    return h3_frame(http3::frame_type::goaway, std::string(1, first));
  };
  const auto told = [&](const std::string& says) {
    const std::string all = std::string(1, '\0') + h3_settings + says;
    load::http3_server_streams theirs;
    const h3 wrong = theirs.feed(3, std::as_bytes(std::span(all)));
    return std::pair(wrong, theirs.goaway().value_or(999));
  };
  CHECK(told(goaway('\x08') + goaway('\x04')) == std::pair(h3::no_error, std::uint64_t{4}));
  CHECK(told(goaway('\x08') + goaway('\x08')) == std::pair(h3::no_error, std::uint64_t{8}));
  CHECK(told(goaway('\x08') + goaway('\x0c')) == std::pair(h3::id_error, std::uint64_t{8}));
}

TEST_CASE("load: QPACK's encoder of a server can only say that it has no table") {
  const auto after = [](const std::string& says) {
    const std::string all = "\x02" + says;
    load::http3_server_streams theirs;
    return theirs.feed(7, std::as_bytes(std::span(all)));
  };
  CHECK(after("\x20\x20") == h3::no_error);
  CHECK(after("\x3f\xe1\x1f") == h3::qpack_encoder_stream_error); // a table of 4096 bytes
  CHECK(after("\x20\x41") == h3::qpack_encoder_stream_error);
}

TEST_CASE("load: a 304 of HTTP/3 may name the length of what it leaves out") {
  const load::right_answer same{.status = 304, .content = ""};
  load::part what = http3_part();
  what.right = &same;
  http3_behaviour how;
  how.answer = [](std::uint64_t) {
    http3_reply out;
    out.raw = h3_frame(http3::frame_type::headers,
                       h3_section({{":status", "304"}, {"content-length", "5"}}));
    return out;
  };
  http3_served seen;
  const load::tally told = run_http3(what, how, seen);
  CHECK(told.asked > 1000);
  CHECK_EQ(told.right, told.asked);
}

TEST_CASE("load: datagrams that this program had no room for are told as its own loss") {
  load::part what = http3_part();
  what.connections = 2;
  http3_served seen;
  const load::tally told = run_http3<leaky>(what, {}, seen);
  CHECK_EQ(told.datagrams_lost, 14u);
  CHECK_EQ(told.right, told.asked);
  CHECK(has(words_of(told), "\n14 datagrams of the server got lost in this program, which did not "
                            "read them in time. "));
}
