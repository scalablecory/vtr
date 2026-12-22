// Bodies, responses and fields beyond one buffer (decision 0124 item 1; server.hpp's header
// comment): a request body longer than the connection buffer gathered into the request's
// arena up to limits.max_body (by Content-Length and chunked), a buffered response written
// past its response buffer into further buffers, a head longer than the buffer's headroom
// sent before the body, and twenty added fields. Then each refusal: the further buffers
// refused (the write fails whole), the long head's buffer refused (503), the gathered
// body's memory refused (503), and detach of a gathered body (refused, counted). Over
// simulated streams with a virtual clock.
#include "http_fixture.hpp"
#include <string>
#include <vector>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/testing/testing.hpp>

namespace {

// The byte at `i` of every body here: a period that does not divide a buffer's size, so a
// piece out of place shows.
char pattern_at(std::size_t i) { return static_cast<char>('a' + i % 23); }
std::string pattern(std::size_t n) {
  std::string s(n, '\0');
  for (std::size_t i = 0; i < n; ++i)
    s[i] = pattern_at(i);
  return s;
}

constexpr std::size_t big_response = 100 * 1024;

const char* const field_names[20] = {"X-F00", "X-F01", "X-F02", "X-F03", "X-F04", "X-F05", "X-F06",
                                     "X-F07", "X-F08", "X-F09", "X-F10", "X-F11", "X-F12", "X-F13",
                                     "X-F14", "X-F15", "X-F16", "X-F17", "X-F18", "X-F19"};

// /fields's value for field `i`: 40 bytes or more, so the twenty make a head longer than
// the response buffer's headroom.
std::string field_value(std::size_t i) { return "v" + std::to_string(i) + std::string(40, '-'); }

// /sum answers the body's size, whether it is the pattern, and its x-sum trailer; /big a
// pattern of big_response bytes in 1000-byte writes; /fields twenty added fields; /detach
// whether request::detach kept the body; /take takes the request's arena into `keep`;
// /refused a body too long for the buffers left (`spare` emptied first), then "small";
// /longhead a 600-byte field with every response buffer taken (into `held`).
struct bodies_h {
  http::retention_budget budget{1 << 20};
  buffer_pool* spare = nullptr;
  std::vector<lease> held;
  alloc::arena* keep = nullptr;           // /take's: the request's arena moves here
  std::span<const std::byte> kept_body{}; // the body /take saw, in `keep` after it
  bool big_written = false, refused_write = true;
  std::uint64_t size_after_refusal = 0;
  std::string values[20]; // /fields's values, alive until the response is sent

  void operator()(const http::request& rq, http::response& rs) {
    const std::string_view path = rq.path();
    if (path == "/sum") {
      bool same = true;
      for (std::size_t i = 0; i < rq.body.size(); ++i)
        same = same && static_cast<char>(rq.body[i]) == pattern_at(i);
      rs.write("size ");
      rs.write_number(rq.body.size());
      rs.write(same ? " same" : " differs");
      if (const std::string_view t = rq.head.find_trailer("x-sum"); !t.empty()) {
        rs.write(" trailer ");
        rs.write(t);
      }
    } else if (path == "/big") {
      const std::string all = pattern(big_response);
      big_written = true;
      for (std::size_t at = 0; at < all.size(); at += 1000)
        big_written = rs.write(std::string_view(all).substr(at, 1000)) && big_written;
    } else if (path == "/fields") {
      // The values live in the handler's own storage: add_field keeps views.
      for (std::size_t i = 0; i < 20; ++i) {
        values[i] = field_value(i);
        CHECK(rs.add_field(field_names[i], values[i]));
      }
      rs.write("ok");
    } else if (path == "/detach") {
      const http::retained kept = rq.detach(budget);
      rs.write(kept ? "kept" : "refused");
    } else if (path == "/take") {
      rq.take_arena(*keep);
      kept_body = rq.body;
      rs.write("taken");
    } else if (path == "/refused") {
      for (lease l = spare->try_acquire(); !l.empty(); l = spare->try_acquire()) {
        held.push_back(std::move(l));
        REQUIRE(held.size() < 64u);
      }
      rs.write("first");
      refused_write = !rs.write(pattern(big_response));
      size_after_refusal = rs.body_size();
      held.clear();
      rs.write(" small");
    } else if (path == "/longhead") {
      static const std::string big(600, 'v');
      for (lease l = spare->try_acquire(); !l.empty(); l = spare->try_acquire()) {
        held.push_back(std::move(l));
        REQUIRE(held.size() < 64u);
      }
      rs.add_field("X-Big", big);
      rs.write("long");
    }
  }
};

// The server's response buffers grow (paged), as a host's do; the fixture's fixed ones
// stay for the refusals.
struct bodies_fixture : fixture_t<bodies_h> {
  paged_buffer_pool<> growing{4096};
};

// exchange() over `pool` for the responses and `memory` for the request arenas, `text` sent
// in pieces of `chunk` bytes (at most the client pool's buffer).
task<void> exchange_over(bodies_fixture& f, buffer_pool& pool, alloc::arena_memory& memory,
                         std::string text, std::string* reply, std::size_t chunk = 4000) {
  auto [client, server] = sim::legacy::make_stream_pair(f.b);
  f.ex.spawn(http::serve_connection(std::move(server), f.ex, f.conn_pool, pool, f.h, f.cfg, f.stats,
                                    f.stop.token(), vtr::default_frames, memory));
  for (std::size_t at = 0; at < text.size(); at += chunk)
    co_await send_text(client, f.client_pool.try_acquire(),
                       std::string_view(text).substr(at, chunk));
  (void)client.shutdown_write();
  co_await read_all(f, client, reply);
}

// The body of the one response in `reply` (after its head).
std::string body_of(const std::string& reply) {
  const std::size_t at = reply.find("\r\n\r\n");
  return at == std::string::npos ? std::string{} : reply.substr(at + 4);
}

std::string post(std::string_view path, std::size_t n) {
  return "POST " + std::string(path) +
         " HTTP/1.1\r\nHost: a\r\nContent-Length: " + std::to_string(n) + "\r\n\r\n" + pattern(n);
}

// Refuses blocks larger than `largest` (the heap's take): a request arena's page is
// taken, a run for a long body is not.
void* refuse_large(void*, std::size_t bytes, std::size_t align) noexcept {
  constexpr std::size_t largest = 8192;
  return bytes > largest ? nullptr : alloc::default_take(nullptr, bytes, align);
}

} // namespace

TEST_CASE("http bodies: a 60 KiB Content-Length body reaches a buffered handler whole") {
  bodies_fixture f;
  alloc::arena_memory memory{};
  std::string reply;
  // In 3000-byte pieces, each read appended behind what the connection buffer holds; then
  // a pipelined request after the body, served on the same connection.
  const std::string text = post("/sum", 60 * 1024) + "GET /sum HTTP/1.1\r\nHost: a\r\n\r\n";
  REQUIRE(f.run(exchange_over(f, f.growing, memory, text, &reply, 3000)));
  CHECK(reply.starts_with("HTTP/1.1 200 OK\r\n"));
  CHECK(reply.find("\r\n\r\nsize 61440 same") != std::string::npos);
  CHECK(reply.ends_with("\r\n\r\nsize 0 same"));
  CHECK_EQ(f.stats.requests, 2u);
  CHECK_EQ(f.stats.bad_requests, 0u);
}

TEST_CASE("http bodies: a 60 KiB chunked body is gathered past the buffer, its trailer kept") {
  bodies_fixture f;
  alloc::arena_memory memory{};
  const std::string body = pattern(60 * 1024);
  std::string text = "POST /sum HTTP/1.1\r\nHost: a\r\nTransfer-Encoding: chunked\r\n\r\n";
  for (std::size_t at = 0; at < body.size(); at += 1000) {
    const std::size_t n = std::min<std::size_t>(1000, body.size() - at);
    char hex[16];
    const int len = std::snprintf(hex, sizeof hex, "%zx", n);
    text.append(hex, static_cast<std::size_t>(len)).append("\r\n");
    text.append(body, at, n).append("\r\n");
  }
  text += "0\r\nX-Sum: end\r\n\r\n";
  std::string reply;
  REQUIRE(f.run(exchange_over(f, f.growing, memory, text, &reply)));
  CHECK(reply.starts_with("HTTP/1.1 200 OK\r\n"));
  CHECK_EQ(body_of(reply), "size 61440 same trailer end");
  CHECK_EQ(f.stats.bad_requests, 0u);
}

TEST_CASE("http bodies: a 100 KiB buffered response goes out whole, its length declared") {
  bodies_fixture f;
  alloc::arena_memory memory{};
  std::string reply;
  REQUIRE(f.run(
      exchange_over(f, f.growing, memory, "GET /big HTTP/1.1\r\nHost: a\r\n\r\n", &reply, 1000)));
  CHECK(f.h.big_written);
  CHECK(reply.find("Content-Length: 102400\r\n") != std::string::npos);
  CHECK(body_of(reply) == pattern(big_response));
  // HEAD: the length GET would send, no body.
  std::string head;
  REQUIRE(f.run(
      exchange_over(f, f.growing, memory, "HEAD /big HTTP/1.1\r\nHost: a\r\n\r\n", &head, 1000)));
  CHECK(head.find("Content-Length: 102400\r\n") != std::string::npos);
  CHECK(head.ends_with("\r\n\r\n"));
  // Connection: close shuts the write down with the last piece only, not before it.
  std::string closed;
  REQUIRE(f.run(exchange_over(f, f.growing, memory,
                              "GET /big HTTP/1.1\r\nHost: a\r\nConnection: close\r\n\r\n", &closed,
                              1000)));
  CHECK(body_of(closed) == pattern(big_response));
  // Every further buffer went back once sent.
  CHECK_EQ(f.growing.stats().live_bytes, 0u);
}

TEST_CASE("http bodies: twenty added fields go out in order, the head past the headroom") {
  bodies_fixture f;
  alloc::arena_memory memory{};
  std::string reply;
  REQUIRE(f.run(exchange_over(f, f.growing, memory, "GET /fields HTTP/1.1\r\nHost: a\r\n\r\n",
                              &reply, 1000)));
  std::string expected;
  for (std::size_t i = 0; i < 20; ++i)
    expected += std::string(field_names[i]) + ": " + field_value(i) + "\r\n";
  REQUIRE(expected.size() > 512); // past the response buffer's headroom
  CHECK(reply.find(expected) != std::string::npos);
  CHECK_EQ(count(reply, "\r\nX-F"), 20u); // each once
  CHECK_EQ(body_of(reply), "ok");
  CHECK_EQ(f.stats.response_refusals, 0u);
}

TEST_CASE("http bodies: a write the further buffers cannot hold fails whole, the body kept") {
  bodies_fixture f;
  f.h.spare = &f.resp_pool; // the fixed pool: emptied, then a buffer given back
  alloc::arena_memory memory{};
  std::string reply;
  REQUIRE(f.run(exchange_over(f, f.resp_pool, memory, "GET /refused HTTP/1.1\r\nHost: a\r\n\r\n",
                              &reply, 1000)));
  CHECK(f.h.refused_write);
  CHECK_EQ(f.h.size_after_refusal, 5u); // "first" alone: nothing of the refused write
  CHECK_EQ(body_of(reply), "first small");
  CHECK_EQ(f.resp_pool.stats().live_bytes, 0u);
}

TEST_CASE("http bodies: a long head with no buffer for it is answered 503, counted") {
  bodies_fixture f;
  f.h.spare = &f.resp_pool;
  alloc::arena_memory memory{};
  std::string reply;
  REQUIRE(f.run(exchange_over(f, f.resp_pool, memory, "GET /longhead HTTP/1.1\r\nHost: a\r\n\r\n",
                              &reply, 1000)));
  CHECK(reply.starts_with("HTTP/1.1 503 Service Unavailable\r\n"));
  CHECK(reply.find("X-Big") == std::string::npos);
  CHECK_EQ(f.stats.response_refusals, 1u);
  f.h.held.clear();
}

TEST_CASE("http bodies: a long body whose memory is refused is answered 503, counted") {
  bodies_fixture f;
  alloc::arena_memory memory{};
  memory.take = &refuse_large; // pages for the head, no run for the body
  std::string reply;
  REQUIRE(f.run(exchange_over(f, f.growing, memory, post("/sum", 40000), &reply)));
  CHECK(reply.starts_with("HTTP/1.1 503 Service Unavailable\r\n"));
  CHECK_EQ(f.stats.arena_refusals, 1u);
  CHECK_EQ(memory.stats.refusals, 1u);
  // A body that fits the connection buffer is served from it, as before.
  std::string small;
  REQUIRE(f.run(exchange_over(f, f.growing, memory, post("/sum", 4000), &small)));
  CHECK_EQ(body_of(small), "size 4000 same");
}

TEST_CASE("http bodies: detach refuses a gathered body, counted, and keeps one in the buffer") {
  bodies_fixture f;
  alloc::arena_memory memory{};
  std::string gathered, buffered;
  REQUIRE(f.run(exchange_over(f, f.growing, memory, post("/detach", 30000), &gathered)));
  CHECK_EQ(body_of(gathered), "refused");
  CHECK_EQ(f.h.budget.refused, 1u);
  REQUIRE(f.run(exchange_over(f, f.growing, memory, post("/detach", 3000), &buffered)));
  CHECK_EQ(body_of(buffered), "kept");
  CHECK_EQ(f.h.budget.detached, 1u);
}

TEST_CASE("http bodies: take_arena keeps a gathered body after the request ends") {
  bodies_fixture f;
  alloc::arena_memory memory{};
  alloc::arena keep(memory);
  f.h.keep = &keep;
  std::string reply;
  REQUIRE(f.run(exchange_over(f, f.growing, memory, post("/take", 30000), &reply)));
  CHECK_EQ(body_of(reply), "taken");
  // The connection has ended, its arena released: the body lives on in `keep`.
  REQUIRE(f.h.kept_body.size() == 30000u);
  CHECK(std::string(reinterpret_cast<const char*>(f.h.kept_body.data()), 30000) == pattern(30000));
  CHECK(keep.held() > 30000u);
}
