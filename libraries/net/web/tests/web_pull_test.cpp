// A router with a body route pulls the request's body (http::pulling_handler): a request
// whose body arrives in pieces through request::streamed_body() is matched once, its body
// read whole into the request's arena (allocated at once for a declared length, grown in
// place or copied otherwise), and the route called with it; an arena too small is 413, a
// body that fails is left to the server, and a route that binds no body is answered
// without reading it. The pieces come from a scripted reader, as a server's body_reader
// would give them.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/arena/testing/memory.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/http/server.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/web/router.hpp>

#include "text_body.hpp"

namespace web = vtr::web;
namespace http = vtr::http;
using web_testing::text_body;

namespace {

// What the routes saw.
struct seen {
  std::string body;
  unsigned posts = 0, gets = 0;
};

std::string_view post_text(seen& s, text_body body) {
  s.body = std::string(body.text);
  ++s.posts;
  return "taken";
}
std::string_view get_text(seen& s) {
  ++s.gets;
  return "got";
}

struct api : web::routes<web::post<"/text", post_text>, web::get<"/text", get_text>> {};

// A whole-body handler beside a described-body route: the table pulls for the PUT too,
// though the POST's body parameter is the other route.
std::string_view put_bytes(seen& s, web::body_bytes body) {
  s.body.assign(reinterpret_cast<const char*>(body.data()), body.size());
  return "taken";
}
struct raw_beside_api : web::routes<web::post<"/text", post_text>, web::put<"/text", put_bytes>> {};

// Body routes and a bodyless one that take the request's cause: its id as the body ("#7").
std::string caused_text(web::cause why) { return "#" + std::to_string(why.id); }
std::string_view post_caused(seen& s, text_body body, web::cause why) {
  s.body = caused_text(why) + " " + std::string(body.text);
  ++s.posts;
  return "taken";
}
std::string_view get_caused(seen& s, web::cause why) {
  s.body = caused_text(why);
  ++s.gets;
  return "got";
}
struct caused_api : web::routes<web::post<"/text", post_caused>, web::get<"/text", get_caused>> {};
struct plain_api : web::routes<web::get<"/text", get_text>> {};
// A body route chosen by Accept: matched twice (before the body and after), answered once.
struct negotiated_api : web::routes<web::post<"/text", post_text, web::accepts<"text/plain">>> {};

// The Vary fields a response holds.
struct peek {
  static std::size_t varies(const http::response& r) {
    std::size_t n = 0;
    for (const http::field& f : r.added())
      n += f.name == "Vary" ? 1 : 0;
    return n;
  }
};
// The same POST with a body limit, beside a body route without one (PUT).
constexpr std::size_t text_limit = 100;
struct limited_api : web::routes<web::post<"/text", post_text, web::json_limit<text_limit>>,
                                 web::put<"/text", post_text>, web::get<"/text", get_text>> {};

// A streaming body route and a bodyless route beside it: the reader gives pieces as they
// arrive without the router holding them.
web::handler_task<std::string_view> stream_text(seen& s, web::body_reader& body,
                                                web::arena& arena) {
  (void)arena;
  std::string got;
  for (;;) {
    const auto piece = co_await body.read();
    if (!piece)
      co_return "failed";
    if (piece->empty())
      break;
    got.append(reinterpret_cast<const char*>(piece->data()), piece->size());
  }
  s.body = std::move(got);
  co_return "streamed";
}
struct stream_api : web::routes<web::post<"/text", stream_text>, web::get<"/text", get_text>> {};

// A handler that binds the request sees no body in any table (bind.hpp).
std::string_view see_request(seen& s, const http::request& rq) {
  s.body.assign(reinterpret_cast<const char*>(rq.body.data()), rq.body.size());
  return "seen";
}
struct request_only_api : web::routes<web::post<"/text", see_request>> {};
struct request_beside_api
    : web::routes<web::post<"/text", post_text>, web::put<"/text", see_request>> {};

// A body given in pieces, as a server's reader gives them: each read() the next piece,
// then an empty one, or a failure in place of the end with `fails`. With `squat`, each
// read first takes `squat` bytes of the request's arena, as something else using it
// would, and fills them with a mark (squatted_intact checks it).
struct scripted_reader {
  static constexpr unsigned char mark = 0x5a;
  std::vector<std::string> pieces;
  std::size_t next = 0;
  bool fails = false;
  std::size_t squat = 0;
  vtr::alloc::arena* arena = nullptr; // the request's, set by the fixture
  unsigned reads = 0;
  std::vector<unsigned char*> squatted{};

  // Whether nothing wrote over the bytes squat took.
  [[nodiscard]] bool squatted_intact() const {
    for (const unsigned char* at : squatted)
      for (std::size_t i = 0; i < squat; ++i)
        if (at[i] != mark)
          return false;
    return true;
  }

  vtr::task<http::body_stream::piece> read() {
    ++reads;
    if (squat != 0) {
      auto* at = static_cast<unsigned char*>(arena->allocate(squat, 1));
      if (at != nullptr) {
        std::memset(at, mark, squat);
        squatted.push_back(at);
      }
    }
    if (next == pieces.size()) {
      if (fails)
        co_return std::unexpected(vtr::io::error::timed_out);
      co_return std::span<const std::byte>{};
    }
    const std::string& p = pieces[next++];
    co_return std::as_bytes(std::span(p.data(), p.size()));
  }
};

template <std::size_t Bytes>
struct pull_fixture {
  // The request arena's memory: pages of `Bytes`, a larger block a run of its own.
  using arenas_t = vtr::alloc::testing::test_memory;
  static constexpr std::uint32_t buffer_size = 2048;

  pull_fixture()
      : memory(vtr::buffer_pool::memory_required(buffer_size, 1)), pool(memory, buffer_size, 1),
        source(std::make_unique<arenas_t>(nullptr, Bytes)) {}

  // `method /text` with `reader`'s body (declared `length` long, or chunked when 0) to
  // `r`, the router's answer run to its end: the status and body it wrote.
  // With `causes`, it holds `why` during the router's call alone and none when the answer is
  // awaited, as a host's request wrapper sets it (web_host's caused_call).
  template <class Router>
  std::pair<std::uint16_t, std::string>
  send(Router& r, std::string_view method, scripted_reader& reader, std::uint64_t length,
       web::cause_source* causes = nullptr, web::cause why = {}, bool with_body = true) {
    http::request_head head{};
    head.method = method;
    head.target = "/text";
    head.host = "example.com";
    head.body = !with_body    ? http::framing::none
                : length != 0 ? http::framing::length
                              : http::framing::chunked;
    head.content_length = length;
    http::body_stream stream(reader);
    vtr::http::detail::detach_state lent{
        nullptr, nullptr, 0, 0, 0, true, with_body ? &stream : nullptr};
    vtr::alloc::arena arena(*source);
    reader.arena = &arena;
    http::request rq(head, {}, &lent, arena);
    vtr::lease out = pool.try_acquire(http::response::header_room);
    std::pair<std::uint16_t, std::string> answer;
    {
      http::response rs(out);
      bool done = false;
      if (causes != nullptr)
        causes->current = why;
      auto pulled = r(rq, rs);
      if (causes != nullptr)
        causes->current = {};
      vtr::start_detached(run(std::move(pulled), &done));
      REQUIRE(done); // the reader never suspends: the answer ends within the call
      answer.first = rs.status;
      const auto bytes = out.bytes();
      answer.second.assign(reinterpret_cast<const char*>(bytes.data()), bytes.size());
      varies = peek::varies(rs);
      used = arena.used();
      squat_intact = reader.squatted_intact(); // before the arena goes back
    }
    return answer;
  }

  static vtr::task<void> run(web::pulled_response pulled, bool* done) {
    co_await std::move(pulled);
    *done = true;
  }

  std::vector<std::byte> memory;
  vtr::buffer_pool pool;
  std::unique_ptr<arenas_t> source;
  std::size_t used = 0;      // what the request left allocated in its arena
  std::size_t varies = 0;    // the Vary fields the answer holds
  bool squat_intact = false; // the reader's squatted bytes, unwritten by the router
};

std::string pattern(std::size_t n, char from) {
  std::string s(n, ' ');
  for (std::size_t i = 0; i < n; ++i)
    s[i] = static_cast<char>(from + static_cast<char>(i % 23));
  return s;
}

} // namespace

TEST_CASE("web pull: a router with a body route is a pulling handler, one without is not") {
  CHECK(http::pulling_handler<web::router<api, seen>>);
  CHECK(!http::pulling_handler<web::router<plain_api, seen>>);
}

TEST_CASE("web pull: a whole-body route beside a described-body route still gets its body") {
  pull_fixture<64 * 1024> f;
  seen s;
  web::router<raw_beside_api, seen> r(s);
  scripted_reader reader{.pieces = {"ab", "cd"}};
  const auto [status, body] = f.send(r, "PUT", reader, 4);
  CHECK_EQ(status, 200);
  CHECK_EQ(body, "taken");
  CHECK_EQ(s.body, "abcd");
  scripted_reader other{.pieces = {"xy"}};
  const auto [post_status, post_body] = f.send(r, "POST", other, 2);
  CHECK_EQ(post_status, 200);
  CHECK_EQ(post_body, "taken");
  CHECK_EQ(s.body, "xy");
}

TEST_CASE("web pull: a body_reader route reads a body larger than the arena as it arrives") {
  pull_fixture<8 * 1024> f;
  seen s;
  web::router<stream_api, seen> r(s);
  scripted_reader reader{.pieces = {pattern(5000, 'a'), pattern(5000, 'b'), pattern(5000, 'c')}};
  const std::string whole = reader.pieces[0] + reader.pieces[1] + reader.pieces[2];
  const auto [status, body] = f.send(r, "POST", reader, whole.size());
  CHECK_EQ(status, 200);
  CHECK_EQ(body, "streamed");
  CHECK(s.body == whole);
  CHECK_EQ(reader.reads, 4u);
  CHECK(f.used < 4096); // only the handler's frame, not the body
}

TEST_CASE("web pull: a body_reader route reads an empty piece when the request has no body") {
  pull_fixture<8 * 1024> f;
  seen s;
  web::router<stream_api, seen> r(s);
  scripted_reader reader{};
  const auto [status, body] = f.send(r, "POST", reader, 0, nullptr, {}, false);
  CHECK_EQ(status, 200);
  CHECK_EQ(body, "streamed");
  CHECK(s.body.empty());
  CHECK_EQ(reader.reads, 0u);
}

TEST_CASE("web pull: a bodyless route beside a body_reader route reads no body") {
  pull_fixture<8 * 1024> f;
  seen s;
  web::router<stream_api, seen> r(s);
  scripted_reader reader{.pieces = {pattern(4000, 'a')}};
  const auto [status, body] = f.send(r, "GET", reader, 4000);
  CHECK_EQ(status, 200);
  CHECK_EQ(body, "got");
  CHECK_EQ(reader.reads, 0u);
  CHECK_EQ(s.gets, 1u);
}

TEST_CASE("web: a handler's request has no raw body whichever route table it is in") {
  pull_fixture<64 * 1024> f;
  seen s;
  web::router<request_only_api, seen> plain(s);
  web::router<request_beside_api, seen> beside(s);
  const std::string text = "abcd";
  const auto send_body = [&](auto& r, std::string_view method) {
    http::request_head head{};
    head.method = method;
    head.target = "/text";
    head.host = "example.com";
    head.body = http::framing::length;
    head.content_length = text.size();
    vtr::alloc::arena arena(*f.source);
    vtr::http::detail::detach_state lent{nullptr, nullptr, 0, 0, 0, true, nullptr};
    const http::request rq(head, std::as_bytes(std::span(text.data(), text.size())), &lent, arena);
    vtr::lease out = f.pool.try_acquire(http::response::header_room);
    http::response rs(out);
    (void)r(rq, rs);
    return rs.status;
  };
  CHECK_EQ(send_body(plain, "POST"), 200);
  CHECK(s.body.empty());
  CHECK_EQ(send_body(beside, "PUT"), 200);
  CHECK(s.body.empty());
  CHECK_EQ(send_body(beside, "POST"), 200); // the described body still binds
  CHECK_EQ(s.body, text);
}

TEST_CASE("web pull: a declared body in pieces is read whole into the arena, allocated once") {
  pull_fixture<64 * 1024> f;
  seen s;
  web::router<api, seen> r(s);
  scripted_reader reader{.pieces = {pattern(16000, 'a'), pattern(16000, 'b'), pattern(8000, 'c')}};
  const std::string whole = reader.pieces[0] + reader.pieces[1] + reader.pieces[2];
  const auto [status, body] = f.send(r, "POST", reader, whole.size());
  CHECK_EQ(status, 200);
  CHECK_EQ(body, "taken");
  CHECK_EQ(s.posts, 1u);
  CHECK(s.body == whole);
  CHECK_EQ(reader.reads, 4u);          // three pieces and the end
  CHECK(f.used < whole.size() + 1024); // one block of the declared length, not a copy
}

TEST_CASE("web pull: a chunked body grows its span in place while nothing else allocates") {
  pull_fixture<64 * 1024> f;
  seen s;
  web::router<api, seen> r(s);
  scripted_reader reader{
      .pieces = {pattern(3000, 'a'), pattern(5000, 'b'), pattern(9000, 'c'), pattern(1, 'd')}};
  const std::string whole = reader.pieces[0] + reader.pieces[1] + reader.pieces[2] + "d";
  const auto [status, body] = f.send(r, "POST", reader, 0);
  CHECK_EQ(status, 200);
  CHECK(s.body == whole);
  CHECK(f.used < 2 * whole.size()); // grown in place: no copies left behind
}

TEST_CASE("web pull: a chunked body is copied to a larger block when the arena moved on") {
  pull_fixture<64 * 1024> f;
  seen s;
  web::router<api, seen> r(s);
  scripted_reader reader{.pieces = {pattern(3000, 'a'), pattern(5000, 'b'), pattern(9000, 'c')},
                         .squat = 16};
  const std::string whole = reader.pieces[0] + reader.pieces[1] + reader.pieces[2];
  const auto [status, body] = f.send(r, "POST", reader, 0);
  CHECK_EQ(status, 200);
  CHECK(s.body == whole);
  CHECK_EQ(reader.squatted.size(), 4u);
  CHECK(f.squat_intact); // the body moved rather than run over what others took
}

TEST_CASE("web pull: a chunked body copied at every growth holds under four times its size "
          "in the arena") {
  // Pieces that fill the span's room, then a byte past it, each read after something else
  // took arena bytes: every growth doubles the room and copies, the worst case
  // web_host::pulled_body_bytes counts (the copies left behind, under the final room, which
  // is under twice the body).
  pull_fixture<64 * 1024> f;
  seen s;
  web::router<api, seen> r(s);
  constexpr std::size_t squat = 16;
  scripted_reader reader{.pieces = {}, .squat = squat};
  std::size_t size = 0, room = 0;
  while (size <= 4096) {
    const std::size_t piece = room > size ? room - size : 1;
    reader.pieces.push_back(pattern(piece, 'a'));
    size += piece;
    room = room > size - piece ? room : std::max(size, 2 * room);
  }
  const auto [status, body] = f.send(r, "POST", reader, 0);
  CHECK_EQ(status, 200);
  CHECK_EQ(s.body.size(), size);
  CHECK_EQ(reader.squatted.size(), std::size_t{reader.reads});
  const std::size_t held = f.used - squat * reader.reads; // the body's blocks alone
  CHECK(held <= 4 * size);
  CHECK(held > 3 * size); // the bound is near: four, not two
}

TEST_CASE("web pull: a body route chosen by Accept says Vary once, though matched twice") {
  pull_fixture<64 * 1024> f;
  seen s;
  web::router<negotiated_api, seen> r(s);
  scripted_reader reader{.pieces = {"some text"}};
  const auto [status, body] = f.send(r, "POST", reader, 9);
  CHECK_EQ(status, 200);
  CHECK_EQ(body, "taken");
  CHECK_EQ(f.varies, 1u);
}

TEST_CASE("web pull: a body the arena's memory refuses is 413, the route not called") {
  pull_fixture<8 * 1024> f;
  seen s;
  web::router<api, seen> r(s);
  f.source->none = true;
  scripted_reader declared{.pieces = {pattern(4000, 'a'), pattern(6000, 'b')}};
  CHECK_EQ(f.send(r, "POST", declared, 10000).first, 413);
  CHECK_EQ(declared.reads, 0u); // refused on its declared length, before reading
  // A chunked body that outgrows its page: the run it needs is refused.
  f.source->none = false;
  f.source->max_live = 1;
  scripted_reader chunked{.pieces = {pattern(4000, 'a'), pattern(6000, 'b')}};
  CHECK_EQ(f.send(r, "POST", chunked, 0).first, 413);
  CHECK(chunked.reads > 0u);
  CHECK_EQ(s.posts, 0u);
  CHECK_EQ(r.stats().refused, 2u); // 413 counts with the other refusals
}

TEST_CASE("web pull: a declared length over a route's json_limit is 413 before a byte is read") {
  pull_fixture<64 * 1024> f;
  seen s;
  web::router<limited_api, seen> r(s);
  scripted_reader over{.pieces = {pattern(text_limit + 1, 'a')}};
  CHECK_EQ(f.send(r, "POST", over, text_limit + 1).first, 413);
  CHECK_EQ(over.reads, 0u);
  CHECK_EQ(f.used, std::size_t{0}); // nothing allocated for it
  CHECK_EQ(s.posts, 0u);
  CHECK_EQ(r.stats().refused, 1u);
  scripted_reader exact{.pieces = {pattern(text_limit, 'a')}};
  CHECK_EQ(f.send(r, "POST", exact, text_limit).first, 200);
  CHECK_EQ(s.posts, 1u);
  CHECK_EQ(s.body.size(), text_limit);
}

TEST_CASE("web pull: a chunked body is 413 as soon as the bytes read pass the json_limit") {
  pull_fixture<64 * 1024> f;
  seen s;
  web::router<limited_api, seen> r(s);
  scripted_reader over{.pieces = {pattern(60, 'a'), pattern(41, 'b'), pattern(500, 'c')}};
  CHECK_EQ(f.send(r, "POST", over, 0).first, 413);
  CHECK_EQ(over.reads, 2u); // stopped at the piece that passed it: the rest is the server's
  CHECK_EQ(s.posts, 0u);
  scripted_reader exact{.pieces = {pattern(60, 'a'), pattern(40, 'b')}};
  CHECK_EQ(f.send(r, "POST", exact, 0).first, 200);
  CHECK_EQ(s.body.size(), text_limit);
  // The table's route without a limit takes more.
  scripted_reader unlimited{.pieces = {pattern(60, 'a'), pattern(41, 'b'), pattern(500, 'c')}};
  CHECK_EQ(f.send(r, "PUT", unlimited, 0).first, 200);
  CHECK_EQ(s.body.size(), std::size_t{601});
}

TEST_CASE("web pull: a body given whole over a route's json_limit is 413") {
  seen s;
  web::router<limited_api, seen> r(s);
  const std::string over = pattern(text_limit + 1, 'a');
  const std::string exact = pattern(text_limit, 'a');
  std::vector<std::byte> memory(vtr::buffer_pool::memory_required(2048, 1));
  vtr::buffer_pool pool(memory, 2048, 1);
  const auto answer = [&](const std::string& body) {
    http::request_head head{};
    head.method = "POST";
    head.target = "/text";
    head.host = "example.com";
    head.body = http::framing::length;
    head.content_length = body.size();
    vtr::alloc::arena arena(std::span<std::byte>{}); // nothing to allocate from
    const http::request rq(head, std::as_bytes(std::span(body.data(), body.size())), nullptr,
                           arena);
    vtr::lease out = pool.try_acquire(http::response::header_room);
    http::response rs(out);
    (void)r(rq, rs); // given whole: answered within the call
    return rs.status;
  };
  CHECK_EQ(answer(over), 413);
  CHECK_EQ(s.posts, 0u);
  CHECK_EQ(answer(exact), 200);
  CHECK_EQ(s.posts, 1u);
}

TEST_CASE("web pull: a body that fails is left to the server: no answer from the router") {
  pull_fixture<64 * 1024> f;
  seen s;
  web::router<api, seen> r(s);
  scripted_reader reader{.pieces = {pattern(4000, 'a')}, .fails = true};
  const auto [status, body] = f.send(r, "POST", reader, 0);
  CHECK_EQ(s.posts, 0u);
  CHECK_EQ(status, 200); // untouched: the server answers the body's failure
  CHECK_EQ(body, "");
}

TEST_CASE("web pull: a route that binds no body is answered without reading it") {
  pull_fixture<64 * 1024> f;
  seen s;
  web::router<api, seen> r(s);
  scripted_reader reader{.pieces = {pattern(4000, 'a')}};
  const auto [status, body] = f.send(r, "GET", reader, 4000);
  CHECK_EQ(status, 200);
  CHECK_EQ(body, "got");
  CHECK_EQ(reader.reads, 0u);
  CHECK_EQ(s.gets, 1u);
}

TEST_CASE("web pull: a body route's handler binds the cause the source held at the router's "
          "call, after its body was read, and the source holds none after") {
  pull_fixture<64 * 1024> f;
  seen s;
  web::cause_source source;
  web::router<caused_api, seen, web::cause_source> r(s, source);
  scripted_reader reader{.pieces = {"ab", "cd"}};
  const auto [status, body] = f.send(r, "POST", reader, 4, &source, web::cause{7});
  CHECK_EQ(status, 200);
  CHECK_EQ(body, "taken");
  CHECK_EQ(s.posts, 1u);
  CHECK_EQ(s.body, "#7 abcd");
  CHECK_EQ(reader.reads, 3u); // the body was pulled before the call
  CHECK_EQ(source.current.id, 0u);
  // Another request's cause is its own.
  scripted_reader next{.pieces = {"ef"}};
  (void)f.send(r, "POST", next, 2, &source, web::cause{9});
  CHECK_EQ(s.body, "#9 ef");
}

TEST_CASE("web pull: in a body-route table, a route that binds no body binds the cause too") {
  pull_fixture<64 * 1024> f;
  seen s;
  web::cause_source source;
  web::router<caused_api, seen, web::cause_source> r(s, source);
  scripted_reader reader{.pieces = {pattern(10, 'a')}};
  const auto [status, body] = f.send(r, "GET", reader, 10, &source, web::cause{7});
  CHECK_EQ(body, "got");
  CHECK_EQ(s.body, "#7");
  CHECK_EQ(source.current.id, 0u);
}
