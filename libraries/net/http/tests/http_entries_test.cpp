// Field entries (parser.hpp, "Field entries"; detail/head_entries.hpp): the head and trailer
// budgets count the bytes and an entry per field, an arena that cannot hold the entries
// refuses the head, and the server places the entries behind each head with the body and
// the pipelined requests after it intact, whatever was read ahead.
#include "http_fixture.hpp"
#include <string>
#include <vtr/http/parser.hpp>
#include <vtr/http/pipeline.hpp>
#include <vtr/http/testing/entries.hpp>
#include <vtr/io/testing/scripted_stream.hpp>
#include <vtr/sync/sync.hpp>
#include <vtr/testing/testing.hpp>

using http::head_state;

namespace {
http::testing::entries<> entries; // each parse's field entries (it starts empty for each)

// 33 bytes and two fields: 97 bytes of budget with their entries.
constexpr std::string_view two_fields = "GET / HTTP/1.1\r\nHost: a\r\nX: 1\r\n\r\n";
constexpr std::size_t two_fields_budget = two_fields.size() + 2 * http::field_entry_bytes;

head_state parse_request(std::string_view text, std::uint32_t max_head, http::request_head& out,
                         alloc::span_arena& arena, std::uint16_t* out_status = nullptr) {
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
  // The trailers' entries come from the arena too, after the head's.
  alignas(http::field) std::byte trailer_room[sizeof(http::field)];
  alloc::span_arena trailers(trailer_room);
  http::parse_error e;
  CHECK(!http::parse_trailers("T: 1\r\nU: 2\r\n\r\n", {}, h, trailers, e));
  CHECK_EQ(e.status, 431u);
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
  auto [client, server] = sim::make_stream_pair(f.b);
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

TEST_CASE("http: field entries go behind the head, and the body and next requests stay intact") {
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

TEST_CASE("http: pipelined requests read to the buffer's end leave each head room for its "
          "entries") {
  // 40 requests of about 800 bytes in 16 KiB writes: 32 KB, twice the connection buffer.
  // Each read stops at the head reserve, so the head at the front always has room behind it.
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

TEST_CASE("http: a chunked body larger than the head reserve is read whole, and the request "
          "after it still has room for its entries") {
  // A 16 KiB buffer keeps 8 KiB free while a head is incomplete; a chunked body of 10 KB
  // grows past that as it is decoded.
  fixture_t<fields_handler> f;
  f.cfg.limits.max_body = 1 << 20;
  const std::string piece(1000, 'c');
  std::string chunked = "POST /big HTTP/1.1\r\nHost: a\r\nTransfer-Encoding: chunked\r\n\r\n";
  for (int i = 0; i < 10; ++i)
    chunked += "3e8\r\n" + piece + "\r\n";
  chunked += "0\r\n\r\n";
  std::string reply;
  REQUIRE(f.run(exchange(f, chunked + request("/next", 30), &reply, send_piece)));
  CHECK_EQ(count(reply, "HTTP/1.1 200 OK"), 2u);
  CHECK(reply.find("/big 10000 ") != std::string::npos);
  CHECK(reply.find(expected("/next", 30)) != std::string::npos);
}

namespace {
using pipeline_t = http::pipelined_client<io::testing::scripted_stream<false, 32768>,
                                          exec::executor, sync::wait_list>;

task<void> pipelined_get(pipeline_t& c, int* out_status, std::string* out_body) {
  auto r = co_await c.begin("GET", "/", "h");
  if (!r || !co_await r->finish())
    co_return;
  auto h = co_await r->receive();
  if (!h)
    co_return;
  *out_status = (*h)->status;
  for (auto p = co_await r->read(); p && !p->empty(); p = co_await r->read())
    out_body->append(reinterpret_cast<const char*>(p->data()), p->size());
}
} // namespace

TEST_CASE("http pipeline: a response read ahead to the buffer's end still has room for its "
          "field entries") {
  // The whole response is there at once: a read to the 4 KiB buffer's end would leave the
  // head no room behind it.
  sim::world w;
  sim::virtual_clock clock(w);
  exec::executor ex{clock_ref(clock)};
  fixed_buffer_pool<4096, 8> pool;
  http::pipeline_config cfg;
  http::pipeline_stats stats;
  io::testing::scripted_stream<false, 32768> s;
  pipeline_t c(s, ex, ex, pool, cfg, stats);
  int status = 0;
  std::string body;
  ex.spawn(pipelined_get(c, &status, &body));
  std::string reply = "HTTP/1.1 200 OK\r\nContent-Length: 3500\r\n";
  for (int i = 0; i < 30; ++i)
    reply += "X-F" + std::to_string(i) + ": v\r\n";
  s.feed(reply + "\r\n" + std::string(3500, 'b'));
  for (int i = 0; i < 1000 && body.size() < 3500; ++i) {
    if (s.pending_writes())
      s.complete_write();
    (void)ex.run_ready(64);
    (void)s.poll();
  }
  CHECK_EQ(status, 200);
  CHECK_EQ(body.size(), 3500u);
}
