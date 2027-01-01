// Field entries and per-request arenas (parser.hpp, "Field entries"; server.hpp,
// request::arena): the head and trailer budgets count the bytes and an entry per field; an
// arena that cannot hold a message refuses it at every allocation site; each request's
// arena draws from the composition's memory, a refusal answered 503 (behind a held
// response, with the response pool empty, in the connection buffer), and goes back when
// the request ends, unless the handler takes it; both clients put a response's head and
// trailers in the caller's arena; and the read buffer holds bytes only, so reads go to its
// end.
#include "http_fixture.hpp"
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>
#include <vtr/arena/testing/memory.hpp>
#include <vtr/arena/testing/room.hpp>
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
                         alloc::arena& arena, std::uint16_t* out_status = nullptr) {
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
  // Arenas over a room alone: they draw on no memory past it.
  alloc::testing::room_for<2 * sizeof(http::field)> room;
  http::request_head h;
  std::uint16_t status = 0;
  alloc::arena one({room.bytes.data(), alloc::arena::header_bytes + sizeof(http::field)});
  CHECK(parse_request(two_fields, 8192, h, one, &status) == head_state::failed);
  CHECK_EQ(status, 431u);
  alloc::arena two(room.bytes);
  REQUIRE(parse_request(two_fields, 8192, h, two, &status) == head_state::complete);
  CHECK_EQ(h.field_count, 2u);
  CHECK(h.fields ==
        reinterpret_cast<const http::field*>(room.bytes.data() + alloc::arena::header_bytes));
  // The trailers' entries come from the arena too.
  alloc::testing::room_for<sizeof(http::field)> trailer_room;
  alloc::arena trailers(trailer_room.bytes);
  http::parse_error e;
  CHECK(!http::parse_trailers("T: 1\r\nU: 2\r\n\r\n", {}, h, trailers, e));
  CHECK_EQ(e.status, 431u);
  http::response_head rh;
  alloc::arena response_trailers(trailer_room.bytes);
  CHECK(!http::parse_response_trailers("T: 1\r\nU: 2\r\n\r\n", {}, rh, response_trailers, e));
  CHECK_EQ(e.status, 502u);
}

namespace {
// What each request's arena draws from (vtr/arena/testing/memory.hpp): with no pages, every
// allocation is a block of its own from a heap that counts what it hands out and gets
// back, fails the k-th take and poisons what comes back.
using alloc::testing::test_memory;

// Serves one connection with every request's arena over `memory`, sends `text` and
// collects the reply.
template <class F>
task<void> exchange_with(F& f, test_memory& memory, std::string text, std::string* reply) {
  auto [client, server] = sim::legacy::make_stream_pair(f.b);
  f.ex.spawn(http::serve_connection(std::move(server), f.ex, f.conn_pool, f.resp_pool, f.h, f.cfg,
                                    f.stats, f.stop.token(), vtr::default_frames, memory.memory()));
  co_await send_text(client, f.client_pool.try_acquire(), text);
  (void)client.shutdown_write();
  co_await read_all(f, client, reply);
}

// What a handler kept of a request past the connection: an arena over the request's
// memory, which takes the request's.
struct kept {
  explicit kept(test_memory& memory) noexcept : arena(memory) {}
  alloc::arena arena;
  http::request_head head;
};

// /keep takes the request's arena with its head; /early takes it into a local, released at
// once, then allocates from the request's arena again; /alloc allocates from it. Every
// reply ends with "ok".
struct arena_handler {
  kept* keep = nullptr;
  test_memory* memory = nullptr;
  void operator()(const http::request& rq, http::response& rs) {
    if (rq.path() == "/keep") {
      rq.take_arena(keep->arena);
      keep->head = rq.head;
    } else if (rq.path() == "/early") {
      alloc::arena taken(*rq.arena().memory());
      rq.take_arena(taken);
      taken.release();
      rs.write(rq.arena().allocate(8, 8) ? "allocated " : "none ");
    } else if (rq.path() == "/alloc") {
      const std::size_t before = memory->takes;
      void* p = rq.arena().allocate(64, 8);
      rs.write(p && memory->takes == before + 1 ? "in " : "out ");
    }
    rs.write("ok");
  }
};

constexpr std::string_view kept_request = "POST /keep HTTP/1.1\r\nHost: a\r\nX-Keep: yes\r\n"
                                          "Transfer-Encoding: chunked\r\n\r\n"
                                          "3\r\nabc\r\n0\r\nT-Sum: 7\r\n\r\n";
constexpr std::string_view next_request = "GET /next HTTP/1.1\r\nHost: a\r\n\r\n";
} // namespace

TEST_CASE("http: each request's head and trailers are in its arena over the composition's "
          "memory, given back when the request ends") {
  fixture_t<arena_handler> f;
  test_memory memory;
  f.h.memory = &memory;
  std::string reply;
  REQUIRE(f.run(exchange_with(
      f, memory, "GET /alloc HTTP/1.1\r\nHost: a\r\n\r\n" + std::string(next_request), &reply)));
  CHECK_EQ(count(reply, "HTTP/1.1 200 OK"), 2u);
  CHECK(reply.find("in ok") != std::string::npos); // the handler's allocation came from it
  CHECK_EQ(memory.memory().stats.arenas, 2u);      // released twice, a request each
  CHECK(memory.takes > 2u);
  CHECK_EQ(memory.gives, memory.takes);
  CHECK_EQ(memory.live, 0u);
}

TEST_CASE("http: a request's arena goes back before the next request on the connection takes "
          "one") {
  // Heap pages of 4 KiB: each request holds one, and a take while one is out is refused.
  fixture_t<arena_handler> f;
  test_memory memory(nullptr, 4096);
  memory.max_live = 1;
  std::string reply;
  REQUIRE(f.run(
      exchange_with(f, memory, std::string(next_request) + std::string(next_request), &reply)));
  CHECK_EQ(count(reply, "HTTP/1.1 200 OK"), 2u);
  CHECK_EQ(f.stats.arena_refusals, 0u);
  CHECK_EQ(memory.takes, 2u);
  CHECK_EQ(memory.refused, 0u);
}

TEST_CASE("http: an arena the handler takes outlives its connection, and the head in it stays "
          "valid") {
  fixture_t<arena_handler> f;
  test_memory memory;
  kept k(memory);
  f.h.keep = &k;
  std::string reply;
  REQUIRE(f.run(
      exchange_with(f, memory, std::string(kept_request) + std::string(next_request), &reply)));
  CHECK_EQ(count(reply, "HTTP/1.1 200 OK"), 2u);
  REQUIRE(f.run_until([&] { return f.ex.stats().live_tasks == 0; }, seconds(60)));
  // The connection and its buffers are gone, and the next request's arena went back: what
  // is still out is the taken arena's, the head's copy, entries and trailers.
  CHECK(memory.live >= 4u);
  CHECK_EQ(memory.live_bytes, k.arena.held());
  CHECK(k.head.method == "POST");
  CHECK(k.head.find("x-keep") == "yes");
  CHECK(k.head.find_trailer("t-sum") == "7");
  k.arena.release();
  CHECK_EQ(memory.live, 0u);
  CHECK_EQ(memory.gives, memory.takes);
}

TEST_CASE("http: an arena the handler takes and releases early goes back once, and the request "
          "allocates anew") {
  fixture_t<arena_handler> f;
  test_memory memory;
  std::string reply;
  REQUIRE(
      f.run(exchange_with(f, memory,
                          "POST /early HTTP/1.1\r\nHost: a\r\nTransfer-Encoding: chunked\r\n\r\n"
                          "1\r\nx\r\n0\r\nT: 1\r\n\r\n" +
                              std::string(next_request),
                          &reply)));
  CHECK_EQ(count(reply, "HTTP/1.1 200 OK"), 2u);
  CHECK(reply.find("allocated ok") != std::string::npos); // from a block of its own
  // The taken arena, then the request's new block at its end, then the next request's.
  CHECK_EQ(memory.memory().stats.arenas, 3u);
  CHECK_EQ(memory.gives, memory.takes); // each block once
  CHECK_EQ(memory.live, 0u);
}

TEST_CASE("http: a HEAD request whose handler frees the arena it took is answered without a "
          "body") {
  // The method is read before the handler runs: after it, the head's bytes are gone (the
  // test memory overwrites a block given back).
  fixture_t<arena_handler> f;
  test_memory memory;
  std::string reply;
  REQUIRE(f.run(exchange_with(
      f, memory, "HEAD /early HTTP/1.1\r\nHost: a\r\n\r\n" + std::string(next_request), &reply)));
  CHECK_EQ(count(reply, "HTTP/1.1 200 OK"), 2u);
  CHECK_EQ(count(reply, "allocated ok"), 0u); // the HEAD's body, not sent
  CHECK_EQ(count(reply, "ok"), 1u);           // the next request's
}

namespace {
// An application exception that points into the request's arena; its destructor records
// how many blocks had gone back when it ran.
struct arena_failure : std::exception {
  const char* text;
  test_memory* memory;
  int* released_at_destroy;
  arena_failure(const char* in_arena, test_memory* from, int* out_released) noexcept
      : text(in_arena), memory(from), released_at_destroy(out_released) {}
  arena_failure(const arena_failure&) = default;
  ~arena_failure() override { *released_at_destroy = static_cast<int>(memory->gives); }
  [[nodiscard]] const char* what() const noexcept override { return text; }
};

// Copies a message into the request's arena and throws an arena_failure pointing at it;
// on_failure reads the message there, and the head's target. /taken takes the arena into
// a local, which the throw's unwinding frees, head and all.
struct arena_thrower {
  test_memory* memory = nullptr;
  int released_at_destroy = -1, released_at_failure = -1;
  std::string seen, target;
  void operator()(const http::request& rq, http::response& rs) {
    (void)rs;
    if (rq.path() == "/taken" || rq.path() == "/taken-then-allocated") {
      alloc::arena local(*rq.arena().memory());
      rq.take_arena(local);
      if (rq.path() == "/taken-then-allocated") // the request's arena holds a block again
        (void)rq.arena().allocate(8, 8);
      throw std::runtime_error("taken");
    }
    auto* text = static_cast<char*>(rq.arena().allocate(16, 1));
    std::memcpy(text, "in the arena", 13);
    throw arena_failure(text, memory, &released_at_destroy);
  }
  void on_failure(const http::request_head& head, const std::exception* what) noexcept {
    released_at_failure = static_cast<int>(memory->gives);
    seen = what ? what->what() : "";
    target = head.target;
  }
};
} // namespace

TEST_CASE("http: a handler that took the arena and threw gives on_failure an empty head") {
  fixture_t<arena_thrower> f;
  test_memory memory;
  f.h.memory = &memory;
  std::string reply;
  REQUIRE(f.run(exchange_with(f, memory, "GET /taken HTTP/1.1\r\nHost: a\r\n\r\n", &reply)));
  CHECK_EQ(count(reply, "HTTP/1.1 500 Internal Server Error"), 1u);
  CHECK(f.h.seen == "taken");
  CHECK(f.h.target.empty()); // the head's bytes went with the arena the unwinding freed
  CHECK_EQ(memory.gives, memory.takes);
}

TEST_CASE("http: a handler that took the arena, allocated from the request's again and threw "
          "gives on_failure an empty head") {
  // The allocation after the take leaves the request's arena holding a block: the take, not
  // what the arena holds, tells failed_head the head's bytes are gone.
  fixture_t<arena_thrower> f;
  test_memory memory;
  f.h.memory = &memory;
  std::string reply;
  REQUIRE(f.run(
      exchange_with(f, memory, "GET /taken-then-allocated HTTP/1.1\r\nHost: a\r\n\r\n", &reply)));
  CHECK_EQ(count(reply, "HTTP/1.1 500 Internal Server Error"), 1u);
  CHECK(f.h.seen == "taken");
  CHECK(f.h.target.empty());
  CHECK_EQ(memory.gives, memory.takes);
}

TEST_CASE("http: a take is the request's own: the next request's failure gives on_failure its "
          "head") {
  fixture_t<arena_thrower> f;
  test_memory memory;
  f.h.memory = &memory;
  std::string reply;
  REQUIRE(f.run(exchange_with(
      f, memory, "GET /taken HTTP/1.1\r\nHost: a\r\n\r\n" + std::string(next_request), &reply)));
  CHECK_EQ(count(reply, "HTTP/1.1 500 Internal Server Error"), 2u);
  CHECK(f.h.target == "/next");
}

TEST_CASE("http: a request's arena goes back only after the catch: on_failure reads the "
          "arena and the exception is destroyed before it is released") {
  fixture_t<arena_thrower> f;
  test_memory memory;
  f.h.memory = &memory;
  std::string reply;
  REQUIRE(f.run(exchange_with(f, memory, std::string(next_request), &reply)));
  CHECK_EQ(count(reply, "HTTP/1.1 500 Internal Server Error"), 1u);
  CHECK(f.h.seen == "in the arena");
  CHECK_EQ(f.h.released_at_failure, 0);
  CHECK_EQ(f.h.released_at_destroy, 0);
  CHECK_EQ(memory.memory().stats.arenas, 1u);
  CHECK_EQ(memory.gives, memory.takes);
}

namespace {
// Reads the whole body (trailers included), then answers "ok", or nothing when the body
// failed (the connection answers it). /alloc allocates from body.arena(). /keep asks
// for the arena into `keep` before reading, and keeps the head once the body ended;
// /early asks and returns without reading; /throw asks and throws. /local-throw and
// /local-late-throw take the arena into a local (at once, and at the body's end), allocate
// from body.arena() again and throw: the unwinding frees the head.
struct streaming_arena_handler {
  test_memory* memory = nullptr;
  kept* keep = nullptr;
  bool taken_at_end = false;    // /keep: `keep` held the arena once the body ended
  bool apart_after_end = false; // /keep: body.arena() allocated, outside `keep`, after the end
  std::string failed_target = "none"; // the target on_failure saw
  template <class Body, class Out>
  task<void> stream(const http::request_head& h, Body& body, Out& out) {
    if (h.target == "/local-throw" || h.target == "/local-late-throw") {
      alloc::arena local(*body.arena().memory());
      body.take_arena(local);
      for (;;) { // a body of none takes at once; else at its end
        auto piece = co_await body.read();
        if (!piece || piece->empty())
          break;
      }
      (void)body.arena().allocate(8, 8); // the request's arena holds a block again
      throw std::runtime_error("taken");
    }
    if (h.target == "/alloc") {
      const std::size_t before = memory->takes;
      void* p = body.arena().allocate(64, 8);
      (void)co_await out.write(p && memory->takes == before + 1 ? "in " : "out ");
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
      const std::size_t held = keep->arena.held();
      taken_at_end = held != 0;
      apart_after_end = body.arena().allocate(8, 8) != nullptr && keep->arena.held() == held;
      keep->head = h;
    }
    (void)co_await out.write(body.trailers().size() == 1 ? "ok" : "no trailer");
  }
  void on_failure(const http::request_head& head, const std::exception*) noexcept {
    failed_target = head.target;
  }
};

// streaming_arena_handler answering its failures: failure_response records the target it
// saw and answers "page".
struct streaming_arena_answerer : streaming_arena_handler {
  std::string answered_target = "none";
  void failure_response(const http::request_head& head, const std::exception*,
                        http::response& rs) noexcept {
    answered_target = head.target;
    (void)rs.write("page");
  }
};

// Serves `text` to a streaming_arena_handler keeping into `k`; the reply in `reply`.
void stream_keeping(test_memory& memory, kept& k, std::string_view text, std::string* reply,
                    streaming_arena_handler* out_handler = nullptr) {
  fixture_t<streaming_arena_handler> f;
  f.h.memory = &memory;
  f.h.keep = &k;
  REQUIRE(f.run(exchange_with(f, memory, std::string(text), reply)));
  REQUIRE(f.run_until([&] { return f.ex.stats().live_tasks == 0; }, seconds(60)));
  if (out_handler)
    *out_handler = f.h;
}
} // namespace

TEST_CASE("http: a refusal of the arena's memory at each allocation site of a request is "
          "answered 503") {
  // The allocations, in order: the head's copy, its entries, the trailers' copy, theirs.
  // A clean run counts them.
  const std::string request = std::string(kept_request).replace(6, 4, "full");
  std::size_t sites = 0;
  {
    fixture_t<arena_handler> f;
    test_memory memory;
    std::string reply;
    REQUIRE(f.run(exchange_with(f, memory, request, &reply)));
    REQUIRE(count(reply, "HTTP/1.1 200 OK") == 1u);
    sites = memory.takes;
  }
  CHECK_EQ(sites, 4u);
  for (std::size_t site = 1; site <= sites; ++site) {
    fixture_t<arena_handler> f;
    test_memory memory;
    memory.fail_at = site;
    std::string reply;
    REQUIRE(f.run(exchange_with(f, memory, request, &reply)));
    CHECK_EQ(count(reply, "HTTP/1.1 503"), 1u);
    CHECK_EQ(f.stats.arena_refusals, 1u);
    CHECK_EQ(f.stats.bad_requests, 0u);
    CHECK_EQ(memory.live, 0u);
  }
  // A streaming request's trailers: the body fails before the response started, and a
  // take_arena() the handler asked for takes nothing.
  for (std::size_t site = 3; site <= sites; ++site) {
    test_memory memory;
    memory.fail_at = site;
    std::string reply;
    {
      kept k(memory);
      stream_keeping(memory, k, kept_request, &reply);
      CHECK_EQ(k.arena.held(), 0u);
    }
    CHECK_EQ(count(reply, "HTTP/1.1 503"), 1u);
    CHECK_EQ(memory.live, 0u);
  }
}

// Takes every response buffer that is free when the first request has been served, as other
// connections could.
struct then_no_buffer : arena_handler {
  buffer_pool* pool = nullptr;
  std::vector<lease> taken;
  void response_written() {
    if (!taken.empty())
      return;
    for (lease l = pool->try_acquire(); !l.empty(); l = pool->try_acquire())
      taken.push_back(std::move(l));
  }
};

TEST_CASE("http: a pipelined head the arena's memory refuses, with the response pool empty, is "
          "answered 503 after the held response") {
  // The first request's response is held for the second (decision 0052), whose head copy
  // the memory refuses while no response buffer is free: the held response still goes out
  // first, then the 503, in the connection's input buffer, which the closing connection no
  // longer needs.
  const std::string request(next_request);
  std::size_t takes = 0; // a request's arena takes, counted on a clean run
  {
    fixture_t<arena_handler> f;
    test_memory memory;
    std::string reply;
    REQUIRE(f.run(exchange_with(f, memory, request, &reply)));
    takes = memory.takes;
  }
  REQUIRE(takes > 0u);
  fixture_t<then_no_buffer> f;
  f.h.pool = &f.resp_pool;
  test_memory memory;
  memory.fail_at = takes + 1; // the second request's head copy
  std::string reply;
  REQUIRE(f.run(exchange_with(f, memory, request + request, &reply)));
  CHECK_EQ(f.h.taken.size(), 7u); // all but the held one
  CHECK_EQ(f.stats.batched, 1u);
  CHECK_EQ(f.stats.arena_refusals, 1u);
  CHECK_EQ(count(reply, "HTTP/1.1 "), 2u);
  CHECK(reply.starts_with("HTTP/1.1 200 OK\r\n"));
  CHECK(reply.find("ok") < reply.find("HTTP/1.1 503"));
  CHECK(reply.find("HTTP/1.1 503") != std::string::npos);
}

TEST_CASE("http: a head over max_head is answered 431, not 503") {
  fixture_t<arena_handler> f;
  f.cfg.limits.max_head = 40;
  test_memory memory;
  std::string reply;
  REQUIRE(f.run(exchange_with(f, memory, std::string(kept_request), &reply)));
  CHECK_EQ(count(reply, "HTTP/1.1 431"), 1u);
  CHECK_EQ(f.stats.arena_refusals, 0u);
}

TEST_CASE("http: a streaming handler's take_arena takes effect at the body's end, with the "
          "trailers in the taken arena") {
  test_memory memory;
  kept k(memory);
  std::string reply;
  streaming_arena_handler seen;
  stream_keeping(memory, k, std::string(kept_request) + std::string(next_request), &reply, &seen);
  CHECK_EQ(count(reply, "HTTP/1.1 200 OK"), 2u);
  CHECK(seen.taken_at_end);
  CHECK(seen.apart_after_end); // body.arena() serves the rest of the request on its own
  // The connection is gone; every other block went back, this arena's are held.
  CHECK_EQ(memory.live_bytes, k.arena.held());
  CHECK(k.head.find("x-keep") == "yes");
  CHECK(k.head.find_trailer("t-sum") == "7");
  CHECK(k.arena.allocate(8, 8) != nullptr);
  k.arena.release();
  CHECK_EQ(memory.live, 0u);
  CHECK_EQ(memory.gives, memory.takes);
}

TEST_CASE("http: a streaming take_arena of a request without a body takes at once, and of a "
          "Content-Length body at its end") {
  for (const char* request : {"GET /keep HTTP/1.1\r\nHost: a\r\nX-Keep: yes\r\n\r\n",
                              "POST /keep HTTP/1.1\r\nHost: a\r\nX-Keep: yes\r\n"
                              "Content-Length: 3\r\n\r\nabc"}) {
    test_memory memory;
    kept k(memory);
    std::string reply;
    streaming_arena_handler seen;
    stream_keeping(memory, k, request, &reply, &seen);
    CHECK_EQ(count(reply, "HTTP/1.1 200 OK"), 1u);
    CHECK(seen.taken_at_end);
    CHECK(k.head.find("x-keep") == "yes");
    CHECK_EQ(memory.live_bytes, k.arena.held());
    k.arena.release();
    CHECK_EQ(memory.live, 0u);
  }
}

TEST_CASE("http: a streaming handler that returns or throws before the body's end takes "
          "nothing") {
  for (const char* path : {"/early", "/throw"}) {
    test_memory memory;
    std::string reply;
    {
      kept k(memory);
      std::string request = std::string(kept_request).replace(5, 5, path);
      stream_keeping(memory, k, request + std::string(next_request), &reply);
      CHECK_EQ(k.arena.held(), 0u);
    }
    // The rest of the body was drained with the arena still the connection's, and both
    // requests' arenas went back.
    const bool threw = std::string_view(path) == "/throw";
    CHECK_EQ(count(reply, "HTTP/1.1 500"), threw ? 1u : 0u);
    CHECK_EQ(count(reply, "HTTP/1.1 200 OK"), threw ? 1u : 2u);
    CHECK_EQ(memory.live, 0u);
    CHECK_EQ(memory.gives, memory.takes);
  }
}

TEST_CASE("http: a streaming handler that took the arena into a local, allocated again and "
          "threw gives on_failure an empty head") {
  // Taken at once (no body) and at the body's end: either way the unwinding freed the head.
  for (const char* request : {"GET /local-throw HTTP/1.1\r\nHost: a\r\n\r\n",
                              "POST /local-late-throw HTTP/1.1\r\nHost: a\r\n"
                              "Content-Length: 3\r\n\r\nabc"}) {
    fixture_t<streaming_arena_handler> f;
    test_memory memory;
    f.h.memory = &memory;
    std::string reply;
    REQUIRE(f.run(exchange_with(f, memory, request, &reply)));
    CHECK_EQ(count(reply, "HTTP/1.1 500"), 1u);
    CHECK_EQ(f.h.failed_target, "");
    CHECK_EQ(memory.live, 0u);
  }
}

TEST_CASE("http: a streaming handler that took the arena into a local and threw gives "
          "failure_response an empty head") {
  for (const char* request : {"GET /local-throw HTTP/1.1\r\nHost: a\r\n\r\n",
                              "POST /local-late-throw HTTP/1.1\r\nHost: a\r\n"
                              "Content-Length: 3\r\n\r\nabc"}) {
    fixture_t<streaming_arena_answerer> f;
    test_memory memory;
    f.h.memory = &memory;
    std::string reply;
    REQUIRE(f.run(exchange_with(f, memory, request, &reply)));
    CHECK_EQ(count(reply, "HTTP/1.1 500"), 1u);
    CHECK(reply.ends_with("\r\n\r\npage"));
    CHECK_EQ(f.h.answered_target, "");
    CHECK_EQ(memory.live, 0u);
  }
}

TEST_CASE("http: a streaming handler allocates from the request's arena") {
  fixture_t<streaming_arena_handler> f;
  test_memory memory;
  f.h.memory = &memory;
  std::string reply;
  REQUIRE(
      f.run(exchange_with(f, memory,
                          "POST /alloc HTTP/1.1\r\nHost: a\r\nTransfer-Encoding: chunked\r\n\r\n"
                          "0\r\nT: 1\r\n\r\n",
                          &reply)));
  CHECK(reply.find("in ok") != std::string::npos);
  CHECK_EQ(memory.live, 0u);
}

TEST_CASE("http: a request whose arena's memory refuses everything is answered 503") {
  fixture_t<arena_handler> f;
  test_memory memory;
  memory.none = true;
  std::string reply;
  REQUIRE(f.run(exchange_with(f, memory, std::string(next_request), &reply)));
  CHECK_EQ(count(reply, "HTTP/1.1 503"), 1u);
  CHECK_EQ(f.stats.arena_refusals, 1u);
  CHECK_EQ(memory.memory().stats.refusals, 1u);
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
task<void> client_exchange(F& f, std::string reply, alloc::arena& arena, client_outcome* out) {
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
  test_memory memory;
  alloc::arena arena(memory);
  client_outcome o;
  REQUIRE(f.run(client_exchange(f, std::string(chunked_reply), arena, &o)));
  REQUIRE(o.read);
  // The client, its read buffer and its trailer buffer are gone; the arena holds the head's
  // copy, its entries, the trailers' copy and theirs.
  CHECK_EQ(memory.live, 4u);
  CHECK_EQ(memory.live_bytes, arena.held());
  CHECK(o.head.reason == "OK");
  CHECK(o.head.find("x-a") == "one");
  CHECK(o.head.find_trailer("x-sum") == "9");
}

TEST_CASE("http client: a full arena at each allocation site fails the response") {
  // The allocations, in order: the head's copy, its entries, the trailers' copy, theirs.
  for (std::size_t site = 1; site <= 5; ++site) {
    fixture_t<fields_handler> f;
    test_memory memory;
    memory.fail_at = site;
    alloc::arena arena(memory);
    client_outcome o;
    REQUIRE(f.run(client_exchange(f, std::string(chunked_reply), arena, &o)));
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

task<void> pipelined_get(pipeline_t& c, alloc::arena& arena, pipelined_run* out) {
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
pipelined_run run_pipelined(std::string reply, alloc::arena& arena) {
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
  for (std::size_t site = 1; site <= 5; ++site) {
    test_memory memory;
    memory.fail_at = site;
    alloc::arena arena(memory);
    const pipelined_run r = run_pipelined(std::string(chunked_reply), arena);
    CHECK_EQ(r.status, site > 2 ? 200 : 0);
    CHECK_EQ(r.read, site > 4);
    CHECK_EQ(r.trailer, std::string(site > 4 ? "9" : ""));
  }
}
