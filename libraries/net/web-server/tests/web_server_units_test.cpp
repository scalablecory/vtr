// What an answer is on its way from the handler to the card, counted: HTTP/2 frames, TLS
// records, TCP segments and how often the card is told. `table` has the numbers of today beside
// those that the write levels (decision 0293) are to reach: a step that gains something changes
// `today`, and its diff says what.
#include "quic_crowd.hpp"
#include "two_machines.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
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

struct one_day { // a net::machine does not know the date
  [[nodiscard]] std::uint64_t unix_ms() const noexcept { return 1'798'675'200'000; }
};

struct world : pair {
  one_day today;
  shop at{.loop = &server.loop()};
  std::string fingerprint;      // of the server's certificate
  std::vector<std::byte> heard; // by the client, without TLS
  bool guest_left = false;      // the client over HTTP/3 has ended
};

task<void> serves(world& on) {
  const auto hears = [&on](std::string_view line) noexcept {
    constexpr std::string_view before = "SHA-256 ";
    if (const auto found = line.find(before); found != std::string_view::npos)
      on.fingerprint = line.substr(found + before.size(), 95);
  };
  co_await web::serve<pages>(on.server, on.at, web::port{443}, web::https{}, web::h2{}, web::h3{},
                             web::tells{hears}, on.stop.token());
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

// Several requests at once on one HTTP/2 connection whose windows never close.
class h2_guest {
  using stream_type = io::legacy_stream<noted_stream>;

public:
  explicit h2_guest(world& on) noexcept : on_(&on) {}
  task<void> connect() {
    stream_.emplace(co_await connects(*on_, "h2"));
    client_.emplace(*stream_, on_->client.loop(), buffers_, config_, stats_);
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
  world* on_;
  alloc::arena_memory memory_;
  paged_buffer_pool<> buffers_{32768};
  http2::client_config config_{
      .protocol = {.initial_window_size = 1u << 24, .connection_window = 1u << 24},
      .read_timeout = 5_min};
  http2::client_stats stats_;
  std::optional<stream_type> stream_;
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
constexpr row h2_large{.today = {63, 51, 145, 145}, .goal = {14, 13, 142, each_batch}};
constexpr row h2_32_at_once{.today = {64, 3, 7, 7}, .goal = {64, 1, 7, 1}};
constexpr row h1_small{.today = {0, 1, 1, 1}, .goal = {0, 1, 1, 1}};
// Told once more than there are segments: the last one is probed for.
constexpr row h1_large{.today = {0, 51, 143, 144}, .goal = {0, 13, 142, each_batch}};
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

// Units of `bytes` whose head of `head` bytes says how long the rest is, at its byte `at`.
std::size_t units_in(std::span<const std::byte> bytes, std::size_t head, std::size_t at,
                     std::size_t length_bytes) {
  std::size_t count = 0;
  while (!bytes.empty()) {
    REQUIRE(bytes.size() >= head);
    std::size_t length = 0;
    for (std::size_t i = 0; i < length_bytes; ++i)
      length = length << 8 | std::to_integer<std::size_t>(bytes[at + i]);
    REQUIRE(bytes.size() >= head + length);
    bytes = bytes.subspan(head + length);
    ++count;
  }
  return count;
}
std::size_t h2_frames(std::span<const std::byte> bytes) { return units_in(bytes, 9, 0, 3); }
std::size_t tls_records(std::span<const std::byte> bytes) { return units_in(bytes, 5, 3, 2); }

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
// One request over HTTP/1.1 and its whole answer.
task<void> gets(world& on, noted_stream& way, buffer_pool& buffers, std::string_view path,
                std::size_t size) {
  const std::string text = "GET " + std::string(path) + " HTTP/1.1\r\nHost: 10.0.0.50\r\n\r\n";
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
    if (head != std::string_view::npos && all.size() >= head + 4 + size) {
      CHECK(all.starts_with("HTTP/1.1 200 "));
      CHECK_EQ(all.size(), head + 4 + size);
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
  h2_guest one(here);
  co_await one.connect();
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
task<void> asks_h1(world& here, std::string_view path, std::size_t size, counted& out) {
  noted_stream way = co_await connects(here, "http/1.1");
  paged_buffer_pool<> buffers(32768);
  co_await gets(here, way, buffers, "/small", small_size);
  co_await here.settle();
  here.forget();
  here.heard.clear();
  co_await gets(here, way, buffers, path, size);
  co_await here.settle();
  out = count_of(here.at_server.sent, 0, path);
}
counted asked_over_h1(std::string_view path, std::size_t size) {
  world here;
  counted out;
  here.run(serves(here), asks_h1(here, path, size, out));
  return out;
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
