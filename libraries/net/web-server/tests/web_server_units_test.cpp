// What an answer is on its way from the handler to the card, counted: HTTP/2 frames, TLS
// records, TCP segments and how often the card is told. `table` has the numbers of today beside
// those that the write levels (decision 0293) are to reach: a step that gains something changes
// `today`, and its diff says what.
#include "quic_crowd.hpp"
#include "two_machines.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>
#include <vtr/arena/arena.hpp>
#include <vtr/http2/client.hpp>
#include <vtr/io/legacy.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/tls/connect.hpp>
#include <vtr/web/h2.hpp>
#include <vtr/web/h3.hpp>
#include <vtr/web/https.hpp>
#include <vtr/web/routes.hpp>
#include <vtr/web/serve.hpp>

using namespace vtr;
using namespace vtr::literals;
using two_machines::pair;
using two_machines::sent_notes;

namespace {

constexpr std::size_t small_size = 200, large_size = 200 * 1024;

// --- the server ------------------------------------------------------------------------------

struct shop {
  exec::executor* loop = nullptr;
  time::instant opens{}; // when all who wait are answered
  const sent_notes* card = nullptr;
  bool gone = false; // the card had the event when the flush behind it said true
  std::string small = std::string(small_size, 's'), large = std::string(large_size, 'l');
};
std::string_view small_page(const shop& at) { return at.small; }
std::string_view large_page(const shop& at) { return at.large; }
web::handler_task<std::string_view> small_later(web::arena&, shop& at) {
  (void)co_await at.loop->sleep_until(at.opens);
  co_return at.small;
}
struct pages : web::routes<web::get<"/small", small_page>, web::get<"/large", large_page>,
                           web::get<"/later", small_later>, web::get<"/porch", small_page>> {
}; // for which a quic_guest asks

// An event to all who listen, in the same moment, and a second later their end.
constexpr std::string_view news = "data:on\n\n";
task<void> tell(web::event_writer& events, shop& at) {
  (void)co_await at.loop->sleep_until(at.opens);
  CHECK(co_await events.send({.data = "on"}));
  (void)co_await at.loop->sleep_for(1_s);
}
// The same by a handler that would compute for long behind it, and flushes first.
task<void> tell_at_once(web::event_writer& events, shop& at) {
  (void)co_await at.loop->sleep_until(at.opens);
  CHECK(co_await events.send({.data = "on"}));
  CHECK(co_await events.flush());
  at.gone = at.card->first.has_value();
  (void)co_await at.loop->sleep_for(1_s);
}
struct told_pages
    : web::routes<pages, web::events<"/news", tell>, web::events<"/news-now", tell_at_once>> {};

struct one_day { // a net::machine does not know the date
  [[nodiscard]] std::uint64_t unix_ms() const noexcept { return 1'798'675'200'000; }
};

struct world : pair {
  one_day today;
  shop at{.loop = &server.loop(), .card = &at_server.sent};
  std::string fingerprint;      // of the server's certificate
  std::vector<std::byte> heard; // by the client, without TLS
  bool guest_left = false;      // the client over HTTP/3 has ended
};

// Takes the server's lines, of which one has the certificate's fingerprint.
struct takes_fingerprint {
  world* on;
  void operator()(std::string_view line) const noexcept {
    constexpr std::string_view before = "SHA-256 ";
    if (const auto found = line.find(before); found != std::string_view::npos)
      on->fingerprint = line.substr(found + before.size(), 95);
  }
};
template <class Pages = pages>
task<void> serves(world& on) {
  const takes_fingerprint hears{&on};
  co_await web::serve<Pages>(on.server, on.at, web::port{443}, web::https{}, web::h2{}, web::h3{},
                             web::tells{hears}, on.stop.token());
}

// How the streams of one connection write: each `pieces` pieces of `piece_size` bytes, one in each
// of so many turns 10 ms apart, all from the same turn on.
enum class writing : std::uint8_t {
  busy_more,       // io::more, and no pause: the next piece as soon as the others had their turn
  busy_write,      // the same with io::write
  all_more,        // each piece with io::more: more comes, and nobody waits for it
  all_write,       // each with io::write
  one_flushes,     // the first stream flushes its fifth piece, and the rest is io::more
  one_goes_quiet,  // io::more, and the first stream pauses for a second after five
  writes_as_quiet, // the same pause, while the others use io::write
};
constexpr std::size_t writers = 8, pieces = 20, piece_size = 50;

// A handler for what web::serve gives a connection of HTTP/2 (web::detail::speaks_many): no page of
// a web::routes has the server's own response_stream and its levels.
struct small_writes {
  web::detail::serving* all;
  world* on;
  writing how;
  std::size_t begun = 0;

  task<void> stream(const http::request_head& head, auto& /*body*/, auto& out) {
    if (head.target == "/small") {
      (void)co_await out.write(std::string_view(on->at.small));
      co_return;
    }
    const bool first = begun++ == 0;
    const bool pauses = how == writing::one_goes_quiet || how == writing::writes_as_quiet;
    const bool busy = how == writing::busy_more || how == writing::busy_write;
    const bool writes = how == writing::all_write || how == writing::busy_write ||
                        (how == writing::writes_as_quiet && !first);
    const io::write_level usual = writes ? io::write : io::more;
    exec::executor& loop = *on->at.loop;
    (void)co_await loop.sleep_until(on->at.opens);
    for (std::size_t i = 0; i < pieces; ++i) {
      const bool flushes = first && i == 4 && how == writing::one_flushes;
      const std::string_view piece = std::string_view(on->at.small).substr(0, piece_size);
      const bool taken = co_await out.write(piece, flushes ? io::flush : usual);
      CHECK(taken);
      if (busy)
        co_await loop.yield();
      else
        (void)co_await loop.sleep_for(first && i == 4 && pauses ? 1_s : 10_ms);
    }
  }
};

// One connection of HTTP/2 with small_writes, over TLS or without it.
template <bool Tls>
task<void> serves_writers(world& on, writing how) {
  using end_type = std::conditional_t<Tls, web::detail::secure_end<web::kept_nowhere>,
                                      web::detail::in_the_clear>;
  const std::conditional_t<Tls, web::https<>, web::detail::not_secured> option{};
  web::detail::speaks_many<end_type> end(option);
  web::detail::serving all(end.with_room(web::limits{}), web::times{}, nullptr);
  small_writes handler{&all, &on, how};
  if constexpr (Tls) {
    static constexpr std::string_view names[] = {"10.0.0.50"};
    co_await end.begin(on.server, names, takes_fingerprint{&on});
  }
  auto listener = on.server.listen({io::ipv6_address::any(), 443});
  auto made = co_await listener.accept(on.stop.token());
  if (!made)
    co_return;
  io::no_delay(*made);
  exec::executor& loop = on.server.loop();
  if constexpr (Tls) {
    const auto line = end.open(std::move(*made));
    auto& state = line->state();
    const bool shaken = co_await state.handshake(on.stop.token());
    if (shaken)
      co_await end.serve_many(io::legacy_stream(state.handle()), loop, handler);
    state.close();
    co_await state.quiesce();
  } else {
    co_await end.serve_many(io::legacy_stream(std::move(*made)), loop, handler);
  }
}

// --- the client ------------------------------------------------------------------------------

// Keeps what the server said.
class noted_stream : public tls::secure_stream<two_machines::machine::stream_type> {
  using below = tls::secure_stream<two_machines::machine::stream_type>;

public:
  noted_stream(below made, std::vector<std::byte>& notes) noexcept
      : below(std::move(made)), notes_(&notes) {}
  auto read(lease room, io::cancel_token stop = {}) {
    const std::size_t before = room.size();
    return noted_read{below::read(std::move(room), stop), before, *notes_};
  }

private:
  template <class Read>
  struct noted_read {
    Read under;
    std::size_t before; // what the buffer held already
    std::vector<std::byte>& notes;
    bool await_ready() { return under.await_ready(); }
    auto await_suspend(std::coroutine_handle<> caller) { return under.await_suspend(caller); }
    io::completion<std::size_t> await_resume() {
      auto got = under.await_resume();
      const auto all = std::as_const(got.buffer).bytes().subspan(before);
      notes.insert(notes.end(), all.begin(), all.end());
      return got;
    }
  };
  template <class Read>
  noted_read(Read, std::size_t, std::vector<std::byte>&) -> noted_read<Read>;

  std::vector<std::byte>* notes_;
};

task<noted_stream> connects(world& on, std::string_view version) {
  auto way = co_await on.client.connect({on.server_address(), 443});
  REQUIRE(way.has_value());
  co_return noted_stream(co_await tls::over(on.client, std::move(*way), "10.0.0.50",
                                            {.exactly = std::string_view(on.fingerprint),
                                             .clock = on.today,
                                             .alpn = std::span(&version, 1)}),
                         on.heard);
}

// Several requests at once on one HTTP/2 connection over `Below` whose windows never close.
template <class Below>
class h2_guest {
  using stream_type = io::legacy_stream<Below>;

public:
  h2_guest(world& on, Below way) : stream_(std::move(way)) {
    client_.emplace(stream_, on.client.loop(), buffers_, config_, stats_);
  }
  // How many were answered in full with `size` bytes.
  task<std::size_t> ask(std::string_view path, std::size_t count, std::size_t size) {
    std::vector<http2::client_request> requests(
        count, {.scheme = "https", .authority = "10.0.0.50", .path = path});
    std::vector<http2::client_response> responses(count);
    std::vector<std::byte> room(count * (size + 1));
    std::vector<std::unique_ptr<alloc::arena>> arenas;
    for (std::size_t i = 0; i < count; ++i) {
      arenas.push_back(std::make_unique<alloc::arena>(memory_));
      responses[i].body_storage = std::span(room).subspan(i * (size + 1), size + 1);
      responses[i].arena = arenas.back().get();
    }
    (void)co_await client_->exchange(requests, responses);
    std::size_t whole = 0;
    for (const auto& one : responses)
      whole += one.status == 200 && one.body_size == size ? 1 : 0;
    co_return whole;
  }
  task<void> close() { co_await client_->close(); }

private:
  alloc::arena_memory memory_;
  paged_buffer_pool<> buffers_{32768};
  http2::client_config config_{
      .protocol = {.initial_window_size = 1u << 24, .connection_window = 1u << 24},
      .read_timeout = 5_min};
  http2::client_stats stats_;
  stream_type stream_;
  std::optional<http2::client<stream_type, exec::executor, http2::connection_storage<100>>> client_;
};

// --- the counts ------------------------------------------------------------------------------

struct units {
  std::size_t frames;   // of HTTP/2; 0 where there are none
  std::size_t records;  // of TLS; 0 where there are none
  std::size_t segments; // of TCP that carry something; for HTTP/3 datagrams
  std::uint64_t told;   // how often the card was told that it has something to send
};
// In place of `told`: as often as there are batches, whose size decision 0293 leaves to the step
// that makes them.
constexpr std::uint64_t each_batch = ~std::uint64_t{0};

struct row {
  units today, goal;
};
// The one table: a step of decision 0293 changes `today`, and is done when it equals `goal`. A
// segment has room for 1,448 bytes, a record for 16,384, a frame for 16,384.
namespace table {
constexpr row h2_small{.today = {2, 1, 1, 1}, .goal = {2, 1, 1, 1}};
constexpr row h2_large{.today = {63, 51, 144, 144}, .goal = {14, 13, 142, each_batch}};
constexpr row h2_32_at_once{.today = {64, 3, 7, 7}, .goal = {64, 1, 7, 1}};
constexpr row h1_small{.today = {0, 1, 1, 1}, .goal = {0, 1, 1, 1}};
constexpr row h1_large{.today = {0, 51, 143, 143}, .goal = {0, 13, 142, each_batch}};
// Requests in one write. Of 16 answers 11 fill the buffer in which they are held, and go with
// io::more in front of the twelfth; the last four leave together.
constexpr row h1_4_in_one{.today = {0, 1, 1, 1}, .goal = {0, 1, 1, 1}};
constexpr row h1_16_in_one{.today = {0, 2, 4, 4}, .goal = {0, 1, 4, 1}};
constexpr row h3_small{.today = {0, 0, 1, 1}, .goal = {0, 0, 1, 1}};
// Writes of 100 bytes, one after the other in one turn.
constexpr row tcp_one{.today = {0, 0, 1, 1}, .goal = {0, 0, 1, 1}};
constexpr row tcp_three{.today = {0, 0, 1, 1}, .goal = {0, 0, 1, 1}};
constexpr row tcp_three_flushed{.today = {0, 0, 3, 3}, .goal = {0, 0, 3, 3}};
constexpr row tls_one{.today = {0, 1, 1, 1}, .goal = {0, 1, 1, 1}};
constexpr row tls_three{.today = {0, 3, 1, 1}, .goal = {0, 3, 1, 1}};
constexpr row tls_three_flushed{.today = {0, 3, 3, 3}, .goal = {0, 3, 3, 3}};
} // namespace table

constexpr std::size_t full_segment = 1448, full_record = 16384, full_frame = 16384;
constexpr std::size_t frame_head = 9, around_record = 5 + 1 + 16; // head, type and tag

constexpr std::size_t how_many(std::size_t bytes, std::size_t each) {
  return (bytes + each - 1) / each;
}

// What came of a case.
struct counted {
  units now{};
  std::size_t plain = 0; // bytes that TLS was given, or TCP where there is no TLS
};

void check(const row& expected, const counted& got) {
  CHECK_EQ(got.now.frames, expected.today.frames);
  CHECK_EQ(got.now.records, expected.today.records);
  CHECK_EQ(got.now.segments, expected.today.segments);
  CHECK_EQ(got.now.told, expected.today.told);
}
// That the goal is what the bytes of `count` answers of `size` bytes need when each unit is full.
void check_goal(const row& expected, const counted& got, std::size_t count, std::size_t size) {
  const units& goal = expected.goal;
  std::size_t plain = got.plain;
  if (goal.frames != 0) {
    CHECK_EQ(goal.frames, count * (1 + how_many(size, full_frame)));
    plain -= (got.now.frames - goal.frames) * frame_head;
  }
  CHECK_EQ(goal.records, how_many(plain, full_record));
  CHECK_EQ(goal.segments, how_many(plain + goal.records * around_record, full_segment));
}

// Units of `bytes` whose head of `head` bytes says how long the rest is, at its byte `at`. `each`
// hears of each, with its head.
template <class Each>
std::size_t units_in(std::span<const std::byte> bytes, std::size_t head, std::size_t at,
                     std::size_t length_bytes, Each each) {
  std::size_t count = 0;
  while (!bytes.empty()) {
    REQUIRE(bytes.size() >= head);
    std::size_t length = 0;
    for (std::size_t i = 0; i < length_bytes; ++i)
      length = length << 8 | std::to_integer<std::size_t>(bytes[at + i]);
    REQUIRE(bytes.size() >= head + length);
    each(bytes.first(head + length));
    bytes = bytes.subspan(head + length);
    ++count;
  }
  return count;
}
constexpr auto nobody = [](std::span<const std::byte>) {};
std::size_t h2_frames(std::span<const std::byte> bytes) {
  return units_in(bytes, frame_head, 0, 3, nobody);
}
std::size_t tls_records(std::span<const std::byte> bytes) {
  return units_in(bytes, 5, 3, 2, nobody);
}

void print(std::string_view what, const units& now, const sent_notes& sent) {
  std::printf("%.*s: %zu frames, %zu records, %zu segments, told %llu;", int(what.size()),
              what.data(), now.frames, now.records, now.segments,
              static_cast<unsigned long long>(now.told));
  for (const std::size_t size : sent.segments)
    std::printf(" %zu", size);
  for (const std::size_t size : sent.datagrams)
    std::printf(" u%zu", size);
  if (sent.repeated != 0)
    std::printf("; %zu repeated", sent.repeated);
  std::printf("\n");
}

// Of what went over TLS.
counted count_of(const sent_notes& sent, std::size_t frames, std::string_view what) {
  const std::size_t records = tls_records(sent.bytes);
  const units now{frames, records, sent.segments.size(), sent.told};
  print(what, now, sent);
  return {now, sent.bytes.size() - records * around_record};
}

task<void> forgets_at(world& on, time::instant when) {
  (void)co_await on.client.loop().sleep_until(when);
  on.forget();
}
// `count` requests over HTTP/1.1 in one write, and all their answers.
task<void> gets(world& on, noted_stream& way, buffer_pool& buffers, std::string_view path,
                std::size_t size, std::size_t count = 1) {
  std::string text;
  for (std::size_t i = 0; i < count; ++i)
    text += "GET " + std::string(path) + " HTTP/1.1\r\nHost: 10.0.0.50\r\n\r\n";
  lease some = buffers.try_acquire();
  REQUIRE(some);
  std::ranges::copy(std::as_bytes(std::span(text)), some.append(text.size()).begin());
  (void)co_await io::write_all(way, std::move(some));
  const std::size_t from = on.heard.size();
  while (true) {
    const auto got = co_await way.read(buffers.try_acquire());
    REQUIRE(got.status.value_or(0) != 0);
    const std::string_view all(reinterpret_cast<const char*>(on.heard.data()) + from,
                               on.heard.size() - from);
    const auto head = all.find("\r\n\r\n");
    if (head != std::string_view::npos && all.size() >= count * (head + 4 + size)) {
      CHECK(all.starts_with("HTTP/1.1 200 "));
      CHECK_EQ(all.size(), count * (head + 4 + size)); // their heads are alike
      co_return;
    }
  }
}
task<void> stays(world& on, lamp_house::quic_guest_over<net::udp6_socket>& guest,
                 net::udp6_socket& socket, io::cancel_token stop) {
  co_await guest.run_at(socket, on.client.loop(), {on.server_address(), 443}, stop);
  on.guest_left = true;
}
// Takes one connection and reads until its end.
task<void> listens(pair& on) {
  paged_buffer_pool<> buffers(2048);
  auto listener = on.server.listen({io::ipv6_address::any(), 443});
  auto made = co_await listener.accept(on.stop.token());
  if (!made)
    co_return;
  while (true) {
    const auto got = co_await made->read(buffers.try_acquire(), on.stop.token());
    if (got.status.value_or(0) == 0)
      co_return;
  }
}

// Every case has asked for one small answer before what it counts, so that the handshake and what
// a connection says once are over.
task<void> asks_h2(world& here, std::string_view path, std::size_t count, std::size_t size,
                   counted& out) {
  noted_stream way = co_await connects(here, "h2");
  h2_guest one(here, std::move(way));
  CHECK_EQ(co_await one.ask("/small", 1, small_size), 1u);
  co_await here.settle();
  here.forget();
  here.heard.clear();
  here.at.opens = here.server.loop().now() + 1_s;
  if (path == "/later") // half a second before, the requests are acknowledged
    here.client.loop().spawn(forgets_at(here, here.at.opens - 500_ms));
  CHECK_EQ(co_await one.ask(path, count, size), count);
  co_await here.settle();
  out = count_of(here.at_server.sent, h2_frames(here.heard), path);
  co_await one.close();
}
counted asked_over_h2(std::string_view path, std::size_t count, std::size_t size) {
  world here;
  counted out;
  here.run(serves(here), asks_h2(here, path, count, size, out));
  return out;
}
task<void> asks_h1(world& here, std::string_view path, std::size_t size, std::size_t count,
                   counted& out) {
  noted_stream way = co_await connects(here, "http/1.1");
  paged_buffer_pool<> buffers(32768);
  co_await gets(here, way, buffers, "/small", small_size);
  co_await here.settle();
  here.forget();
  here.heard.clear();
  co_await gets(here, way, buffers, path, size, count);
  co_await here.settle();
  out = count_of(here.at_server.sent, 0, path);
  std::printf("  %zu on the wire\n", here.at_server.sent.on_wire);
}
counted asked_over_h1(std::string_view path, std::size_t size, std::size_t count = 1) {
  world here;
  counted out;
  here.run(serves(here), asks_h1(here, path, size, count, out));
  return out;
}
// A request for /small and one for /later in one write: how long after the write the first byte
// of an answer comes, when /later waits for a second.
task<void> asks_behind(world& here, time::duration& first) {
  noted_stream way = co_await connects(here, "http/1.1");
  paged_buffer_pool<> buffers(32768);
  co_await gets(here, way, buffers, "/small", small_size);
  co_await here.settle();
  const time::instant asked = here.client.loop().now();
  here.at.opens = asked + 1_s;
  constexpr std::string_view text = "GET /small HTTP/1.1\r\nHost: 10.0.0.50\r\n\r\n"
                                    "GET /later HTTP/1.1\r\nHost: 10.0.0.50\r\n\r\n";
  lease some = buffers.try_acquire();
  REQUIRE(some);
  std::ranges::copy(std::as_bytes(std::span(text)), some.append(text.size()).begin());
  (void)co_await io::write_all(way, std::move(some));
  (void)co_await way.read(buffers.try_acquire());
  first = here.client.loop().now() - asked;
}
task<void> asks_h3(world& here, counted& out) {
  lamp_house::quic_crowd in{{}};
  lamp_house::quic_guest_over<net::udp6_socket> guest(in);
  auto socket = here.client.tcp_ip().udp6_bind(0);
  io::cancel_source enough;
  guest.ask();
  here.client.loop().spawn(stays(here, guest, socket, enough.token()));
  co_await here.settle();
  here.forget();
  guest.ask();
  co_await here.settle();
  CHECK_EQ(guest.answered(), 2u);
  const sent_notes& sent = here.at_server.sent;
  out.now = {0, 0, sent.datagrams.size(), sent.told};
  print("h3", out.now, sent);
  enough.request_cancel();
  while (!here.guest_left)
    co_await here.settle();
}
counted asked_over_h3() {
  world here;
  counted out;
  here.run(serves(here), asks_h3(here, out));
  return out;
}

// --- one event to many listeners -------------------------------------------------------------

struct told {
  units now{};           // of the event alone: neither the heads of the streams nor their ends
  time::duration took{}; // from the moment of the event until the card has the first of it
  bool gone = false;     // shop::gone
};
// Writes down what goes at `opens`.
task<void> watches(world& here, std::string_view what, told& out) {
  exec::executor& loop = here.client.loop();
  const time::instant opens = here.at.opens;
  const sent_notes& sent = here.at_server.sent;
  (void)co_await loop.sleep_until(opens - 1_s);
  here.forget();
  here.heard.clear();
  (void)co_await loop.sleep_until(opens + 500_ms);
  REQUIRE(sent.first.has_value());
  out.took = *sent.first - opens;
  const bool secure = !here.heard.empty();
  out.now = {secure ? h2_frames(here.heard) : 0, secure ? tls_records(sent.bytes) : 0,
             sent.segments.size() + sent.datagrams.size(), sent.told};
  print(what, out.now, sent);
}
task<void> hears_h2(world& here, std::string_view path, std::size_t count, told& out) {
  h2_guest one(here, co_await connects(here, "h2"));
  here.at.opens = here.server.loop().now() + 5_s;
  here.client.loop().spawn(watches(here, "news over HTTP/2", out));
  CHECK_EQ(co_await one.ask(path, count, news.size()), count);
  co_await one.close();
}
task<void> hears_h3(world& here, std::string_view path, told& out) {
  lamp_house::quic_crowd in{{}};
  lamp_house::quic_guest_over<net::udp6_socket> guest(in);
  auto socket = here.client.tcp_ip().udp6_bind(0);
  io::cancel_source enough;
  here.at.opens = here.server.loop().now() + 5_s;
  guest.ask(path);
  here.client.loop().spawn(stays(here, guest, socket, enough.token()));
  co_await watches(here, "news over HTTP/3", out);
  (void)co_await here.client.loop().sleep_for(5_s);
  CHECK_EQ(guest.app.requests.front().response_body, news);
  enough.request_cancel();
  while (!here.guest_left)
    co_await here.settle();
}
// A connection of its own over HTTP/1.1, until the server has sent the end.
task<void> hears_h1(world& here, std::string_view path, std::size_t& whole) {
  paged_buffer_pool<> buffers(4096);
  auto way = co_await here.client.connect({here.server_address(), 443});
  REQUIRE(way.has_value());
  const std::string text = "GET " + std::string(path) + " HTTP/1.1\r\nHost: x\r\n\r\n";
  lease some = buffers.try_acquire();
  REQUIRE(some);
  std::ranges::copy(std::as_bytes(std::span(text)), some.append(text.size()).begin());
  (void)co_await io::write_all(*way, std::move(some));
  std::string all;
  while (!all.ends_with("\r\n0\r\n\r\n")) {
    const auto got = co_await way->read(buffers.try_acquire());
    REQUIRE(got.status.value_or(0) != 0);
    all.append(reinterpret_cast<const char*>(got.buffer.bytes().data()), got.buffer.size());
  }
  whole += all.contains("\r\n\r\n9\r\n" + std::string(news) + "\r\n") ? 1 : 0;
}
task<void> hear_h1(world& here, std::string_view path, std::size_t count, told& out) {
  here.at.opens = here.server.loop().now() + 5_s;
  std::size_t whole = 0;
  for (std::size_t i = 0; i < count; ++i) { // no more at once than a listener holds
    here.client.loop().spawn(hears_h1(here, path, whole));
    (void)co_await here.client.loop().sleep_for(10_ms);
  }
  co_await watches(here, "news over HTTP/1.1", out);
  (void)co_await here.client.loop().sleep_for(5_s);
  CHECK_EQ(whole, count);
}
task<void> serves_h1(world& on) {
  co_await web::serve<told_pages>(on.server, on.at, web::port{443}, on.stop.token());
}
told over_h1(std::string_view path, std::size_t count) {
  world here;
  told out;
  here.run(serves_h1(here), hear_h1(here, path, count, out));
  out.gone = here.at.gone;
  return out;
}
told over_h2(std::string_view path, std::size_t count) {
  world here;
  told out;
  here.run(serves<told_pages>(here), hears_h2(here, path, count, out));
  out.gone = here.at.gone;
  return out;
}
told over_h3(std::string_view path) {
  world here;
  told out;
  here.run(serves<told_pages>(here), hears_h3(here, path, out));
  out.gone = here.at.gone;
  return out;
}

// `count` writes of 100 bytes in one turn, from the client's machine to a program that only
// listens.
template <class Stream>
task<void> writes(Stream& to, std::size_t count, io::write_mode how) {
  paged_buffer_pool<> buffers(2048);
  // The beginning of a request, which gets no answer.
  const std::string text = "GET /small HTTP/1.1\r\nHost: x\r\nPadding: " + std::string(1000, 'p');
  for (std::size_t i = 0; i < count; ++i) {
    lease some = buffers.try_acquire();
    REQUIRE(some);
    std::ranges::copy(std::as_bytes(std::span(text)).subspan(100 * i, 100),
                      some.append(100).begin());
    const auto wrote = co_await to.write(std::move(some), {}, how);
    CHECK_EQ(wrote.status.value_or(0), 100u);
  }
}
task<void> writes_tcp(world& here, std::size_t count, io::write_mode how, counted& out) {
  auto way = co_await here.client.connect({here.server_address(), 443});
  REQUIRE(way.has_value());
  co_await here.settle();
  here.forget();
  co_await writes(*way, count, how);
  co_await here.settle();
  const sent_notes& sent = here.at_client.sent;
  out = {{0, 0, sent.segments.size(), sent.told}, sent.bytes.size()};
  print("tcp", out.now, sent);
}
counted wrote_to_tcp(std::size_t count, io::write_mode how) {
  world here;
  counted out;
  here.run(listens(here), writes_tcp(here, count, how, out));
  CHECK_EQ(out.plain, count * 100);
  return out;
}
task<void> writes_tls(world& here, std::size_t count, io::write_mode how, counted& out) {
  noted_stream way = co_await connects(here, "http/1.1");
  co_await here.settle();
  here.forget();
  co_await writes(way, count, how);
  co_await here.settle();
  out = count_of(here.at_client.sent, 0, "tls");
}
counted wrote_to_tls(std::size_t count, io::write_mode how) {
  world here;
  counted out;
  here.run(serves(here), writes_tls(here, count, how, out));
  CHECK_EQ(out.plain, count * 100);
  return out;
}

// What came of small_writes.
struct writers_counted {
  units now{};
  std::size_t probes = 0;  // `told` of a segment a second time (sent_notes::repeated): no loss
  std::size_t cut = 0;     // segments that end inside a TLS record
  std::size_t on_wire = 0; // bytes, with every head, for the 8,000 that the handlers wrote
  // The pieces that reached HTTP/2 from the response writers, by what each DATA frame carries: a
  // piece this small is one frame, and an answer's end without bytes a frame of none.
  std::size_t handed = 0, smallest = 0, largest = 0;
};
// The numbers of today: {frames, records, segments, told}, probes, cut, on_wire, handed, smallest,
// largest.
namespace streams_table {
// With io::more and a pause, eight streams take a segment for each turn, as with io::write. The
// owner's rules ask for that (decision 0293, item 12): a connection that has nothing else to send
// sends what it has, so that a handler which writes an event and waits for the next, with the
// default level, reaches its client. Bytes kept until each answer's end took 6 segments.
constexpr writers_counted tls_more{{176, 21, 21, 23}, 2, 0, 11656, 168, 0, 50};
constexpr writers_counted tls_write{{176, 21, 21, 23}, 2, 0, 11656, 168, 0, 50};
constexpr writers_counted tls_one_flushes{{176, 21, 21, 23}, 2, 0, 11656, 168, 0, 50};
// The stream that paused writes its last fifteen pieces alone.
constexpr writers_counted tls_one_quiet{{176, 37, 37, 39}, 2, 0, 13064, 168, 0, 50};
constexpr writers_counted tls_quiet_among_writes{{176, 37, 37, 39}, 2, 0, 13064, 168, 0, 50};
// Without a pause, so each round of the ready tasks brings more: with io::more the rounds go
// together (decision 0293, item 12). Eight streams bring 472 bytes in each, and a packet is cut
// short twice: after the 17 rounds that wait at most, and at the end. With 64 only the last is.
constexpr writers_counted busy_8_more{{176, 4, 8, 8}, 0, 6, 10424, 168, 0, 50};
constexpr writers_counted busy_8_write{{176, 21, 21, 22}, 1, 0, 11656, 168, 0, 50};
constexpr writers_counted busy_64_more{{450, 18, 49, 49}, 0, 48, 73472, 386, 50, 750};
constexpr writers_counted busy_64_write{{1408, 22, 60, 61}, 1, 47, 82908, 1344, 0, 50};
constexpr writers_counted clear_more{{176, 0, 21, 23}, 2, 0, 11194, 168, 0, 50};
constexpr writers_counted clear_write{{176, 0, 21, 23}, 2, 0, 11194, 168, 0, 50};
constexpr writers_counted clear_one_flushes{{176, 0, 21, 23}, 2, 0, 11194, 168, 0, 50};
constexpr writers_counted clear_one_quiet{{176, 0, 37, 39}, 2, 0, 12250, 168, 0, 50};
constexpr writers_counted clear_quiet_among_writes{{176, 0, 37, 39}, 2, 0, 12250, 168, 0, 50};
} // namespace streams_table
template <bool Tls>
writers_counted count_of_writers(const world& here, std::size_t streams) {
  const sent_notes& sent = here.at_server.sent;
  writers_counted out{
      .probes = sent.repeated, .on_wire = sent.on_wire, .smallest = ~std::size_t{0}};
  std::size_t all = 0, place = 0;
  const std::size_t frames = units_in(Tls ? std::span(here.heard) : std::span(sent.bytes),
                                      frame_head, 0, 3, [&](std::span<const std::byte> frame) {
                                        if (std::to_integer<int>(frame[3]) != 0)
                                          return; // no DATA
                                        const std::size_t size = frame.size() - frame_head;
                                        all += size;
                                        ++out.handed;
                                        out.smallest = std::min(out.smallest, size);
                                        out.largest = std::max(out.largest, size);
                                      });
  CHECK_EQ(all, streams * pieces * piece_size);
  out.now = {frames, 0, sent.segments.size(), sent.told};
  if constexpr (Tls) {
    std::vector<std::size_t> ends; // of records, in the server's bytes
    out.now.records =
        units_in(std::span(sent.bytes), 5, 3, 2, [&](std::span<const std::byte> record) {
          ends.push_back((ends.empty() ? 0 : ends.back()) + record.size());
        });
    for (const std::size_t size : sent.segments)
      out.cut += std::ranges::binary_search(ends, place += size) ? 0 : 1;
  }
  print("writers", out.now, sent);
  std::printf("  %zu cut, %zu on the wire, %zu pieces of %zu to %zu\n", out.cut, out.on_wire,
              out.handed, out.smallest, out.largest);
  return out;
}
template <bool Tls, class Below>
task<void> asks_writers_on(world& here, Below way, std::size_t streams, writers_counted& out) {
  h2_guest one(here, std::move(way));
  CHECK_EQ(co_await one.ask("/small", 1, small_size), 1u);
  co_await here.settle();
  here.heard.clear();
  here.at.opens = here.server.loop().now() + 1_s;
  here.client.loop().spawn(forgets_at(here, here.at.opens - 500_ms));
  CHECK_EQ(co_await one.ask("/writes", streams, pieces * piece_size), streams);
  co_await here.settle();
  out = count_of_writers<Tls>(here, streams);
  co_await one.close();
}
template <bool Tls>
task<void> asks_writers(world& here, std::size_t streams, writers_counted& out) {
  if constexpr (Tls) {
    noted_stream way = co_await connects(here, "h2");
    co_await asks_writers_on<true>(here, std::move(way), streams, out);
  } else {
    auto way = co_await here.client.connect({here.server_address(), 443});
    REQUIRE(way.has_value());
    co_await asks_writers_on<false>(here, std::move(*way), streams, out);
  }
}
template <bool Tls>
writers_counted wrote_at_once(writing how, std::size_t streams = writers) {
  world here;
  writers_counted out;
  here.run(serves_writers<Tls>(here, how), asks_writers<Tls>(here, streams, out));
  return out;
}
void check(const writers_counted& expected, const writers_counted& got) {
  check(row{.today = expected.now, .goal = {}}, counted{got.now, 0});
  CHECK_EQ(got.probes, expected.probes);
  CHECK_EQ(got.cut, expected.cut);
  CHECK_EQ(got.on_wire, expected.on_wire);
  CHECK_EQ(got.handed, expected.handed);
  CHECK_EQ(got.smallest, expected.smallest);
  CHECK_EQ(got.largest, expected.largest);
}

// Three segments at once, of which the second is lost: the server answers the first and closes
// with the third unread. `heard` is what it sent.
task<void> says_nonsense(world& here, std::string_view first, std::vector<std::byte>& heard) {
  auto way = co_await here.client.connect({here.server_address(), 443});
  REQUIRE(way.has_value());
  co_await here.settle();
  here.forget();
  here.at_client.sent.loses = 2;
  paged_buffer_pool<> buffers(2048);
  for (const std::string_view part : {first, first, first}) {
    lease some = buffers.try_acquire();
    REQUIRE(some);
    std::ranges::copy(std::as_bytes(std::span(part)), some.append(part.size()).begin());
    CHECK_EQ((co_await way->write(std::move(some), {}, io::flush)).status.value_or(0), part.size());
  }
  co_await here.settle();
  heard = here.at_server.sent.bytes;
}
std::vector<std::byte> answer_to_nonsense(std::string_view first) {
  world here;
  std::vector<std::byte> heard;
  here.run(serves(here), says_nonsense(here, first, heard));
  return heard;
}

} // namespace

TEST_CASE("web server units: why a connection ends is said also with input unread") {
  // A handshake's record whose message is a ServerHello: a fatal alert.
  const auto alert =
      answer_to_nonsense(std::string_view("\x16\x03\x01\x00\x04\x02\x00\x00\x00", 9));
  REQUIRE(alert.size() >= 7u);
  CHECK_EQ(std::to_integer<int>(alert[0]), 21);
  CHECK_EQ(std::to_integer<int>(alert[5]), 2);
  // A browser that speaks HTTP to the port of HTTPS.
  const auto told = answer_to_nonsense("GET / HTTP/1.1\r\nHost: 10.0.0.50\r\n\r\n");
  CHECK(std::string_view(reinterpret_cast<const char*>(told.data()), told.size())
            .starts_with("HTTP/1.1 "));
}
TEST_CASE("web server units: an answer of 200 bytes over HTTP/2") {
  const counted got = asked_over_h2("/small", 1, small_size);
  check(table::h2_small, got);
  check_goal(table::h2_small, got, 1, small_size);
}
TEST_CASE("web server units: an answer of 200 KiB over HTTP/2") {
  const counted got = asked_over_h2("/large", 1, large_size);
  check(table::h2_large, got);
  check_goal(table::h2_large, got, 1, large_size);
}
TEST_CASE("web server units: 32 answers of 200 bytes, ready at once, on one HTTP/2 connection") {
  const counted got = asked_over_h2("/later", 32, small_size);
  check(table::h2_32_at_once, got);
  check_goal(table::h2_32_at_once, got, 32, small_size);
}
TEST_CASE("web server units: an answer of 200 bytes over HTTP/1.1") {
  const counted got = asked_over_h1("/small", small_size);
  check(table::h1_small, got);
  check_goal(table::h1_small, got, 1, small_size);
}
TEST_CASE("web server units: an answer of 200 KiB over HTTP/1.1") {
  const counted got = asked_over_h1("/large", large_size);
  check(table::h1_large, got);
  check_goal(table::h1_large, got, 1, large_size);
}
TEST_CASE("web server units: answers of 200 bytes to requests in one write over HTTP/1.1") {
  check(table::h1_small, asked_over_h1("/small", small_size, 1));
  check(table::h1_4_in_one, asked_over_h1("/small", small_size, 4));
  check(table::h1_16_in_one, asked_over_h1("/small", small_size, 16));
}
TEST_CASE("web server units: a ready answer doesn't wait for the next request's handler over "
          "HTTP/1.1") {
  world here;
  time::duration first{};
  here.run(serves(here), asks_behind(here, first));
  CHECK(first < 1_ms); // decision 0293, item 12
}
TEST_CASE("web server units: an answer of 200 bytes over HTTP/3") {
  check(table::h3_small, asked_over_h3());
}
TEST_CASE("web server units: writes of 100 bytes in one turn to TCP") {
  check(table::tcp_one, wrote_to_tcp(1, io::write));
  check(table::tcp_three, wrote_to_tcp(3, io::write));
  check(table::tcp_three_flushed, wrote_to_tcp(3, io::flush));
}
TEST_CASE("web server units: writes of 100 bytes in one turn through TLS") {
  check(table::tls_one, wrote_to_tls(1, io::write));
  check(table::tls_three, wrote_to_tls(3, io::write));
  check(table::tls_three_flushed, wrote_to_tls(3, io::flush));
}
TEST_CASE("web server units: eight streams of one HTTP/2 connection that write 50 bytes in each "
          "of twenty turns, over TLS") {
  check(streams_table::tls_more, wrote_at_once<true>(writing::all_more));
  check(streams_table::tls_write, wrote_at_once<true>(writing::all_write));
  check(streams_table::tls_one_flushes, wrote_at_once<true>(writing::one_flushes));
  check(streams_table::tls_one_quiet, wrote_at_once<true>(writing::one_goes_quiet));
  check(streams_table::tls_quiet_among_writes, wrote_at_once<true>(writing::writes_as_quiet));
}
TEST_CASE("web server units: eight and 64 streams of one HTTP/2 connection that write 50 bytes "
          "twenty times without a pause, over TLS") {
  check(streams_table::busy_8_more, wrote_at_once<true>(writing::busy_more));
  check(streams_table::busy_8_write, wrote_at_once<true>(writing::busy_write));
  check(streams_table::busy_64_more, wrote_at_once<true>(writing::busy_more, 64));
  check(streams_table::busy_64_write, wrote_at_once<true>(writing::busy_write, 64));
}
TEST_CASE("web server units: eight streams of one HTTP/2 connection that write 50 bytes in each "
          "of twenty turns, without TLS") {
  check(streams_table::clear_more, wrote_at_once<false>(writing::all_more));
  check(streams_table::clear_write, wrote_at_once<false>(writing::all_write));
  check(streams_table::clear_one_flushes, wrote_at_once<false>(writing::one_flushes));
  check(streams_table::clear_one_quiet, wrote_at_once<false>(writing::one_goes_quiet));
  check(streams_table::clear_quiet_among_writes, wrote_at_once<false>(writing::writes_as_quiet));
}
TEST_CASE("web server units: an event to one listener leaves in the moment in which it is sent") {
  for (const told& got : {over_h1("/news", 1), over_h2("/news", 1), over_h3("/news")}) {
    CHECK_EQ(got.now.segments, 1u);
    CHECK_EQ(got.took.ns, 0);
  }
}
TEST_CASE("web server units: an event to a hundred listeners on one HTTP/2 connection shares two "
          "packets") {
  const told got = over_h2("/news", 100);
  CHECK_EQ(got.now.frames, 100u);
  CHECK_EQ(got.now.records, 2u); // a machine's loop looks at its card behind each 64 tasks
  CHECK_EQ(got.now.segments, 2u);
  CHECK_EQ(got.took.ns, 0);
}
TEST_CASE("web server units: an event to a hundred connections of HTTP/1.1 leaves in one moment") {
  const told got = over_h1("/news", 100);
  CHECK(got.now.told >= 100u); // and each connection's probe
  CHECK_EQ(got.took.ns, 0);
}
TEST_CASE("web server units: an event that is flushed has left when the flush says so") {
  CHECK(over_h1("/news-now", 1).gone);
  CHECK(over_h2("/news-now", 1).gone);
  CHECK(over_h3("/news-now").gone);
}
