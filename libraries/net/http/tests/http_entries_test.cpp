// Field entries and per-request arenas (parser.hpp, "Field entries"; server.hpp,
// `default_arenas` and request::arena): the head and trailer budgets count the bytes and an
// entry per field; an arena that cannot hold a message refuses it at every allocation
// site; the server takes each request's arena from the composition's source and gives it
// back when the request ends, unless the handler takes it; both clients put a response's
// head and trailers in the caller's arena; and the read buffer holds bytes only, so
// reads go to its end.
#include "http_fixture.hpp"
#include <memory>
#include <stdexcept>
#include <string>
#include <vtr/allocators/testing/arenas.hpp>
#include <vtr/http/client.hpp>
#include <vtr/http/parser.hpp>
#include <vtr/http/pipeline.hpp>
#include <vtr/http/testing/entries.hpp>
#include <vtr/io/legacy.hpp>
#include <vtr/io/testing/scripted_stream.hpp>
#include <vtr/sync/sync.hpp>
#include <vtr/testing/testing.hpp>

using http::head_state;

namespace {
http::testing::entries<> entries; // each parse's arena (it starts empty for each)

// 33 bytes and two fields: 97 bytes of budget with their entries.
constexpr std::string_view two_fields = "GET / HTTP/1.1\r\nHost: a\r\nX: 1\r\n\r\n";
constexpr std::size_t two_fields_budget = two_fields.size() + 2 * http::field_entry_bytes;

head_state parse_request(std::string_view text, std::uint32_t max_head, http::request_head& out,
                         alloc::arena_ref arena, std::uint16_t* out_status = nullptr) {
  http::head_parser p;
  const head_state st = p.feed({text.data(), text.size()}, {.max_head = max_head}, out, arena);
  if (out_status)
    *out_status = st == head_state::failed ? p.error().status : 0;
  return st;
}
} // namespace

TEST_CASE("http: the head budget counts the head's bytes and an entry per field") {
  static_assert(two_fields_budget == 97);
  http::request_head h;
  std::uint16_t status = 0;
  REQUIRE(parse_request(two_fields, two_fields_budget, h, entries) == head_state::complete);
  CHECK_EQ(h.field_count, 2u);
  CHECK(h.find("x") == "1");
  CHECK(parse_request(two_fields, two_fields_budget - 1, h, entries, &status) ==
        head_state::failed);
  CHECK_EQ(status, 431u);
  // The response parser counts the same way (a response it refuses is the client's 502).
  const std::string_view response = "HTTP/1.1 200 OK\r\nA: 1\r\nB: 2\r\n\r\n";
  const std::uint32_t response_budget =
      static_cast<std::uint32_t>(response.size() + 2 * http::field_entry_bytes);
  for (const std::uint32_t budget : {response_budget, response_budget - 1}) {
    http::response_parser rp;
    http::response_head rh;
    const head_state st =
        rp.feed({response.data(), response.size()}, {.max_head = budget}, false, rh, entries);
    CHECK(st == (budget == response_budget ? head_state::complete : head_state::failed));
    if (st == head_state::failed)
      CHECK_EQ(rp.error().status, 502u);
  }
  // Trailers count against max_trailer the same way: 14 bytes and two fields.
  const std::string_view trailers = "T: 1\r\nU: 2\r\n\r\n";
  const std::uint32_t trailer_budget =
      static_cast<std::uint32_t>(trailers.size() + 2 * http::field_entry_bytes);
  http::parse_error e;
  CHECK(http::parse_trailers(trailers, {.max_trailer = trailer_budget}, h, entries, e));
  CHECK_EQ(h.trailer_count, 2u);
  CHECK(!http::parse_trailers(trailers, {.max_trailer = trailer_budget - 1}, h, entries, e));
  CHECK_EQ(e.status, 431u);
}

TEST_CASE("http: a head whose entries the arena cannot hold is refused, not truncated") {
  alignas(http::field) std::byte room[2 * sizeof(http::field)];
  http::request_head h;
  std::uint16_t status = 0;
  alloc::span_arena one({room, sizeof(http::field)});
  CHECK(parse_request(two_fields, 8192, h, one, &status) == head_state::failed);
  CHECK_EQ(status, 431u);
  alloc::span_arena two(room);
  REQUIRE(parse_request(two_fields, 8192, h, two, &status) == head_state::complete);
  CHECK_EQ(h.field_count, 2u);
  CHECK(h.fields == reinterpret_cast<const http::field*>(room));
  // The trailers' entries come from the arena too.
  alignas(http::field) std::byte trailer_room[sizeof(http::field)];
  alloc::span_arena trailers(trailer_room);
  http::parse_error e;
  CHECK(!http::parse_trailers("T: 1\r\nU: 2\r\n\r\n", {}, h, trailers, e));
  CHECK_EQ(e.status, 431u);
  http::response_head rh;
  alloc::span_arena response_trailers(trailer_room);
  CHECK(!http::parse_response_trailers("T: 1\r\nU: 2\r\n\r\n", {}, rh, response_trailers, e));
  CHECK_EQ(e.status, 502u);
}

namespace {
// Four arenas of 12 KiB that count what they lend and get back, fail the k-th allocation
// of each loan and poison what comes back (vtr/allocators/testing/arenas.hpp).
using test_arenas = alloc::testing::test_arenas<>;
using test_arena = test_arenas::arena_type;
static_assert(alloc::arena_source<test_arenas>);

// Serves one connection with `source` lending the arenas, sends `text` and collects the
// reply.
template <class F, class S>
task<void> exchange_with(F& f, S& source, std::string text, std::string* reply) {
  auto [client, server] = sim::legacy::make_stream_pair(f.b);
  f.ex.spawn(http::serve_connection(std::move(server), f.ex, f.conn_pool, f.resp_pool, f.h, f.cfg,
                                    f.stats, f.stop.token(), vtr::default_frames, source));
  co_await send_text(client, f.client_pool.try_acquire(), text);
  (void)client.shutdown_write();
  co_await read_all(f, client, reply);
}

// What a handler kept of a request past the connection.
struct kept {
  alloc::owned_arena arena;
  http::request_head head;
};

// /keep takes the request's arena with its head; /early takes it and gives it back at
// once, then tries to allocate from the request's arena again; /alloc allocates from it.
// Every reply ends with "ok".
struct arena_handler {
  kept* keep = nullptr;
  test_arenas* source = nullptr;
  void operator()(const http::request& rq, http::response& rs) {
    if (rq.path() == "/keep") {
      keep->arena = rq.take_arena();
      keep->head = rq.head;
    } else if (rq.path() == "/early") {
      alloc::owned_arena taken = rq.take_arena();
      taken.release();
      rs.write(rq.arena().allocate(8, 8) ? "allocated " : "none ");
    } else if (rq.path() == "/alloc") {
      void* p = rq.arena().allocate(64, 8);
      rs.write(p && source->holds(p) ? "in " : "out ");
    }
    rs.write("ok");
  }
};

constexpr std::string_view kept_request = "POST /keep HTTP/1.1\r\nHost: a\r\nX-Keep: yes\r\n"
                                          "Transfer-Encoding: chunked\r\n\r\n"
                                          "3\r\nabc\r\n0\r\nT-Sum: 7\r\n\r\n";
constexpr std::string_view next_request = "GET /next HTTP/1.1\r\nHost: a\r\n\r\n";
} // namespace

TEST_CASE("http: each request's head and trailers are in the arena its source lends, given "
          "back when the request ends") {
  fixture_t<arena_handler> f;
  auto source = std::make_unique<test_arenas>();
  f.h.source = source.get();
  std::string reply;
  REQUIRE(f.run(exchange_with(
      f, *source, "GET /alloc HTTP/1.1\r\nHost: a\r\n\r\n" + std::string(next_request), &reply)));
  CHECK_EQ(count(reply, "HTTP/1.1 200 OK"), 2u);
  CHECK(reply.find("in ok") != std::string::npos); // the handler's allocation came from it
  CHECK_EQ(source->lent, 2u);
  CHECK_EQ(source->returned, 2u);
  CHECK_EQ(source->stray, 0u);
}

TEST_CASE("http: a request's arena goes back before the next request on the connection takes "
          "one") {
  fixture_t<arena_handler> f;
  auto source = std::make_unique<test_arenas>();
  source->at_once = 1;
  f.h.source = source.get();
  std::string reply;
  REQUIRE(f.run(
      exchange_with(f, *source, std::string(next_request) + std::string(next_request), &reply)));
  CHECK_EQ(count(reply, "HTTP/1.1 200 OK"), 2u);
  CHECK_EQ(f.stats.no_arena, 0u);
}

TEST_CASE("http: an arena the handler takes outlives its connection, and the head in it stays "
          "valid") {
  fixture_t<arena_handler> f;
  auto source = std::make_unique<test_arenas>();
  kept k;
  f.h.keep = &k;
  std::string reply;
  REQUIRE(f.run(
      exchange_with(f, *source, std::string(kept_request) + std::string(next_request), &reply)));
  CHECK_EQ(count(reply, "HTTP/1.1 200 OK"), 2u);
  REQUIRE(f.run_until([&] { return f.ex.stats().live_tasks == 0; }, seconds(60)));
  // The connection and its buffers are gone; the next request's arena went back.
  CHECK_EQ(source->lent, 2u);
  CHECK_EQ(source->returned, 1u);
  REQUIRE(bool(k.arena));
  CHECK(source->holds(k.head.method.data()));
  CHECK(source->holds(k.head.fields));
  CHECK(k.head.method == "POST");
  CHECK(k.head.find("x-keep") == "yes");
  CHECK(k.head.find_trailer("t-sum") == "7");
  k.arena.release();
  CHECK_EQ(source->returned, 2u);
  CHECK_EQ(source->stray, 0u);
}

TEST_CASE("http: an arena the handler gives back early is not used by the request again") {
  fixture_t<arena_handler> f;
  auto source = std::make_unique<test_arenas>();
  std::string reply;
  REQUIRE(
      f.run(exchange_with(f, *source,
                          "POST /early HTTP/1.1\r\nHost: a\r\nTransfer-Encoding: chunked\r\n\r\n"
                          "1\r\nx\r\n0\r\nT: 1\r\n\r\n" +
                              std::string(next_request),
                          &reply)));
  CHECK_EQ(count(reply, "HTTP/1.1 200 OK"), 2u);
  CHECK(reply.find("none ok") != std::string::npos); // taken: nothing more from it
  CHECK_EQ(source->lent, 2u);                        // the next request has its own
  CHECK_EQ(source->returned, 2u);                    // each once
  CHECK_EQ(source->stray, 0u);
}

namespace {
// An application exception that points into the request's arena; its destructor records
// how many arenas had gone back when it ran.
struct arena_failure : std::exception {
  const char* text;
  test_arenas* source;
  int* released_at_destroy;
  arena_failure(const char* in_arena, test_arenas* from, int* out_released) noexcept
      : text(in_arena), source(from), released_at_destroy(out_released) {}
  arena_failure(const arena_failure&) = default;
  ~arena_failure() override { *released_at_destroy = static_cast<int>(source->returned); }
  [[nodiscard]] const char* what() const noexcept override { return text; }
};

// Copies a message into the request's arena and throws an arena_failure pointing at it;
// on_failure reads the message there.
struct arena_thrower {
  test_arenas* source = nullptr;
  int released_at_destroy = -1, released_at_failure = -1;
  std::string seen;
  void operator()(const http::request& rq, http::response& rs) {
    (void)rs;
    auto* text = static_cast<char*>(rq.arena().allocate(16, 1));
    std::memcpy(text, "in the arena", 13);
    throw arena_failure(text, source, &released_at_destroy);
  }
  void on_failure(const http::request_head& head, const std::exception* what) noexcept {
    (void)head;
    released_at_failure = static_cast<int>(source->returned);
    seen = what ? what->what() : "";
  }
};
} // namespace

TEST_CASE("http: a request's arena goes back only after the catch: on_failure reads the "
          "arena and the exception is destroyed before it is released") {
  fixture_t<arena_thrower> f;
  auto source = std::make_unique<test_arenas>();
  f.h.source = source.get();
  std::string reply;
  REQUIRE(f.run(exchange_with(f, *source, std::string(next_request), &reply)));
  CHECK_EQ(count(reply, "HTTP/1.1 500 Internal Server Error"), 1u);
  CHECK(f.h.seen == "in the arena");
  CHECK_EQ(f.h.released_at_failure, 0);
  CHECK_EQ(f.h.released_at_destroy, 0);
  CHECK_EQ(source->returned, 1u);
  CHECK_EQ(source->stray, 0u);
}

namespace {
// Reads the whole body (trailers included), then answers "ok", or nothing when the body
// failed (the connection answers it). /alloc allocates from body.arena(). /keep asks
// for the arena into `keep` before reading, and keeps the head once the body ended;
// /early asks and returns without reading; /throw asks and throws.
struct streaming_arena_handler {
  test_arenas* source = nullptr;
  kept* keep = nullptr;
  bool taken_at_end = false;  // /keep: `keep` held the arena once the body ended
  bool left_after_end = true; // /keep: body.arena() still allocated after the body ended
  template <class Body, class Out>
  task<void> stream(const http::request_head& h, Body& body, Out& out) {
    if (h.target == "/alloc") {
      void* p = body.arena().allocate(64, 8);
      (void)co_await out.write(p && source->holds(p) ? "in " : "out ");
    }
    if (keep && (h.target == "/keep" || h.target == "/early" || h.target == "/throw")) {
      body.take_arena(keep->arena);
      if (h.target == "/early")
        co_return;
      if (h.target == "/throw")
        throw std::runtime_error("after asking for the arena");
    }
    for (;;) {
      auto piece = co_await body.read();
      if (!piece)
        co_return;
      if (piece->empty())
        break;
    }
    if (keep && h.target == "/keep") {
      taken_at_end = bool(keep->arena);
      left_after_end = body.arena().allocate(8, 8) != nullptr;
      keep->head = h;
    }
    (void)co_await out.write(body.trailers().size() == 1 ? "ok" : "no trailer");
  }
};

// Serves `text` to a streaming_arena_handler keeping into `k`; the reply in `reply`.
void stream_keeping(test_arenas& source, kept& k, std::string_view text, std::string* reply,
                    streaming_arena_handler* out_handler = nullptr) {
  fixture_t<streaming_arena_handler> f;
  f.h.source = &source;
  f.h.keep = &k;
  REQUIRE(f.run(exchange_with(f, source, std::string(text), reply)));
  REQUIRE(f.run_until([&] { return f.ex.stats().live_tasks == 0; }, seconds(60)));
  if (out_handler)
    *out_handler = f.h;
}
} // namespace

TEST_CASE("http: a full arena at each allocation site of a request is answered 431") {
  // The allocations, in order: the head's copy, its entries, the trailers' copy, theirs.
  for (int site = 1; site <= 5; ++site) {
    fixture_t<arena_handler> f;
    auto source = std::make_unique<test_arenas>();
    source->fail_at = site;
    std::string reply;
    REQUIRE(
        f.run(exchange_with(f, *source, std::string(kept_request).replace(6, 4, "full"), &reply)));
    if (site <= 4) {
      CHECK_EQ(count(reply, "HTTP/1.1 431"), 1u);
      CHECK_EQ(f.stats.bad_requests, 1u);
    } else {
      CHECK_EQ(count(reply, "HTTP/1.1 200 OK"), 1u);
    }
    CHECK_EQ(source->returned, source->lent);
  }
  // A streaming request's trailers: the body fails before the response started, and a
  // take_arena() the handler asked for takes nothing.
  for (unsigned site = 3; site <= 4; ++site) {
    auto source = std::make_unique<test_arenas>();
    source->fail_at = site;
    kept k;
    std::string reply;
    stream_keeping(*source, k, kept_request, &reply);
    CHECK_EQ(count(reply, "HTTP/1.1 431"), 1u);
    CHECK(!k.arena);
    CHECK_EQ(source->returned, 1u);
  }
}

TEST_CASE("http: a streaming handler's take_arena takes effect at the body's end, with the "
          "trailers in the taken arena") {
  auto source = std::make_unique<test_arenas>();
  kept k;
  std::string reply;
  streaming_arena_handler seen;
  stream_keeping(*source, k, std::string(kept_request) + std::string(next_request), &reply, &seen);
  CHECK_EQ(count(reply, "HTTP/1.1 200 OK"), 2u);
  CHECK(seen.taken_at_end);
  CHECK(!seen.left_after_end); // body.arena() gives nothing once taken
  // The connection is gone; the next request's arena went back, this one is held.
  CHECK_EQ(source->lent, 2u);
  CHECK_EQ(source->returned, 1u);
  REQUIRE(bool(k.arena));
  CHECK(source->holds(k.head.fields));
  CHECK(source->holds(k.head.trailers().data()));
  CHECK(k.head.find("x-keep") == "yes");
  CHECK(k.head.find_trailer("t-sum") == "7");
  CHECK(k.arena.allocate(8, 8) != nullptr);
  k.arena.release();
  CHECK_EQ(source->returned, 2u);
  CHECK_EQ(source->stray, 0u);
}

TEST_CASE("http: a streaming take_arena of a request without a body takes at once, and of a "
          "Content-Length body at its end") {
  for (const char* request : {"GET /keep HTTP/1.1\r\nHost: a\r\nX-Keep: yes\r\n\r\n",
                              "POST /keep HTTP/1.1\r\nHost: a\r\nX-Keep: yes\r\n"
                              "Content-Length: 3\r\n\r\nabc"}) {
    auto source = std::make_unique<test_arenas>();
    kept k;
    std::string reply;
    streaming_arena_handler seen;
    stream_keeping(*source, k, request, &reply, &seen);
    CHECK_EQ(count(reply, "HTTP/1.1 200 OK"), 1u);
    CHECK(seen.taken_at_end);
    REQUIRE(bool(k.arena));
    CHECK(k.head.find("x-keep") == "yes");
    CHECK_EQ(source->returned, 0u);
    k.arena.release();
    CHECK_EQ(source->returned, 1u);
  }
}

TEST_CASE("http: a streaming handler that returns or throws before the body's end takes "
          "nothing") {
  for (const char* path : {"/early", "/throw"}) {
    auto source = std::make_unique<test_arenas>();
    kept k;
    std::string reply;
    std::string request = std::string(kept_request).replace(5, 5, path);
    stream_keeping(*source, k, request + std::string(next_request), &reply);
    CHECK(!k.arena);
    // The rest of the body was drained with the arena still the connection's, and both
    // requests' arenas went back.
    const bool threw = std::string_view(path) == "/throw";
    CHECK_EQ(count(reply, "HTTP/1.1 500"), threw ? 1u : 0u);
    CHECK_EQ(count(reply, "HTTP/1.1 200 OK"), threw ? 1u : 2u);
    CHECK_EQ(source->returned, source->lent);
    CHECK_EQ(source->stray, 0u);
  }
}

TEST_CASE("http: a streaming handler allocates from the request's arena") {
  fixture_t<streaming_arena_handler> f;
  auto source = std::make_unique<test_arenas>();
  f.h.source = source.get();
  std::string reply;
  REQUIRE(
      f.run(exchange_with(f, *source,
                          "POST /alloc HTTP/1.1\r\nHost: a\r\nTransfer-Encoding: chunked\r\n\r\n"
                          "0\r\nT: 1\r\n\r\n",
                          &reply)));
  CHECK(reply.find("in ok") != std::string::npos);
  CHECK_EQ(source->returned, 1u);
}

TEST_CASE("http: the default arenas keep handler_room for the handler beyond the head and "
          "trailer budgets") {
  const http::limits lim{.max_head = 1000, .max_trailer = 500, .handler_room = 300};
  http::default_arenas arenas(lim);
  CHECK_EQ(arenas.bytes(), 1000u + 500u + 300u + http::default_arenas::arena_slack);
  CHECK_EQ(http::default_arenas(http::limits{}).bytes(),
           std::size_t{8192} + 4096 + 1024 + http::default_arenas::arena_slack);
  // A head and trailers at their budgets leave the handler its room.
  alloc::span_arena* arena = arenas.acquire();
  REQUIRE(arena != nullptr);
  REQUIRE(arena->allocate(lim.max_head + lim.max_trailer, 16) != nullptr);
  CHECK(arena->allocate(lim.handler_room, 1) != nullptr);
  arenas.release(arena);
}

TEST_CASE("http: a request the arena source has no arena for is answered 503") {
  fixture_t<arena_handler> f;
  auto source = std::make_unique<test_arenas>();
  source->none = true;
  std::string reply;
  REQUIRE(f.run(exchange_with(f, *source, std::string(next_request), &reply)));
  CHECK_EQ(count(reply, "HTTP/1.1 503"), 1u);
  CHECK_EQ(f.stats.no_arena, 1u);
}

namespace {
// Answers with the body's size and the value of every X- field, in order.
struct fields_handler {
  void operator()(const http::request& rq, http::response& rs) {
    rs.write(rq.target());
    rs.write(" ");
    rs.write_number(rq.body.size());
    rs.write(" ");
    rs.write({reinterpret_cast<const char*>(rq.body.data()), rq.body.size()});
    for (const http::field& f : rq.head.all_fields())
      if (f.name.starts_with("X-")) {
        rs.write(" ");
        rs.write(f.value);
      }
    rs.write("\n");
  }
};

// A request with `fields` X- fields valued 0, 1, ...
std::string request(std::string_view target, int fields, std::string_view body = {}) {
  std::string r = "POST " + std::string(target) + " HTTP/1.1\r\nHost: a\r\n";
  for (int i = 0; i < fields; ++i)
    r += "X-F" + std::to_string(i) + ": " + std::to_string(i) + "\r\n";
  return r + "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n" + std::string(body);
}

constexpr std::size_t send_piece = 4096; // the client pool's buffer: one write each

// As exchange (http_fixture.hpp), in writes of a whole connection buffer (16 KiB, from the
// server's pool), so one server read can take as much as its buffer holds.
template <class F>
task<void> exchange_whole(F& f, std::string text, std::string* reply) {
  auto [client, server] = sim::legacy::make_stream_pair(f.b);
  f.ex.spawn(http::serve_connection(std::move(server), f.ex, f.conn_pool, f.resp_pool, f.h, f.cfg,
                                    f.stats, f.stop.token()));
  for (std::size_t at = 0; at < text.size(); at += 16384)
    co_await send_text(client, f.conn_pool.try_acquire(), std::string_view(text).substr(at, 16384));
  (void)client.shutdown_write();
  co_await read_all(f, client, reply);
}

std::string expected(std::string_view target, int fields, std::string_view body = {}) {
  std::string r = std::string(target) + " " + std::to_string(body.size()) + " " + std::string(body);
  for (int i = 0; i < fields; ++i)
    r += " " + std::to_string(i);
  return r + "\n";
}
} // namespace

TEST_CASE("http: the body and the next requests behind a head stay intact") {
  fixture_t<fields_handler> f;
  const std::string body(3000, 'b');
  std::string reply;
  REQUIRE(f.run(
      exchange(f, request("/a", 40, body) + request("/b", 3) + request("/c", 0, "x"), &reply)));
  CHECK_EQ(count(reply, "HTTP/1.1 200 OK"), 3u);
  CHECK(reply.find(expected("/a", 40, body)) != std::string::npos);
  CHECK(reply.find(expected("/b", 3)) != std::string::npos);
  CHECK(reply.find(expected("/c", 0, "x")) != std::string::npos);
}

TEST_CASE("http: pipelined requests read to the buffer's end are each served whole") {
  // 40 requests of about 800 bytes in 16 KiB writes: 32 KB, twice the connection buffer.
  fixture_t<fields_handler> f;
  std::string all, want;
  for (int i = 0; i < 40; ++i) {
    const std::string target = "/" + std::to_string(i);
    all += request(target, 20, std::string(500, 'p'));
    want += expected(target, 20, std::string(500, 'p'));
  }
  std::string reply;
  REQUIRE(f.run(exchange_whole(f, all, &reply)));
  CHECK_EQ(count(reply, "HTTP/1.1 200 OK"), 40u);
  CHECK_EQ(count(reply, "HTTP/1.1 431"), 0u);
  std::string bodies;
  for (std::size_t at = reply.find("\r\n\r\n"); at != std::string::npos;
       at = reply.find("\r\n\r\n", at + 4)) {
    const std::size_t end = reply.find('\n', at + 4);
    bodies += reply.substr(at + 4, end - at - 3);
  }
  CHECK(bodies == want);
}

TEST_CASE("http: a buffered chunked body may fill the connection buffer behind its head") {
  // 15 KB decoded in a 16 KiB buffer: the head's entries are in the arena, so no room
  // behind the head is kept back.
  fixture_t<fields_handler> f;
  f.cfg.limits.max_body = 1 << 20;
  const std::string piece(1000, 'c');
  std::string chunked = "POST /big HTTP/1.1\r\nHost: a\r\nTransfer-Encoding: chunked\r\n\r\n";
  for (int i = 0; i < 15; ++i)
    chunked += "3e8\r\n" + piece + "\r\n";
  chunked += "0\r\n\r\n";
  std::string reply;
  REQUIRE(f.run(exchange(f, chunked + request("/next", 30), &reply, send_piece)));
  CHECK_EQ(count(reply, "HTTP/1.1 200 OK"), 2u);
  CHECK(reply.find("/big 15000 ") != std::string::npos);
  CHECK(reply.find(expected("/next", 30)) != std::string::npos);
}

// --- clients ------------------------------------------------------------------------------

namespace {
using client_t = http::client<sim::legacy::stream, exec::executor>;

struct client_outcome {
  bool received = false, read = false;
  http::response_head head; // a copy: its fields point into the caller's arena
};

// A client sends GET / and the "server" end answers `reply` in one write; the client
// receives into `arena` and reads to the end. The client and its buffers are gone when
// this returns.
template <class F>
task<void> client_exchange(F& f, std::string reply, alloc::arena_ref arena, client_outcome* out) {
  auto [cs, ss] = sim::legacy::make_stream_pair(f.b);
  {
    http::client_config cfg;
    http::client_stats stats;
    client_t c(cs, f.ex, f.client_pool, cfg, stats);
    REQUIRE(c.begin("GET", "/", "h"));
    REQUIRE(co_await c.finish());
    auto rq = co_await ss.read(f.conn_pool.try_acquire());
    REQUIRE(rq.status.has_value());
    co_await send_text(ss, f.conn_pool.try_acquire(), reply);
    auto h = co_await c.receive(arena);
    if (!h)
      co_return;
    out->received = true;
    for (;;) {
      auto p = co_await c.read();
      if (!p)
        co_return;
      if (p->empty())
        break;
    }
    out->read = true;
    out->head = **h;
  }
}

constexpr std::string_view chunked_reply = "HTTP/1.1 200 OK\r\nX-A: one\r\n"
                                           "Transfer-Encoding: chunked\r\n\r\n"
                                           "3\r\nabc\r\n0\r\nX-Sum: 9\r\n\r\n";
} // namespace

TEST_CASE("http client: a response's fields and trailers stay valid in the caller's arena") {
  fixture_t<fields_handler> f;
  auto source = std::make_unique<test_arenas>();
  test_arena* arena = source->acquire();
  client_outcome o;
  REQUIRE(f.run(client_exchange(f, std::string(chunked_reply), *arena, &o)));
  REQUIRE(o.read);
  // The client, its read buffer and its trailer buffer are gone.
  CHECK(arena->holds(o.head.fields));
  CHECK(arena->holds(o.head.reason.data()));
  CHECK(o.head.find("x-a") == "one");
  CHECK(o.head.find_trailer("x-sum") == "9");
}

TEST_CASE("http client: a full arena at each allocation site fails the response") {
  // The allocations, in order: the head's copy, its entries, the trailers' copy, theirs.
  for (int site = 1; site <= 5; ++site) {
    fixture_t<fields_handler> f;
    auto source = std::make_unique<test_arenas>();
    source->fail_at = site;
    test_arena* arena = source->acquire();
    client_outcome o;
    REQUIRE(f.run(client_exchange(f, std::string(chunked_reply), *arena, &o)));
    CHECK_EQ(o.received, site > 2);
    CHECK_EQ(o.read, site > 4);
  }
}

TEST_CASE("http client: a response head of most of the read buffer is read") {
  // 3 KB of fields in the client's 4 KiB buffer: nothing behind the head is kept back.
  fixture_t<fields_handler> f;
  std::string reply =
      "HTTP/1.1 200 OK\r\nContent-Length: 2\r\nX-Big: " + std::string(3000, 'v') + "\r\n\r\nhi";
  client_outcome o;
  REQUIRE(f.run(client_exchange(f, reply, entries, &o)));
  CHECK(o.read);
  CHECK_EQ(o.head.find("x-big").size(), 3000u);
}

namespace {
using scripted_t = io::legacy_stream<io::testing::scripted_stream<false, 32768>>;
using pipeline_t = http::pipelined_client<scripted_t, exec::executor, sync::wait_list>;

// What run_pipelined saw.
struct pipelined_run {
  int status = 0;
  bool read = false; // the body read to its end
  std::string body, trailer;
};

task<void> pipelined_get(pipeline_t& c, alloc::arena_ref arena, pipelined_run* out) {
  auto r = co_await c.begin("GET", "/", "h");
  if (!r || !co_await r->finish())
    co_return;
  auto h = co_await r->receive(arena);
  if (!h)
    co_return;
  out->status = (*h)->status;
  for (;;) {
    auto p = co_await r->read();
    if (!p)
      co_return;
    if (p->empty())
      break;
    out->body.append(reinterpret_cast<const char*>(p->data()), p->size());
  }
  out->read = true;
  out->trailer = std::string((*h)->find_trailer("x-sum"));
}
// Runs one pipelined GET answered by `reply`, all of it there at once.
pipelined_run run_pipelined(std::string reply, alloc::arena_ref arena) {
  sim::world w;
  sim::virtual_clock clock(w);
  exec::executor ex{clock_ref(clock)};
  fixed_buffer_pool<4096, 8> pool;
  http::pipeline_config cfg;
  http::pipeline_stats stats;
  scripted_t s;
  pipeline_t c(s, ex, ex, pool, cfg, stats);
  pipelined_run out;
  ex.spawn(pipelined_get(c, arena, &out));
  s.feed(reply);
  for (int i = 0; i < 1000; ++i) {
    if (s.pending_writes())
      s.complete_write();
    (void)ex.run_ready(64);
    (void)s.poll();
  }
  return out;
}
} // namespace

TEST_CASE("http pipeline: a response read ahead to the buffer's end is read whole") {
  // The whole response is there at once: a read fills the 4 KiB buffer to its end.
  std::string reply = "HTTP/1.1 200 OK\r\nContent-Length: 3500\r\n";
  for (int i = 0; i < 30; ++i)
    reply += "X-F" + std::to_string(i) + ": v\r\n";
  const pipelined_run r = run_pipelined(reply + "\r\n" + std::string(3500, 'b'), entries);
  CHECK_EQ(r.status, 200);
  CHECK(r.read);
  CHECK_EQ(r.body.size(), 3500u);
}

TEST_CASE("http pipeline: a full arena at each allocation site fails the response") {
  for (int site = 1; site <= 5; ++site) {
    auto source = std::make_unique<test_arenas>();
    source->fail_at = site;
    const pipelined_run r = run_pipelined(std::string(chunked_reply), *source->acquire());
    CHECK_EQ(r.status, site > 2 ? 200 : 0);
    CHECK_EQ(r.read, site > 4);
    CHECK_EQ(r.trailer, std::string(site > 4 ? "9" : ""));
  }
}
