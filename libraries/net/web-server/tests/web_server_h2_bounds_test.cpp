// web::serve with web::h2: what one connection of HTTP/2 can hold, and for how long. The times of
// web::times and the limit of web::limits, against clients that keep to nothing; each time here
// differs from the default, so that one that is not passed on is seen.
#include "http2_by_hand.hpp"
#include "lamp_house.hpp"
#include <algorithm>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/testing/testing.hpp>
#include <vtr/web/h2.hpp>
#include <vtr/web/refusals.hpp>

using namespace lamp_house;
using http2::frame_type;

namespace {

int busy_now = 0, most_busy = 0;
// Works for 20 s, whatever becomes of its client.
web::handler_task<std::string_view> busy(web::arena&, house& home) {
  most_busy = std::max(most_busy, ++busy_now);
  (void)co_await home.loop->sleep_for(20_s);
  --busy_now;
  co_return "busy";
}
const std::string large_text(60000, 'x');
std::string_view large(house&) { return large_text; }
std::string_view note(web::body_bytes) { return "noted"; }
// Two seconds of work for three million letters.
const std::string film_text(3'000'000, 'x');
web::handler_task<std::string_view> film(web::arena&, house& home) {
  (void)co_await home.loop->sleep_for(2_s);
  co_return film_text;
}
// Two events in each millisecond: each wakes the connection's loop.
task<void> ticks(web::event_writer& out, house& home) {
  while (co_await out.send({.data = "t"}))
    if (!(co_await home.loop->sleep_for(500_us, out.stop())).has_value())
      break;
}
struct api
    : web::routes<web::get<"/busy", busy>, web::get<"/large", large>, web::get<"/porch", porch>,
                  web::get<"/broken", broken>, web::put<"/note", note>, web::get<"/think", think>,
                  web::get<"/film", film>, web::events<"/ticks", ticks>> {};

// The same frame for stream `id`, for ids over 127.
std::string on_stream(std::string frame, std::uint32_t id) {
  frame[7] = static_cast<char>(id >> 8);
  frame[8] = static_cast<char>(id & 255);
  return frame;
}
// SETTINGS and a WINDOW_UPDATE that open each stream's window and the connection's to 2^30.
const std::string wide_windows =
    a_frame(frame_type::settings, 0, 0, std::string_view("\0\4\x40\0\0\0", 6)) +
    a_frame(frame_type::window_update, 0, 0, std::string_view("\x3f\0\0\0", 4));

const std::string no_window =
    a_frame(frame_type::settings, 0, 0, std::string_view("\0\4\0\0\0\0", 6)); // for each stream

// What a client sends one after another, and the pause after each but the last.
struct slow_client {
  std::vector<std::string> parts;
  time::duration pause;
};
slow_client script;
std::string heard;
time::duration lasted{};
bool closed = false;

// Sends the script's parts, and listens until the server closes, or for a minute.
task<void> says_slowly(scene& on) {
  caller one(on.net);
  (void)co_await one.connect();
  const time::instant begun = on.net.loop().now();
  heard.clear();
  for (const std::string& part : script.parts) {
    if (one.closed)
      break;
    (void)co_await one.say(part);
    if (&part != &script.parts.back()) {
      const time::instant next = on.net.loop().now() + script.pause;
      heard += co_await one.hear(script.pause);
      if (!one.closed && on.net.loop().now() < next)
        (void)co_await on.sleep(next - on.net.loop().now());
    }
  }
  if (!one.closed)
    heard += co_await one.hear(1_min);
  lasted = on.net.loop().now() - begun;
  closed = one.closed;
  on.stop();
}
task<void> stream_say(made_up_network::stream_type& stream, std::string text) {
  auto out = lease::borrow(std::as_writable_bytes(std::span(text)));
  out.set_region(0, static_cast<std::uint32_t>(text.size()));
  (void)co_await stream.write(std::move(out), {}, io::write_option::flush);
}
// Takes at most 64 KiB every half second, until all of /film and /porch is there.
task<void> take_slowly(scene& on, made_up_network::stream_type& stream, std::string& got) {
  std::string part(65536, '\0');
  for (int i = 0; i < 400 && !has(std::string_view(got).substr(got.size() / 2), "off"); ++i) {
    const auto n = co_await stream.read(lease::borrow(std::as_writable_bytes(std::span(part))));
    if (!n.status || *n.status == 0)
      break;
    got.append(part, 0, *n.status);
    (void)co_await on.sleep(500_ms);
  }
}
std::vector<std::string> bytes_of(std::string_view text) {
  std::vector<std::string> all;
  for (const char one : text)
    all.emplace_back(1, one);
  return all;
}
std::vector<std::string> behind(std::string first, std::vector<std::string> rest) {
  rest.insert(rest.begin(), std::move(first));
  return rest;
}
// The seconds until the server ended a client that sends `parts` with `pause` between them.
template <class... Option>
double seconds_until_closed(std::vector<std::string> parts, time::duration pause,
                            const Option&... option) {
  script = {std::move(parts), pause};
  scene at;
  play<api>(at, says_slowly, web::h2{}, option...);
  CHECK(closed);
  return static_cast<double>(lasted.ns) / 1e9;
}
// In [wanted, wanted + 0.5): the time of the network is in it.
void check_about(double seconds, double wanted) {
  CHECK(seconds >= wanted);
  CHECK(seconds < wanted + 0.5);
}
bool ends_with_goodbye() {
  const std::vector<heard_frame> all = frames_in(heard);
  return !all.empty() && all.back().type == frame_type::goaway;
}

} // namespace

TEST_CASE("web server h2: a limit of requests bounds the handlers that run, taken back or not") {
  busy_now = most_busy = 0;
  scene at;
  play<api>(
      at,
      [](scene& on) -> task<void> {
        caller one(on.net);
        (void)co_await one.connect();
        (void)co_await one.say(preface() + settings);
        char stream = 1;
        for (int round = 0; round < 25; ++round, stream = static_cast<char>(stream + 4)) {
          const char next = static_cast<char>(stream + 2);
          (void)co_await one.say(request("/busy", stream) + request("/busy", next) +
                                 taken_back(stream) + taken_back(next));
          (void)co_await on.sleep(10_ms);
        }
        on.got.push_back(co_await one.hear());
        (void)co_await on.sleep(30_s); // both handlers are done: their places are free
        (void)co_await one.say(request("/porch", 121));
        on.got.push_back(co_await one.hear());
        on.stop();
      },
      web::h2{}, web::limits{.requests_per_connection = 2}, web::times{.silence = 1_min});
  CHECK_EQ(most_busy, 2);
  CHECK(has(at.got[1], "off"));
}

TEST_CASE("web server h2: a request past the limit is refused so that it can be sent again") {
  busy_now = most_busy = 0;
  scene at;
  play<api>(
      at,
      [](scene& on) -> task<void> {
        caller one(on.net);
        (void)co_await one.connect();
        (void)co_await one.say(preface() + settings + request("/busy", 1) + taken_back(1));
        (void)co_await on.sleep(100_ms);
        (void)co_await one.hear();
        (void)co_await one.say(request("/busy", 3));
        on.got.push_back(co_await one.hear());
        on.stop();
      },
      web::h2{}, web::limits{.requests_per_connection = 1});
  const std::vector<heard_frame> all = frames_in(at.got[0]);
  REQUIRE(how_many(all, frame_type::rst_stream) == 1u);
  for (const heard_frame& one : all)
    if (one.type == frame_type::rst_stream) {
      CHECK_EQ(one.stream, 3u);
      CHECK_EQ(one.content, std::string("\0\0\0\7", 4)); // REFUSED_STREAM
    }
}

// As a browser does whose user leaves a page and opens another.
TEST_CASE("web server h2: who takes back all requests and in the same write asks as many others "
          "is answered") {
  static std::uint32_t limit = 0;
  for (const bool said : {true, false}) { // 100 is the limit of who says none
    for (const std::uint32_t most : {2u, 100u}) {
      if (!said && most != 100)
        continue;
      limit = most;
      scene at;
      const auto client = [](scene& on) -> task<void> {
        caller one(on.net);
        (void)co_await one.connect();
        std::string first = preface() + settings, next;
        for (std::uint32_t i = 0; i < limit; ++i)
          first += on_stream(request("/think", 1), 2 * i + 1);
        for (std::uint32_t i = 0; i < limit; ++i)
          next += on_stream(taken_back(1), 2 * i + 1);
        for (std::uint32_t i = 0; i < limit; ++i)
          next += on_stream(request("/porch", 1), 2 * (limit + i) + 1);
        (void)co_await one.say(std::move(first));
        (void)co_await on.sleep(100_ms);
        (void)co_await one.say(std::move(next));
        on.got.push_back(co_await one.hear());
        on.stop();
      };
      if (said)
        play<api>(at, client, web::h2{}, web::limits{.requests_per_connection = limit});
      else
        play<api>(at, client, web::h2{});
      CHECK_EQ(at.home.most_thinking, static_cast<int>(limit));
      CHECK_EQ(at.home.thinking, 0);
      const std::vector<heard_frame> all = frames_in(at.got[0]);
      CHECK_EQ(how_many(all, frame_type::headers), std::size_t{limit});
      CHECK_EQ(how_many(all, frame_type::rst_stream), 0u);
    }
  }
}

TEST_CASE("web server h2: a head whose second half waits while a slow client takes a large answer "
          "is whole in time") {
  scene at;
  play<api>(
      at,
      [](scene& on) -> task<void> {
        auto stream = co_await on.net.connect({here, 8080}, {});
        const auto say = [&](std::string text) { return stream_say(*stream, std::move(text)); };
        const std::string head = request("/porch", 3);
        (void)co_await say(preface() + wide_windows + request("/film", 1));
        (void)co_await on.sleep(1900_ms);
        (void)co_await say(head.substr(0, 12)); // 100 ms before the film begins
        (void)co_await on.sleep(300_ms);
        // The rest, while the server writes: it reads it when the film is out.
        const time::instant begun = on.net.loop().now();
        std::string got;
        co_await when_both(say(head.substr(12)), take_slowly(on, *stream, got));
        CHECK(on.net.loop().now() - begun > 10_s);
        on.got.push_back(std::move(got));
        on.stop();
      },
      web::h2{});
  const std::vector<heard_frame> all = frames_in(at.got[0]);
  CHECK_EQ(how_many(all, frame_type::headers), 2u);
  CHECK_EQ(how_many(all, frame_type::goaway), 0u);
  std::size_t content = 0;
  for (const heard_frame& one : all)
    content += one.type == frame_type::data ? one.content.size() : 0;
  CHECK_EQ(content, film_text.size() + 3); // "off"
}

TEST_CASE("web server h2: a head that comes slowly has times::head from its first byte") {
  const web::times times{.silence = 9_s, .head = 4_s};
  const std::string begun = preface() + settings;
  // A byte at a time, where each byte would begin a new wait of times::silence.
  check_about(seconds_until_closed(behind(begun, bytes_of(request("/porch", 1))), 1_s, times), 5);
  CHECK(ends_with_goodbye());
  // Whole frames, without an end of the fields.
  std::vector<std::string> frames{
      begun, a_frame(frame_type::headers, last, 1, fields_for("/porch").substr(0, 4))};
  for (int i = 0; i < 30; ++i)
    frames.push_back(a_frame(frame_type::continuation, 0, 1, "\x40\x01x\x01y"));
  check_about(seconds_until_closed(frames, 1_s, times), 5);
  CHECK(ends_with_goodbye());
  // Other frames that are not whole: the server reads nothing after them.
  check_about(seconds_until_closed(behind(begun, bytes_of(ping)), 1_s, times), 5);
}

TEST_CASE("web server h2: a slow head ends its connection while a handler runs, too") {
  busy_now = most_busy = 0;
  const std::string begun = preface() + settings + request("/porch", 1) + request("/busy", 3);
  // The connection says goodbye after 5 s, and ends when its handler has.
  (void)seconds_until_closed(behind(begun, bytes_of(request("/porch", 5))), 1_s,
                             web::times{.head = 4_s, .last_answers = 1_min});
  CHECK(ends_with_goodbye());
  CHECK_EQ(how_many(frames_in(heard), frame_type::headers), 1u); // of /porch, not of /busy
  CHECK(lasted < 21_s);
  CHECK_EQ(most_busy, 1);
  CHECK_EQ(busy_now, 0);
}

TEST_CASE("web server h2: a head that stops in the middle has its time while a handler runs") {
  scene at;
  play<api>(
      at,
      [](scene& on) -> task<void> {
        caller one(on.net);
        (void)co_await one.connect();
        (void)co_await one.say(preface() + settings + request("/busy", 1) +
                               request("/porch", 3).substr(0, 5));
        on.got.push_back(co_await one.hear(3900_ms));
        on.got.push_back(co_await one.hear(1_s));
        on.stop();
      },
      web::h2{}, web::times{.head = 4_s, .last_answers = 1_min});
  CHECK_EQ(how_many(frames_in(at.got[0]), frame_type::goaway), 0u);
  CHECK_EQ(how_many(frames_in(at.got[1]), frame_type::goaway), 1u);
}

TEST_CASE("web server h2: half a head has its time beside a stream that sends all the while") {
  scene at;
  play<api>(
      at,
      [](scene& on) -> task<void> {
        caller one(on.net);
        (void)co_await one.connect();
        (void)co_await one.say(preface() + settings + request("/ticks", 1));
        (void)co_await on.sleep(50_ms);
        (void)co_await one.say(request("/porch", 3).substr(0, 12));
        const time::instant begun = on.net.loop().now();
        heard = co_await one.hear(5_ms); // for as long as events come: the window has some 3.6 s
        closed = one.closed;
        lasted = on.net.loop().now() - begun;
        on.stop();
      },
      web::h2{}, web::times{.head = 2_s});
  CHECK(how_many(frames_in(heard), frame_type::data) > 2000); // to the end
  CHECK(closed);
  CHECK(lasted >= 2_s);
  CHECK(lasted < 2500_ms);
}

TEST_CASE("web server h2: a client that never sends its settings has times::head") {
  const web::times times{.silence = 9_s, .head = 4_s};
  check_about(seconds_until_closed({preface()}, 1_s, times), 4);
  check_about(seconds_until_closed(behind(preface(), bytes_of(settings)), 1_s, times), 4);
}

TEST_CASE("web server h2: heads that are whole, and a body, have more time than one head") {
  // Ten requests, each in two parts with 3 s between: each has its own 4 s.
  std::vector<std::string> parts{preface() + settings};
  for (char stream = 1; stream < 20; stream = static_cast<char>(stream + 2)) {
    const std::string one = request("/porch", stream);
    parts.push_back(one.substr(0, 5));
    parts.push_back(one.substr(5));
  }
  const web::times times{.silence = 9_s, .head = 4_s, .body = 30_s};
  check_about(seconds_until_closed(parts, 3_s, times), 20 * 3 + 9);
  CHECK_EQ(how_many(frames_in(heard), frame_type::data), 10u);
  // The same, where each head's end comes with the start of the next one.
  parts = {preface() + settings};
  std::string end;
  for (char stream = 1; stream < 20; stream = static_cast<char>(stream + 2)) {
    const std::string one = request("/porch", stream);
    parts.push_back(end + one.substr(0, 5));
    end = one.substr(5);
  }
  parts.push_back(end);
  check_about(seconds_until_closed(parts, 3_s, times), 11 * 3 + 9);
  CHECK_EQ(how_many(frames_in(heard), frame_type::data), 10u);
  // A body's frame, 109 bytes in 22 s.
  const std::string body = a_frame(frame_type::data, last, 1, std::string(100, 'b'));
  std::vector<std::string> upload{
      preface() + settings + a_frame(frame_type::headers, whole, 1, fields_for("/note", "PUT"))};
  for (std::size_t at = 0; at < body.size(); at += 5)
    upload.push_back(body.substr(at, 5));
  (void)seconds_until_closed(upload, 1_s, times);
  CHECK(has(heard, "noted"));
}

TEST_CASE("web server h2: a frame longer than what the server holds of it has its time, too") {
  const web::times times{.silence = 9_s, .head = 4_s, .body = 30_s};
  const web::limits small{.receive_bytes = 8192};
  constexpr std::size_t size = 16000;
  REQUIRE(size > small.receive_bytes);
  const auto header = [](char type, char flags, char stream) {
    return std::string{static_cast<char>(size >> 8),
                       static_cast<char>(size & 255),
                       type,
                       flags,
                       '\0',
                       '\0',
                       '\0',
                       stream};
  };
  const std::string part(9000, 'b'), rest(size - 9000, 'b');
  // Of no type that anybody knows: it is read and dropped, in pieces.
  const std::string unknown = '\0' + header('\x40', 0, 0) + part;
  check_about(seconds_until_closed({preface() + settings + unknown}, 1_s, times, small), 4);
  // And a body's, whose second half comes after times::head.
  const std::string note = a_frame(frame_type::headers, whole, 1, fields_for("/note", "PUT"));
  const std::string body = '\0' + header('\0', last, 1) + part;
  (void)seconds_until_closed({preface() + settings + note + body, rest}, 6_s, times, small);
  CHECK(has(heard, "noted"));
}

TEST_CASE("web server h2: times::silence, for a client that asks nothing more") {
  check_about(seconds_until_closed({preface() + settings + request("/porch", 1)}, 1_s,
                                   web::times{.silence = 7_s}),
              7);
  CHECK(ends_with_goodbye());
}

TEST_CASE("web server h2: times::head and times::body together, for a request's body") {
  static double answered = 0;
  scene at;
  play<api>(
      at,
      [](scene& on) -> task<void> {
        caller one(on.net);
        (void)co_await one.connect();
        const time::instant begun = on.net.loop().now();
        (void)co_await one.say(preface() + settings +
                               a_frame(frame_type::headers, whole, 1, fields_for("/note", "PUT")));
        (void)co_await one.hear(100_ms); // its settings
        std::string got;
        for (int i = 0; i < 40 && got.empty(); ++i) {
          (void)co_await one.say(a_frame(frame_type::data, 0, 1, "b"));
          got = co_await one.hear(500_ms);
        }
        answered = static_cast<double>((on.net.loop().now() - begun).ns) / 1e9;
        on.got.push_back(got);
        on.stop();
      },
      web::h2{}, web::times{.silence = 9_s, .head = 2_s, .body = 5_s});
  const std::vector<heard_frame> all = frames_in(at.got[0]);
  CHECK_EQ(how_many(all, frame_type::headers), 1u); // 408
  CHECK_EQ(how_many(all, frame_type::rst_stream), 1u);
  CHECK(answered >= 7);
  CHECK(answered < 8.1); // one pause and what hear() waits after it
}

TEST_CASE("web server h2: times::sending, for an answer that no window lets go") {
  scene at;
  play<api>(
      at,
      [](scene& on) -> task<void> {
        caller one(on.net);
        (void)co_await one.connect();
        (void)co_await one.say(preface() + no_window + request("/large", 1));
        on.got.push_back(co_await one.hear(2900_ms));
        on.got.push_back(co_await one.hear(1_s));
        on.stop();
      },
      web::h2{}, web::times{.sending = 3_s});
  CHECK_EQ(how_many(frames_in(at.got[0]), frame_type::headers), 1u);
  CHECK_EQ(how_many(frames_in(at.got[0]), frame_type::rst_stream), 0u);
  CHECK_EQ(how_many(frames_in(at.got[1]), frame_type::rst_stream), 1u);
}

TEST_CASE("web server h2: a request with HEAD that gets no memory is refused without content") {
  struct words {
    std::string_view answer_refusal(const web::refused&) const noexcept { return "our words"; }
  };
  static alloc::arena_memory none{};
  none.take = [](void*, std::size_t, std::size_t) noexcept -> void* { return nullptr; };
  for (const std::string_view method : {"HEAD", "GET"}) {
    script = {{preface() + settings + request("/porch", 1, method)}, 1_s};
    scene at;
    play<api>(at, says_slowly, words{}, web::h2{}, web::arenas_from{none});
    CHECK_EQ(how_many(frames_in(heard), frame_type::headers), 1u);
    CHECK_EQ(has(heard, "our words"), method == "GET");
  }
}

TEST_CASE("web server h2: a handler that fails is a 500, and a line for the user") {
  script = {{preface() + settings + request("/broken", 1)}, 1_s};
  scene at;
  play<api>(at, says_slowly, web::h2{});
  CHECK_EQ(how_many(frames_in(heard), frame_type::headers), 1u);
  CHECK(!has(heard, "timed out"));
  REQUIRE(at.net.told().size() == 2u);
  CHECK_EQ(at.net.told()[1], "GET /broken failed: timed out");
}
