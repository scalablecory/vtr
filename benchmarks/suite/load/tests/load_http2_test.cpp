// HTTP/2: the wire against frames written by hand, and whole runs on virtual time against a server
// whose every stream has a known delay.
#include "../http2.hpp"
#include "../options.hpp"
#include "../probe.hpp"
#include "../report.hpp"
#include "../secure.hpp"
#include "../worker.hpp"
#include "stub_http2.hpp"
#include "stub_server.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/net/run.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/tls/testing/test_credentials.hpp>

using namespace vtr;
using namespace vtr::literals;
using load::testing::http2_behaviour;
using load::testing::http2_served;
using load::testing::stream_answer;
using network = net::testing::made_up_network;

namespace {

bool has(std::string_view text, std::string_view part) {
  return text.find(part) != std::string_view::npos;
}

const load::right_answer hello{.status = 200, .content = "hello"};
constexpr std::uint16_t port = 8080;

// A frame as RFC 9113 4.1 has it.
std::string frame(std::uint8_t type, std::uint8_t flags, std::uint8_t stream,
                  const std::string& payload) {
  std::string out{'\0', static_cast<char>(payload.size() >> 8), static_cast<char>(payload.size())};
  out += {static_cast<char>(type), static_cast<char>(flags), '\0', '\0', '\0'};
  return out + static_cast<char>(stream) + payload;
}
constexpr std::uint8_t data = 0, headers = 1, priority = 2, reset = 3, settings = 4, ping = 6,
                       goaway = 7, continuation = 9;
constexpr std::uint8_t end_stream = 1, end_headers = 4, padded = 8;
const std::string status_200 = "\x88", status_404 = "\x8d"; // RFC 7541, appendix A

// A wire and what a worker keeps for it.
struct talk {
  load::target page{.host = "a", .authority = "a:1", .path = "/p", .headers = {}};
  std::vector<load::http2::mark> sent;
  std::vector<std::string> told; // "2 right", for the stream's place among those sent; "2 cut off"
  load::right_answer right = hello;
  std::string kept;
  load::http2::common common;
  load::http2 wire;

  explicit talk(std::size_t at_once = 4, std::vector<load::header> more = {})
      : page{.host = "a", .authority = "a:1", .path = "/p", .headers = std::move(more)},
        common(page, right, at_once, &kept), wire(common) {
    wire.begin();
  }

  // For the wire.
  std::size_t count() const noexcept { return sent.size(); }
  load::http2::mark& mark_of(std::size_t i) noexcept { return sent[i]; }
  void ended(std::size_t i, load::verdict what, std::uint16_t status) {
    constexpr const char* names[] = {"right", "wrong status", "wrong content", "changed"};
    told.push_back(std::to_string(sent[i].stream) + " " + names[static_cast<std::size_t>(what)] +
                   " " + std::to_string(status));
    sent.erase(sent.begin() + static_cast<std::ptrdiff_t>(i));
  }
  void cut_off(std::size_t i, std::string_view code) {
    ended_so(i, code.empty() ? "cut off" : "cut off by " + std::string(code));
  }
  void malformed(std::size_t i) { ended_so(i, "malformed"); }
  void refused(std::size_t i) { ended_so(i, "refused"); }
  void ended_so(std::size_t i, const std::string& how) {
    told.push_back(std::to_string(sent[i].stream) + " " + how);
    sent.erase(sent.begin() + static_cast<std::ptrdiff_t>(i));
  }

  // What goes out with so many new requests.
  std::string says(std::size_t requests) {
    std::vector<load::http2::mark> fresh(requests);
    const load::outgoing next =
        wire.fill(requests, [&](std::size_t i) -> load::http2::mark& { return fresh[i]; });
    sent.insert(sent.end(), fresh.begin(),
                fresh.begin() + static_cast<std::ptrdiff_t>(next.requests));
    return {reinterpret_cast<const char*>(next.bytes.data()), next.bytes.size()};
  }
  // The server says this, and what goes before it, at once; how much of it is used up.
  std::size_t hears(const std::string& text, bool full = false) {
    // Of exactly this size, so that a read past its end is seen.
    std::vector<std::byte> bytes(text.size());
    std::transform(text.begin(), text.end(), bytes.begin(),
                   [](char c) { return static_cast<std::byte>(c); });
    return wire.feed(bytes, full, *this);
  }
  void greeted() {
    (void)says(0);
    (void)hears(frame(settings, 0, 0, ""));
  }
};

using words = std::vector<std::string>;

} // namespace

TEST_CASE("load: the first write of HTTP/2 is the preface, the settings and the requests") {
  talk one(4, {{"X-Token", "abcdefghijklmnopqrstuvwxyz"}});
  const std::string first = one.says(2);
  CHECK(first.starts_with("PRI * HTTP/2.0\r\n\r\nSM\r\n\r\n"));
  REQUIRE(one.sent.size() == 2);
  CHECK_EQ(one.sent[0].stream, 1u);
  CHECK_EQ(one.sent[1].stream, 3u);
  // No push, and the windows as large as they can be: ENABLE_PUSH 0, INITIAL_WINDOW_SIZE 2^31-1.
  CHECK(has(first, std::string("\0\2\0\0\0\0", 6)));
  CHECK(has(first, std::string("\0\4\x7f\xff\xff\xff", 6)));
  // The page's own header is spelled out once. Behind it, its place in the table: 62.
  const std::string later = one.says(1);
  CHECK(later.size() <= 9 + 1 + 1 + 5 + 4 + 1); // method, scheme, authority, path, the header
  CHECK(later.ends_with("\xbe"));
}

TEST_CASE("load: an answer of HTTP/2 is judged by its own stream, in whatever order they come") {
  talk one;
  one.greeted();
  (void)one.says(4);
  // Stream 5 first, then 1 in two pieces with 3 between them, then 7.
  CHECK_EQ(one.hears(frame(headers, end_headers, 5, status_200) +
                     frame(data, end_stream, 5, "hello") +
                     frame(headers, end_headers, 1, status_200) + frame(data, 0, 1, "hel") +
                     frame(headers, end_headers | end_stream, 3, status_404) +
                     frame(data, end_stream, 1, "lo") + frame(headers, end_headers, 7, status_200) +
                     frame(data, end_stream, 7, "HELLO")),
           9 * 8 + 4 + 5 + 3 + 2 + 5u);
  CHECK(one.told == words{"5 right 200", "3 wrong status 404", "1 right 200", "7 changed 200"});
  CHECK(!one.wire.over());
}

TEST_CASE("load: what else may be in an answer of HTTP/2 changes nothing") {
  talk one;
  one.greeted();
  (void)one.says(3);
  // 103 Early Hints before it (":status" by its name's place 8, and the text), padding, a head in
  // two frames, an empty frame, and a field behind the content.
  const std::string early = std::string("\x08\x03", 2) + "103";
  const std::string behind = std::string("\0\1", 2) + "a" + "\1" + "b";
  (void)one.hears(frame(headers, end_headers, 1, early));
  CHECK(one.wire.fate_of(0, one.sent[0], false, true) == load::fate::dropped); // no answer yet
  (void)one.hears(frame(headers, 0, 1, status_200) +
                  frame(continuation, end_headers, 1, std::string("\0\1", 2) + "x" + "\1" + "y") +
                  frame(data, padded, 1, std::string("\2hel\0\0", 6)) + frame(data, 0, 1, "") +
                  frame(data, 0, 1, "lo") + frame(headers, end_headers | end_stream, 1, behind));
  CHECK(one.told == words{"1 right 200"});
  CHECK_EQ(one.kept, "hello");
  // One of another length, and one without any content.
  (void)one.hears(frame(headers, end_headers, 3, status_200) + frame(data, end_stream, 3, "hell") +
                  frame(headers, end_headers | end_stream, 5, status_200));
  CHECK(one.told == words{"1 right 200", "3 wrong content 200", "5 wrong content 200"});
}

TEST_CASE("load: an answer of HTTP/2 is the same however small the room for it is") {
  const std::string content(1000, 'y');
  const std::string all = frame(headers, end_headers, 1, status_200) + frame(data, 0, 1, content) +
                          frame(data, end_stream, 1, content);
  for (const std::size_t room : {64, 100, 333, 1024}) {
    talk one;
    one.right.content = content + content;
    one.greeted();
    (void)one.says(1);
    std::string left;
    for (std::size_t at = 0; at < all.size();) {
      const std::size_t more = std::min(room - left.size(), all.size() - at);
      left += all.substr(at, more);
      at += more;
      const std::size_t used = one.hears(left, left.size() == room);
      REQUIRE(used != 0 || left.size() < room);
      left.erase(0, used);
    }
    CHECK(one.told == words{"1 right 200"});
    CHECK_EQ(one.kept.size(), 2000u);
  }
}

TEST_CASE("load: a stream of HTTP/2 that the server ends is cut off, and the others go on") {
  talk one;
  one.greeted();
  (void)one.says(3);
  (void)one.hears(frame(reset, 0, 1, std::string("\0\0\0\2", 4)));
  // No head can have a field with a capital letter: this side ends the stream then (8.1.1).
  (void)one.hears(frame(headers, end_headers | end_stream, 3,
                        status_200 + std::string("\0\1", 2) + "A" + "\1" + "b"));
  CHECK(one.told == words{"1 cut off by INTERNAL_ERROR", "3 malformed"});
  CHECK(!one.wire.over());
  (void)one.hears(frame(headers, end_headers, 5, status_200) + frame(data, end_stream, 5, "hello"));
  CHECK_EQ(one.told.back(), "5 right 200");
}

TEST_CASE("load: a request that a server of HTTP/2 refuses alone, before it begins, is told so") {
  const std::string refused_stream("\0\0\0\7", 4);
  talk one;
  one.greeted();
  (void)one.says(3);
  (void)one.hears(frame(reset, 0, 1, refused_stream));
  // After its head has come the server has begun with it, whatever it says.
  (void)one.hears(frame(headers, end_headers, 3, status_200) + frame(reset, 0, 3, refused_stream));
  CHECK(one.told == words{"1 refused", "3 cut off by REFUSED_STREAM"});
  CHECK(!one.wire.over());
}

TEST_CASE("load: the answer by which a server of HTTP/2 breaks a rule of the connection is known") {
  const std::string five = frame(headers, end_headers, 5, status_200);
  const std::string answer = five + frame(data, end_stream, 5, "hello");
  // A head that cannot be read (RFC 7541 6.1: there is no place 0), as the last of what came, in
  // the middle of it, and one whose frame is larger than this side takes.
  const std::string bad = frame(headers, end_headers | end_stream, 3, "\x80");
  std::string large = frame(headers, end_headers, 3, "");
  large[1] = '\x40';
  large[2] = '\1';
  struct wrong {
    std::string says;
    words told;
    std::string_view rule;
  };
  const std::vector<wrong> all{
      {bad, {"3 malformed"}, "COMPRESSION_ERROR"},
      {answer + bad + five, {"5 right 200", "3 malformed"}, "COMPRESSION_ERROR"},
      {five + large, {"3 malformed"}, "FRAME_SIZE_ERROR"},
      {large, {"3 malformed"}, "FRAME_SIZE_ERROR"},
      // Of no request: a WINDOW_UPDATE by nothing.
      {frame(8, 0, 0, std::string(4, '\0')), {}, "PROTOCOL_ERROR"},
  };
  for (const auto& [says, told, rule] : all) {
    talk one;
    one.greeted();
    (void)one.says(3);
    (void)one.hears(says);
    CHECK(one.told == told);
    CHECK_EQ(one.wire.broke(), rule);
    CHECK_EQ(one.wire.ended_with(), "");
    CHECK(one.wire.over());
    CHECK(one.wire.fate_of(0, one.sent[0], false, true) == load::fate::thrown_back);
  }
}

TEST_CASE("load: an answer of HTTP/2 that is not what its head says is no answer") {
  talk one;
  one.greeted();
  (void)one.says(4);
  // Content-Length by its name's place 28 (RFC 7541, appendix A), one too few and one too many.
  const auto length = [](char digit) { return std::string("\x0f\x0d\x01") + digit; };
  (void)one.hears(frame(headers, end_headers, 1, status_200 + length('4')) +
                  frame(data, end_stream, 1, "hello"));
  (void)one.hears(frame(headers, end_headers, 3, status_200 + length('6')) +
                  frame(data, end_stream, 3, "hello"));
  // Ended in the middle, though without an error; and after its end, as a server may (8.1).
  const std::string no_error = std::string(4, '\0');
  (void)one.hears(frame(headers, end_headers, 5, status_200) + frame(data, 0, 5, "hel") +
                  frame(reset, 0, 5, no_error));
  (void)one.hears(frame(headers, end_headers, 7, status_200 + length('5')) +
                  frame(data, end_stream, 7, "hello") + frame(reset, 0, 7, no_error));
  CHECK(one.told == words{"1 malformed", "3 malformed", "5 cut off", "7 right 200"});
  CHECK(!one.wire.over());
}

TEST_CASE("load: what the server says that it will not do goes out again, the rest is answered") {
  talk one;
  one.greeted();
  (void)one.says(3);
  // GOAWAY: stream 1 is the last.
  (void)one.hears(frame(goaway, 0, 0, std::string("\0\0\0\1\0\0\0\0", 8)));
  CHECK(!one.wire.over());
  CHECK_EQ(one.says(1), "");
  CHECK(one.wire.fate_of(0, one.sent[0], false, true) == load::fate::dropped);
  CHECK(one.wire.fate_of(1, one.sent[1], false, true) == load::fate::announced);
  CHECK(one.wire.fate_of(2, one.sent[2], false, false) == load::fate::announced);
  (void)one.hears(frame(headers, end_headers, 1, status_200) + frame(data, 0, 1, "hel"));
  CHECK(one.wire.fate_of(0, one.sent[0], false, true) == load::fate::lost);
  CHECK(!one.wire.over());
  (void)one.hears(frame(data, end_stream, 1, "lo"));
  CHECK(one.told == words{"1 right 200"});
  CHECK(one.wire.over());
}

TEST_CASE("load: what a server says after it refused every request of a connection is not heard") {
  talk one;
  one.greeted();
  (void)one.says(2);
  // GOAWAY: it does none. Behind it, in the same read, a frame that is an error of the first
  // one's stream: a PRIORITY of 3 bytes (RFC 9113 6.3).
  (void)one.hears(frame(goaway, 0, 0, std::string(8, '\0')) + frame(priority, 0, 1, "abc"));
  CHECK(one.told.empty());
  CHECK(one.wire.over());
  REQUIRE(one.sent.size() == 2);
  CHECK(one.wire.fate_of(0, one.sent[0], false, false) == load::fate::announced);
}

TEST_CASE("load: a server that answers nothing on a connection of HTTP/2 has lost its requests") {
  talk one;
  one.greeted();
  (void)one.says(2);
  CHECK(one.wire.fate_of(0, one.sent[0], false, false) == load::fate::lost);
  CHECK(one.wire.fate_of(1, one.sent[1], false, false) == load::fate::lost);
  CHECK(one.wire.fate_of(1, one.sent[1], false, true) == load::fate::dropped);
  // What is no HTTP/2 at all, as an old server's answer to the preface.
  talk other;
  (void)other.says(1);
  (void)other.hears("HTTP/1.1 400 Bad Request\r\nContent-Length: 0\r\n\r\n");
  CHECK(other.wire.over());
  CHECK(other.told.empty());
}

TEST_CASE("load: many questions of the server at once are all answered, before what is behind") {
  talk one;
  one.greeted();
  (void)one.says(1);
  std::string all;
  for (int i = 0; i < 10; ++i)
    all += frame(ping, 0, 0, "question");
  all += frame(headers, end_headers, 1, status_200) + frame(data, end_stream, 1, "hello");
  std::size_t answers = 0;
  while (!all.empty()) {
    all.erase(0, one.hears(all));
    CHECK_EQ(one.wire.holds(), !all.empty());
    const std::string said = one.says(0);
    for (std::size_t at = 0; (at = said.find("question", at)) != std::string::npos; ++at)
      ++answers;
    REQUIRE(!one.wire.over());
  }
  CHECK_EQ(answers, 10u);
  CHECK(one.told == words{"1 right 200"});
}

TEST_CASE("load: a head of HTTP/2 larger than the room for one ends its stream alone") {
  talk one;
  one.greeted();
  (void)one.says(2);
  // "a" with 3000 bytes, which goes into the table (RFC 7541 6.2.1), and six times its place there.
  const std::string field = std::string("\x40\1a\x7f\xb9\x16", 6) + std::string(3000, 'v');
  static_assert(7 * 3000 > load::answer_reader::head_room);
  (void)one.hears(frame(headers, end_headers, 1, status_200 + field + std::string(6, '\xbe')));
  CHECK(one.told == words{"1 malformed"});
  CHECK(!one.wire.over());
  CHECK(has(one.says(0), frame(reset, 0, 1, std::string("\0\0\0\x8", 4))));
  (void)one.hears(frame(headers, end_headers, 3, status_200) + frame(data, end_stream, 3, "hello"));
  CHECK(one.told == words{"1 malformed", "3 right 200"});

  // One that is too large as it comes cannot be read, and with it no later one: it is the end.
  talk other;
  other.greeted();
  (void)other.says(1);
  const std::string part = std::string("\0\1a\x7f\xc1\x3d", 6) + std::string(8000, 'v');
  (void)other.hears(frame(headers, 0, 1, status_200 + part) + frame(continuation, 0, 1, part) +
                    frame(continuation, end_headers, 1, part));
  CHECK(other.told == words{"1 malformed"});
  CHECK(other.wire.over());
}

TEST_CASE("load: a connection of HTTP/2 goes on after more content than its first window has") {
  talk one;
  constexpr std::size_t piece = 16'384, pieces = 64;
  one.right.content.assign(piece * pieces, 'x');
  one.greeted();
  std::string answer = frame(headers, end_headers, 1, status_200);
  for (std::size_t i = 0; i < pieces; ++i)
    answer += frame(data, i + 1 == pieces ? end_stream : 0, 1, std::string(piece, 'x'));
  std::vector<std::byte> bytes(answer.size());
  constexpr std::size_t answers = 2100;
  static_assert(answers * piece * pieces > http2::max_window);
  for (std::size_t i = 0; i < answers; ++i) {
    (void)one.says(1);
    one.kept.clear();
    REQUIRE(one.sent.size() == 1);
    std::memcpy(bytes.data(), answer.data(), answer.size());
    for (std::size_t at = 0; at < bytes.size();) {
      const auto head = http2::read_frame_header(&bytes[at]);
      http2::write_u32(&bytes[at + 5], one.sent[0].stream);
      at += http2::frame_header_size + head.length;
    }
    for (std::span<std::byte> left(bytes); !left.empty(); (void)one.says(0))
      left = left.subspan(one.wire.feed(left, false, one));
    REQUIRE(!one.wire.over());
  }
  CHECK_EQ(one.told.size(), answers);
  CHECK(std::ranges::all_of(one.told, [](const auto& each) { return has(each, "right"); }));
}

namespace {

load::part a_part() {
  load::part what;
  what.to = io::ipv6_endpoint(io::ipv6_address::loopback(), port);
  what.page.authority = "a:8080";
  what.right = &hello;
  what.settles = 1_s;
  what.measured = 10_s;
  return what;
}

task<time::instant> now_of(network& net) { co_return net.loop().now(); }

template <class Wire>
task<load::tally> work_and_stop(network& net, load::part mine, const http2_behaviour& how,
                                http2_served& seen, double rate, exec::open_scope& scope) {
  scope.start(load::testing::serve_http2(net, port, how, seen, scope));
  load::arrivals due(std::max(rate, 1.0), 1, 1);
  if (rate > 0)
    mine.due = &due;
  load::worker<network, Wire> work(net, std::move(mine));
  auto line = [&] { return now_of(net); };
  load::tally told = co_await work.run(line);
  scope.cancel();
  co_return told;
}
template <class Wire>
task<load::tally> measure(network& net, const load::part& mine, const http2_behaviour& how,
                          http2_served& seen, double rate) {
  co_return co_await exec::with_scope([&](exec::open_scope& scope) {
    return work_and_stop<Wire>(net, mine, how, seen, rate, scope);
  });
}
template <class Wire = load::http2>
load::tally run(const load::part& mine, const http2_behaviour& how, http2_served& seen,
                double rate = 0) {
  network net;
  return net::run(net, [&](network& on) { return measure<Wire>(on, mine, how, seen, rate); });
}

double ms(load::histogram::reading read) { return static_cast<double>(read.time.ns) / 1e6; }
bool near(double value, double wanted, double within) { return std::abs(value - wanted) <= within; }
std::uint64_t ends_of(const load::tally& seen) {
  return seen.right + seen.wrong_status + seen.wrong_content + seen.changed + seen.malformed +
         seen.lost + seen.cut_off + seen.unanswered;
}

} // namespace

TEST_CASE("load: with HTTP/2 a slow answer holds no other, and each has its own time and verdict") {
  load::part what = a_part();
  what.at_once = 4;
  http2_behaviour how;
  // Every fifth is a slow refusal.
  how.answer = [](std::uint64_t number) {
    return number % 5 == 0 ? stream_answer{.takes = 101_ms, .status = "503"} : stream_answer{};
  };
  http2_served seen;
  const load::tally told = run(what, how, seen);
  CHECK_EQ(seen.connections, 1u);
  CHECK_EQ(seen.most_open, 4u);
  CHECK_EQ(told.asked, ends_of(told));
  CHECK_EQ(told.other_status, 503);
  CHECK(near(static_cast<double>(told.wrong_status) / static_cast<double>(told.asked), 0.2, 0.01));
  // Each right one took its own millisecond; in a pipeline it would have waited for the slow one.
  CHECK_EQ(told.right + told.wrong_status, told.asked);
  CHECK(near(ms(told.latency.within(500)), 1, 0.02));
  CHECK(near(ms(told.latency.most()), 1, 0.02));
  // A place does 4 right ones and a slow one in 105 ms.
  CHECK(near(static_cast<double>(told.done_in_time), 4 * 4 * 10'000 / 105.0, 60));
}

TEST_CASE("load: with a rate too, HTTP/2 answers as many at once as there are streams") {
  load::part what = a_part();
  what.connections = 2;
  what.at_once = 20;
  http2_behaviour how;
  how.answer = [](std::uint64_t) { return stream_answer{.takes = 10_ms}; };
  http2_served seen;
  const load::tally told = run(what, how, seen, 1000);
  CHECK_EQ(told.right, told.asked);
  CHECK(near(static_cast<double>(told.asked), 10'000, 400));
  CHECK(near(ms(told.latency.within(500)), 10, 0.2));
  CHECK(near(ms(told.latency.within(990)), 10, 0.2));
  CHECK_EQ(told.lateness.most().time.ns, 0);
  CHECK(seen.most_open > 5);
}

TEST_CASE("load: a server that takes fewer streams than --at-once does them one after another") {
  load::part what = a_part();
  what.at_once = 6;
  http2_behaviour how;
  how.streams = 2;
  http2_served seen;
  const load::tally told = run(what, how, seen);
  // The settings came before the first request, so none was sent only to be refused.
  CHECK_EQ(told.right, told.asked);
  CHECK_EQ(seen.most_open, 2u);
  CHECK(near(static_cast<double>(told.done_in_time), 20'000, 200));
}

TEST_CASE("load: streams that the server resets are counted apart, on a connection that stays") {
  load::part what = a_part();
  what.at_once = 4;
  http2_behaviour how;
  how.answer = [](std::uint64_t number) { return stream_answer{.reset = number % 10 == 3}; };
  http2_served seen;
  const load::tally told = run(what, how, seen);
  CHECK_EQ(seen.connections, 1u);
  CHECK_EQ(told.lost, 0u);
  CHECK_EQ(told.right + told.cut_off, told.asked);
  CHECK(near(static_cast<double>(told.cut_off) / static_cast<double>(told.asked), 0.1, 0.01));
  CHECK_EQ(told.went_wrong(), told.cut_off);

  const std::vector<const char*> typed{"https://localhost/", "--http2"};
  const auto options = load::read_options(typed);
  REQUIRE(options);
  const std::vector<load::tally> runs{told};
  CHECK(has(load::report(*options, 1, true, runs, {}),
            "were ended by the server without a whole answer, on a connection that went on"));
}

TEST_CASE("load: a server that ends its connections as HTTP/2 has it costs no request") {
  load::part what = a_part();
  what.at_once = 4;
  http2_behaviour how;
  how.goes_after = 50;
  what.settles = {};
  http2_served seen;
  const load::tally told = run(what, how, seen);
  CHECK(seen.connections > 100);
  CHECK_EQ(told.right, told.asked);
  CHECK_EQ(told.went_wrong(), 0u);
  // All four go together until the 50th comes with two behind it. From then on the pairs take
  // turns, so that nobody is behind the last one of a connection.
  CHECK_EQ(told.sent_again, 2u);
}

TEST_CASE("load: a connection of HTTP/2 that ends keeps its slow answer, and nobody waits for it") {
  load::part what = a_part();
  what.at_once = 4;
  http2_behaviour how;
  how.goes_after = 50;
  how.answer = [](std::uint64_t number) {
    return stream_answer{.takes = number % 50 == 0 ? 600_ms : 1_ms};
  };
  for (const double rate : {0.0, 100.0}) { // twice a second a slow one: they take a place or two
    http2_served seen;
    const load::tally told = run(what, how, seen, rate);
    CHECK_EQ(told.right, told.asked);
    CHECK_EQ(told.went_wrong() + told.unanswered + told.broken_off, 0u);
    CHECK(ms(told.latency.most()) >= 600);
    CHECK(near(ms(told.latency.within(900)), 1, 0.02));
  }
}

TEST_CASE("load: a second GOAWAY of HTTP/2 names what the first one left open") {
  talk one;
  one.greeted();
  (void)one.says(3);
  CHECK(one.wire.takes_more());
  // The gentle way (RFC 9113 6.8): first a last stream that is as large as can be.
  (void)one.hears(frame(goaway, 0, 0, std::string("\x7f\xff\xff\xff\0\0\0\0", 8)));
  CHECK(!one.wire.takes_more());
  CHECK(!one.wire.gave_back(one.sent[2]));
  (void)one.hears(frame(goaway, 0, 0, std::string("\0\0\0\3\0\0\0\0", 8)));
  CHECK(!one.wire.gave_back(one.sent[1]));
  CHECK(one.wire.gave_back(one.sent[2]));
  CHECK_EQ(one.wire.ended_with(), "");
}

TEST_CASE("load: a server that ends a connection of HTTP/2 with an error is told by its name") {
  load::part what = a_part();
  what.at_once = 4;
  http2_behaviour how;
  how.goes_after = 50;
  how.goes_with = http2::error_code::enhance_your_calm;
  http2_served seen;
  const load::tally told = run(what, how, seen);
  CHECK(seen.connections > 100);
  CHECK_EQ(told.right, told.asked);
  CHECK_EQ(told.sent_again + told.dropped + told.lost, 0u);
  CHECK(told.thrown_back > 100);
  CHECK_EQ(told.went_wrong(), told.thrown_back_requests);
  // Those of the first second do not count.
  CHECK(near(static_cast<double>(told.broken_off), static_cast<double>(seen.connections) * 10 / 11,
             10));

  const std::vector<const char*> typed{"http://localhost/", "--http2"};
  const auto options = load::read_options(typed);
  REQUIRE(options);
  const std::vector<load::tally> runs{told};
  const std::string text = load::report(*options, 1, true, runs, {});
  CHECK(has(text, " connections were ended by the server with an error: ENHANCE_YOUR_CALM.\n"));
  CHECK(has(text, "were thrown back by that."));
  CHECK(!has(text, "That is ordinary."));
  CHECK(std::ranges::contains(load::flaws(*options, 1, runs, {}),
                              std::string("connections ended with an error")));
}

TEST_CASE("load: a server of HTTP/2 that refuses is asked ever more slowly, until it answers") {
  load::part what = a_part();
  what.at_once = 8;
  what.settles = {};
  what.measured = 2_s;
  http2_behaviour how;
  how.answer = [](std::uint64_t) { return stream_answer{.reset = true, .refuses = true}; };
  http2_served seen;
  const load::tally never = run(what, how, seen);
  CHECK_EQ(seen.connections, 1u);
  CHECK_EQ(never.refused_requests, 8u);
  CHECK_EQ(never.unanswered, 8u);
  CHECK(never.refused > 8 * 15);
  CHECK(never.refused < 8 * 85); // each 100 ms at most, for 2 s and the 5 after them

  // The first one is answered after 300 ms, when the second is refused for the 20th time and
  // rests: it goes out at once.
  how.answer = [](std::uint64_t number) {
    const bool refuses = number != 0 && number <= 20;
    return stream_answer{
        .takes = number == 0 ? 300_ms : 1_ms, .reset = refuses, .refuses = refuses};
  };
  http2_served rare;
  const load::tally due = run(what, how, rare, 6);
  CHECK_EQ(due.refused, 20u);
  CHECK_EQ(due.right, due.asked);
  CHECK(near(ms(due.latency.within(900)), 247.5, 3)); // due 53 ms after the first one
}

TEST_CASE("load: a server that ends each connection at its first request is not asked at once") {
  load::part what = a_part();
  what.at_once = 4;
  http2_behaviour how;
  how.goes_after = 1;
  how.goes_with = http2::error_code::enhance_your_calm;
  http2_served seen;
  const load::tally told = run(what, how, seen);
  CHECK_EQ(told.right, 0u);
  CHECK(told.broken_off > 5);
  CHECK(seen.connections < 30); // the pauses grow to a second
}

TEST_CASE(
    "load: a server of HTTP/2 that takes fewer streams during a run is told, with its number") {
  load::part what = a_part();
  what.at_once = 8;
  http2_behaviour how;
  how.answer = [](std::uint64_t) { return stream_answer{.takes = 10_ms}; };
  how.fewer_after = 2000;
  how.fewer = 2;
  http2_served seen;
  const load::tally told = run(what, how, seen, 400);
  CHECK_EQ(told.least_at_once, 2u);
  // 200 a second is what two at once do: the rest waits for the server, and not for the tool.
  CHECK_EQ(told.right, told.asked);
  CHECK(told.rest > 1_s);
  CHECK_EQ(told.lateness.most().time.ns, 0);

  const std::vector<const char*> typed{"http://localhost/", "--http2", "--at-once=8"};
  const auto options = load::read_options(typed);
  REQUIRE(options);
  std::vector<load::tally> runs{told};
  constexpr std::string_view line = "no more than 2 requests at once on a connection, not 8";
  CHECK(has(load::report(*options, 1, true, runs, {}), std::string(line)));
  CHECK(std::ranges::contains(load::flaws(*options, 1, runs, {}),
                              std::string("at most 2 at once on a connection")));
  runs[0].least_at_once = 8;
  CHECK(!has(load::report(*options, 1, true, runs, {}), "at once on a connection, not"));
}

TEST_CASE("load: a connection of HTTP/2 that has had all its requests makes room for a new one") {
  static_assert(std::is_same_v<load::http2, load::basic_http2<(std::uint32_t{1} << 30)>>);
  load::part what = a_part();
  what.at_once = 4;
  for (const double rate : {0.0, 1000.0}) {
    http2_served seen;
    const load::tally told = run<load::basic_http2<50>>(what, {}, seen, rate);
    CHECK_EQ(told.right, told.asked);
    CHECK_EQ(told.went_wrong() + told.sent_again + told.unanswered, 0u);
    CHECK(told.right > 5000);
    // Each connection but the last one had its 50, and the next one is made at once.
    CHECK_EQ(seen.connections, seen.requests / 50 + 1);
  }
}

TEST_CASE("load: a server that ends a connection of HTTP/2 without a word has dropped requests") {
  load::part what = a_part();
  what.at_once = 4;
  http2_behaviour how;
  how.drops_at = 50;
  http2_served seen;
  const load::tally told = run(what, how, seen);
  CHECK(seen.connections > 100);
  CHECK_EQ(told.right, told.asked);
  CHECK(told.dropped > 300);
  CHECK_EQ(told.sent_again, 0u);

  how.drops_at = 1;
  http2_served none;
  const load::tally nothing = run(what, how, none);
  CHECK_EQ(nothing.right, 0u);
  CHECK(nothing.lost > 0);
  CHECK_EQ(ends_of(nothing), nothing.asked);
}

TEST_CASE("load: a server of HTTP/2 that asks much and has long pages is answered") {
  const load::right_answer page{.status = 200, .content = std::string(40'000, 'z')};
  load::part what = a_part();
  what.right = &page;
  what.at_once = 3;
  what.settles = {};
  http2_behaviour how;
  how.pings = 10;
  how.answer = [&](std::uint64_t) { return stream_answer{.content = page.content}; };
  http2_served seen;
  const load::tally told = run(what, how, seen);
  CHECK_EQ(seen.connections, 1u);
  CHECK(told.right > 5000);
  CHECK_EQ(told.right, told.asked);
}

namespace {

using looked = std::expected<load::found, std::string>;

task<looked> look_and_stop(network& net, const load::options& what, load::belief& whom,
                           const http2_behaviour& how, http2_served& seen,
                           exec::open_scope& scope) {
  scope.start(load::testing::serve_http2(net, what.to.port, how, seen, scope));
  auto told = co_await load::look(net, what, whom);
  scope.cancel();
  co_return told;
}
task<looked> look_with_server(network& net, const load::options& what, load::belief& whom,
                              const http2_behaviour& how, http2_served& seen) {
  co_return co_await exec::with_scope(
      [&](exec::open_scope& scope) { return look_and_stop(net, what, whom, how, seen, scope); });
}
looked look(std::vector<const char*> typed, const http2_behaviour& how, http2_served& seen,
            const tls::exact_certificate& its = {}) {
  network net;
  load::belief whom;
  whom.exactly = its;
  const auto what = load::read_options(typed);
  REQUIRE(what);
  return net::run(net, [&](network& on) { return look_with_server(on, *what, whom, how, seen); });
}

} // namespace

TEST_CASE("load: the first look by HTTP/2 without TLS sends the page's address and headers") {
  http2_served seen;
  const looked told =
      look({"http://localhost:8080/a?b", "--http2", "--header", "X-Me: 1"}, {}, seen);
  REQUIRE(told);
  CHECK_EQ(told->right.status, 200);
  CHECK_EQ(told->right.content, "hello");
  CHECK(told->right.same_content);
  CHECK_EQ(seen.requests, 2u);
  CHECK_EQ(seen.scheme, "http");
  CHECK_EQ(seen.authority, "localhost:8080");
  CHECK_EQ(seen.path, "/a?b");
  CHECK_EQ(seen.fields, "x-me: 1\n");
}

TEST_CASE("load: a server of HTTP/2 alone that is asked by HTTP/1.1 is told, with the way out") {
  http2_served seen;
  const looked told = look({"http://localhost:8080/"}, {}, seen);
  REQUIRE(!told);
  CHECK_EQ(told.error(), "localhost:8080 took the connection, and gave no HTTP/1.1 answer. "
                         "Perhaps it speaks HTTP/2 alone here: --http2 asks for that");
  CHECK_EQ(seen.requests, 0u);
}

TEST_CASE("load: more at once than a server of HTTP/2 takes is refused with its number") {
  http2_served seen;
  http2_behaviour how;
  how.streams = 7;
  const looked told = look({"http://localhost:8080/", "--http2", "--at-once=8"}, how, seen);
  REQUIRE(!told);
  CHECK_EQ(told.error(), "localhost:8080 takes 7 requests at once on a connection, not 8: give "
                         "more --connections, and --at-once 7");
  CHECK(look({"http://localhost:8080/", "--http2", "--at-once=7"}, how, seen).has_value());
}

namespace {

// The look by https with --http2 at a server that speaks these.
looked secure_look(std::span<const std::string_view> speaks, http2_served& seen) {
  const tls::testing::test_credentials server;
  const auto who = server.who(speaks);
  http2_behaviour how;
  how.who = &who;
  return look({"https://localhost:8443/", "--http2"}, how, seen,
              tls::exact_certificate(who.chain.front()));
}

} // namespace

TEST_CASE("load: HTTP/2 by TLS is spoken when the server chooses it, and nothing in its place") {
  constexpr std::array<std::string_view, 2> both{"http/1.1", "h2"};
  http2_served seen;
  const looked told = secure_look(both, seen);
  REQUIRE(told);
  CHECK_EQ(told->right.content, "hello");
  CHECK_EQ(seen.spoken, "h2");
  CHECK_EQ(seen.scheme, "https");

  // One that knows no ALPN, and one that refuses whoever does not speak HTTP/1.1.
  http2_served none;
  const looked silent = secure_look({}, none);
  REQUIRE(!silent);
  CHECK_EQ(silent.error(), "localhost:8443: it does not speak HTTP/2 here. Without --http2 the "
                           "requests go by HTTP/1.1");
  const looked old = secure_look(std::span(both).first(1), none);
  REQUIRE(!old);
  CHECK_EQ(old.error(),
           "localhost:8443: it refused the secure connection. Perhaps it does not speak HTTP/2 "
           "here. Without --http2 the requests go by HTTP/1.1. This program offers "
           "TLS_AES_128_GCM_SHA256 and X25519 alone");
  CHECK_EQ(none.requests, 0u);
}

namespace {

// A server of HTTP/1.1 alone.
task<looked> look_at_old(network& net, const load::options& what, load::belief& whom,
                         const load::testing::behaviour& how, load::testing::served& seen,
                         exec::open_scope& scope) {
  scope.start(load::testing::serve(net, what.to.port, how, seen, scope.token()));
  auto told = co_await load::look(net, what, whom);
  scope.cancel();
  co_return told;
}
task<looked> look_with_old(network& net, const load::options& what, load::belief& whom,
                           const load::testing::behaviour& how, load::testing::served& seen) {
  co_return co_await exec::with_scope(
      [&](exec::open_scope& scope) { return look_at_old(net, what, whom, how, seen, scope); });
}

} // namespace

TEST_CASE(
    "load: a server that answers HTTP/2 with HTTP/1.1 is told as one that does not speak it") {
  network net;
  const std::vector<const char*> typed{"http://localhost:8080/", "--http2"};
  const auto what = load::read_options(typed);
  REQUIRE(what);
  load::belief whom;
  load::testing::behaviour how;
  load::testing::served seen;
  const looked told =
      net::run(net, [&](network& on) { return look_with_old(on, *what, whom, how, seen); });
  REQUIRE(!told);
  CHECK_EQ(told.error(), "localhost:8080 took the connection, and gave no HTTP/2 answer. Perhaps "
                         "it does not speak HTTP/2 here. Without --http2 the requests go by "
                         "HTTP/1.1");
}

TEST_CASE("load: the report says by what the requests went, and HTTP/3 has no form without TLS") {
  const auto told = [](std::vector<const char*> typed) {
    const auto what = load::read_options(typed);
    REQUIRE(what);
    const std::vector<load::tally> runs(1);
    return load::report(*what, 1, true, runs, {});
  };
  CHECK(has(told({"https://localhost/", "--http2"}), "\nHTTP/2 by TLS 1.3 with TLS_AES_128_"));
  CHECK(has(told({"http://localhost/", "--http2"}), "\nHTTP/2 without TLS (h2c), 64 connections"));
  CHECK(has(told({"http://localhost/"}), "\nHTTP/1.1, 64 connections"));

  const auto refusal = [](const char* word) {
    const std::vector<const char*> typed{"http://localhost/", word};
    const auto what = load::read_options(typed);
    return what ? "taken" : what.error();
  };
  CHECK(has(refusal("--h2c"), "--http2 with an http:// address"));
  CHECK(has(refusal("--h3c"), "there is no HTTP/3 without TLS"));
  CHECK(has(refusal("--http3"), "--http3 is for an https:// address"));
}
