// Error handlers (errors.hpp, decision 0105) served by http's connection over simulated
// streams: the default page as HTML and as plain text, its escaping, the trace of a throw
// named by the page's symbols and marked by their classes, a failure that is not a
// vtr::failure or not a
// std::exception, one never thrown (no trace), a coroutine handler's failure, an application's own
// handler, and a router without one. The run loop and the exchange are mirrored from
// tests/web_serve_test.cpp: change both.
#include <algorithm>
#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <exception>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/arena/testing/memory.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/coro/async_frame.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/sim/devices.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/throw_trace/trace.hpp>
#include <vtr/web/router.hpp>

namespace web = vtr::web;
namespace http = vtr::http;
using namespace vtr::time;

namespace {

using stream_t = vtr::sim::legacy::stream;
using arenas_t = vtr::alloc::testing::test_memory; // the request arenas' memory

enum class demo_error : std::uint16_t { stuck = 9 };
const char* describe_demo(std::uint16_t) noexcept { return "stuck <&> \"here\""; }
constexpr vtr::error_domain demo_domain{"demo", describe_demo};
constexpr const vtr::error_domain& domain_of(demo_error) noexcept { return demo_domain; }
constexpr vtr::errc to_errc(demo_error) noexcept { return vtr::errc::io_failure; }

// A std::exception that is not a vtr::failure, whose what() holds markup.
struct peer_text_error : std::exception {
  const char* what() const noexcept override { return "<script>alert(1)</script>"; }
};

// A what() longer than a page line, opening with an apostrophe and ending past the cut.
struct long_text_error : std::exception {
  const char* what() const noexcept override {
    return "'xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx"
           "xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx"
           "xxxxxxxxxxxxxxxxxxxxTAIL";
  }
};

[[gnu::noinline]] std::string_view raise_route() { vtr::raise<vtr::io_failure>(demo_error::stuck); }
// Raises `depth` calls down, through a volatile pointer so no call is folded away, and
// with work after the call so none is a tail call (Clang makes it one: one frame in all).
[[gnu::noinline]] void raise_deep(int depth);
void (*volatile deeper)(int) = raise_deep;
[[gnu::noinline]] void raise_deep(int depth) {
  if (depth == 0)
    vtr::raise<vtr::out_of_space>(vtr::errc::no_space);
  deeper(depth - 1);
  asm volatile("");
}
std::string_view deep_route() {
  deeper(2 * vtr::throw_trace::max_frames);
  return {};
}
[[gnu::noinline]] std::string_view long_route() { throw long_text_error{}; }
[[gnu::noinline]] std::string_view std_route() { throw peer_text_error{}; }
[[gnu::noinline]] std::string_view int_route() { throw 7; }
// An exception never given to __cxa_throw: made, then rethrown (no record to show).
[[gnu::noinline]] std::string_view made_route() {
  std::rethrow_exception(std::make_exception_ptr(peer_text_error{}));
}
std::string_view plain() { return "plain\n"; }

struct sleeper {
  vtr::exec::executor* ex = nullptr;
  vtr::buffer_pool* starve = nullptr; // /starved takes every buffer of it, into `held`
  std::vector<vtr::lease> held;
};
web::handler_task<std::string_view> coro_route(sleeper& s, web::arena& arena) {
  (void)arena;
  (void)co_await s.ex->sleep_for(milliseconds(10));
  vtr::raise<vtr::state_conflict>(vtr::errc::exists);
}

// The function naming each coroutine of /awaits (vtr::frame_function of its frame), as
// each saw it: what the record's awaited part holds for it.
std::uintptr_t awaited_functions[3]{};
struct own_frame {
  std::uintptr_t* out;
  bool await_ready() noexcept { return false; }
  bool await_suspend(std::coroutine_handle<> self) noexcept {
    *out = vtr::frame_function(self.address());
    return false;
  }
  void await_resume() noexcept {}
};
vtr::task<void> one_deep(sleeper& s) {
  co_await own_frame{&awaited_functions[0]};
  (void)co_await s.ex->sleep_for(milliseconds(10));
  vtr::raise<vtr::state_conflict>(vtr::errc::exists);
}
vtr::task<void> two_deep(sleeper& s) {
  co_await own_frame{&awaited_functions[1]};
  co_await one_deep(s);
}
// A handler two awaits above the throw.
web::handler_task<std::string_view> awaits_route(sleeper& s, web::arena& arena) {
  (void)arena;
  co_await own_frame{&awaited_functions[2]};
  co_await two_deep(s);
  co_return "never\n";
}

// The application's wrappers of a cause (std::throw_with_nested; not final, so they nest).
struct wrapped_error : std::exception {
  const char* what() const noexcept override { return "wrapped <once>"; }
};
struct rewrapped_error : std::exception {
  const char* what() const noexcept override { return "wrapped twice"; }
};
std::string_view (*volatile raise_route_fn)() = raise_route;
// raise_route's failure wrapped once, from a frame of its own.
[[gnu::noinline]] void wrap_raise() {
  try {
    raise_route_fn();
  } catch (const vtr::io_failure&) {
    std::throw_with_nested(wrapped_error{});
  }
}
void (*volatile wrap_raise_fn)() = wrap_raise;
[[gnu::noinline]] std::string_view nested_route() {
  wrap_raise_fn();
  return {};
}
[[gnu::noinline]] std::string_view twice_route() {
  try {
    wrap_raise_fn();
  } catch (const wrapped_error&) {
    std::throw_with_nested(rewrapped_error{});
  }
  return {};
}
[[gnu::noinline]] std::string_view nested_int_route() {
  try {
    throw 7;
  } catch (int) {
    std::throw_with_nested(wrapped_error{});
  }
  return {};
}
// A raise wrapped `levels` times.
[[gnu::noinline]] void wrap_levels(int levels);
void (*volatile wrap_levels_fn)(int) = wrap_levels;
[[gnu::noinline]] void wrap_levels(int levels) {
  if (levels == 0)
    vtr::raise<vtr::out_of_space>(vtr::errc::no_space);
  try {
    wrap_levels_fn(levels - 1);
  } catch (...) {
    std::throw_with_nested(wrapped_error{});
  }
}
// A nest made in a handler but never thrown itself (make_exception_ptr): no record of its
// own, while its cause has one.
struct made_nest : wrapped_error, std::nested_exception {};
[[gnu::noinline]] std::string_view made_nest_route() {
  try {
    raise_route_fn();
  } catch (const vtr::io_failure&) {
    std::rethrow_exception(std::make_exception_ptr(made_nest{}));
  }
  return {};
}
// Recurses `depth` calls from one call site, raising at the bottom; the call two above the
// bottom wraps the raise from another site. The cause's frames hold that call site's
// return address three times, the wrapper's once: a run of one shared frame that is not
// where the two traces meet.
[[gnu::noinline]] void recurse(int depth);
void (*volatile recurse_fn)(int) = recurse;
[[gnu::noinline]] void recurse(int depth) {
  if (depth == 0)
    vtr::raise<vtr::out_of_space>(vtr::errc::no_space);
  try {
    recurse_fn(depth - 1);
  } catch (const vtr::out_of_space&) {
    if (depth != 2)
      throw;
    std::throw_with_nested(wrapped_error{});
  }
}
std::string_view recursion_route() {
  recurse_fn(3);
  return {};
}
std::string_view many_route() {
  wrap_levels_fn(5);
  return {};
}
// /many with every response buffer taken first (into s.held), so the page finds none past
// its first.
std::string_view starved_route(sleeper& s) {
  for (vtr::lease l = s.starve->try_acquire(); !l.empty(); l = s.starve->try_acquire()) {
    s.held.push_back(std::move(l));
    REQUIRE(s.held.size() < 64u);
  }
  wrap_levels_fn(5);
  return {};
}
// A coroutine handler that wraps the failure of a coroutine it awaits: both exceptions
// left coroutines, so both records have awaited parts, sharing the server's outer ones.
web::handler_task<std::string_view> awaited_nest_route(sleeper& s, web::arena& arena) {
  (void)arena;
  try {
    co_await one_deep(s);
  } catch (const vtr::state_conflict&) {
    std::throw_with_nested(wrapped_error{});
  }
  co_return "never\n";
}

struct api
    : web::routes<web::get<"/raise", raise_route>, web::get<"/std", std_route>,
                  web::get<"/int", int_route>, web::get<"/made", made_route>,
                  web::get<"/plain", plain>, web::get<"/coro", coro_route>,
                  web::get<"/long", long_route>, web::get<"/deep", deep_route>,
                  web::get<"/awaits", awaits_route>, web::get<"/nested", nested_route>,
                  web::get<"/twice", twice_route>, web::get<"/nested_int", nested_int_route>,
                  web::get<"/many", many_route>, web::get<"/awaited_nest", awaited_nest_route>,
                  web::get<"/made_nest", made_nest_route>, web::get<"/recursion", recursion_route>,
                  web::get<"/starved", starved_route>> {};
struct plain_api : web::routes<web::get<"/raise", raise_route>, web::get<"/plain", plain>> {};

// Names the frames of raise_route and std_route: a symbol_source for the page. The two
// may lie within 256 bytes of each other, so a frame is the nearest one's below it.
struct test_symbols {
  static std::string_view function_at(std::uintptr_t pc, std::span<char> out,
                                      std::uintptr_t& out_offset) noexcept {
    (void)out;
    std::string_view found;
    std::uintptr_t nearest = 0;
    for (const auto& [fn, name] :
         {std::pair{&raise_route, "raise_route"}, std::pair{&std_route, "std_route"}}) {
      const auto start = reinterpret_cast<std::uintptr_t>(fn);
      if (pc > start && pc <= start + 256 && start > nearest) {
        nearest = start;
        found = name;
      }
    }
    if (!found.empty())
      out_offset = pc - nearest;
    return found;
  }
  static std::string_view type_name(const char* mangled, std::span<char> out) noexcept {
    (void)mangled;
    (void)out;
    return "peer_text_error";
  }
};
static_assert(web::symbol_source<test_symbols> && web::symbol_source<web::no_symbols>);
static_assert(web::error_handler<web::basic_error_page<test_symbols>>);

// An application's own error handler: JSON, and a count of what it saw.
struct json_errors {
  int answered = 0;
  int not_std = 0;
  void answer_failure(const http::request_head& head, const std::exception* thrown,
                      http::response& rs) noexcept {
    ++answered;
    if (thrown == nullptr)
      ++not_std;
    rs.status = 503;
    rs.content_type = "application/json";
    (void)rs.write("{\"failed\":\"");
    (void)rs.write(head.target);
    (void)rs.write("\"}");
  }
};
static_assert(web::error_handler<json_errors>);

// One simulated world with an executor and the server's pools and arenas.
struct fixture {
  fixture()
      : backend(world), clock(world), ex(clock_ref(clock)), arenas(std::make_unique<arenas_t>()) {
    sleep.ex = &ex;
  }
  ~fixture() {
    stop.request_cancel();
    run_until([this] { return ex.stats().live_tasks == 0; }, seconds(60));
  }
  bool run(vtr::task<void> t, duration limit = seconds(600)) {
    struct hook_t : vtr::detached_hook {
      bool done = false;
    } hook;
    hook.on_done = [](vtr::detached_hook* hk) noexcept { static_cast<hook_t*>(hk)->done = true; };
    vtr::start_detached(std::move(t), &hook);
    return run_until([&] { return hook.done; }, limit);
  }
  template <class Done>
  bool run_until(Done&& done, duration limit) {
    const instant end = world.now() + limit;
    while (!done()) {
      bool progress = ex.fire_timers() > 0;
      progress |= ex.run_ready(64) > 0;
      progress |= world.poll();
      if (progress)
        continue;
      const instant d = std::min(ex.next_timer(), world.next_event());
      if (d == instant::max() || d > end)
        return false;
      world.wait(d);
    }
    return true;
  }

  vtr::sim::world world;
  vtr::sim::io_backend backend;
  vtr::sim::virtual_clock clock;
  vtr::exec::executor ex;
  vtr::fixed_buffer_pool<16384, 8> conn_pool;
  vtr::fixed_buffer_pool<4096, 8> resp_pool;
  vtr::fixed_buffer_pool<4096, 32> client_pool;
  std::unique_ptr<arenas_t> arenas;
  http::server_config cfg;
  http::server_stats stats;
  vtr::io::cancel_source stop;
  sleeper sleep;
};

// Sends `text` to a connection serving `r`, half-closes, and collects the reply until EOF.
template <class Router>
vtr::task<void> exchange(fixture& f, Router& r, std::string text, std::string* reply) {
  auto [client, server] = vtr::sim::legacy::make_stream_pair(f.backend);
  f.ex.spawn(http::serve_connection(std::move(server), f.ex, f.conn_pool, f.resp_pool, r, f.cfg,
                                    f.stats, f.stop.token(), vtr::default_frames,
                                    f.arenas->memory()));
  vtr::lease buffer = f.client_pool.try_acquire();
  std::memcpy(buffer.append(static_cast<std::uint32_t>(text.size())).data(), text.data(),
              text.size());
  (void)co_await vtr::io::write_all(client, std::move(buffer));
  (void)client.shutdown_write();
  vtr::io::cancel_source bound;
  vtr::exec::executor::deadline dl(f.ex, bound, f.ex.now() + seconds(120));
  for (;;) {
    auto c = co_await client.read(f.client_pool.try_acquire(), bound.token());
    if (!c.status || *c.status == 0)
      co_return;
    reply->append(reinterpret_cast<const char*>(c.buffer.bytes().data()), c.buffer.size());
  }
}

std::string get(std::string_view target, std::string_view accept = {}) {
  std::string s = "GET " + std::string(target) + " HTTP/1.1\r\nHost: a\r\n";
  if (!accept.empty())
    s += "Accept: " + std::string(accept) + "\r\n";
  return s + "\r\n";
}
bool has(const std::string& s, std::string_view part) { return s.find(part) != std::string::npos; }

constexpr std::string_view status_500 = "HTTP/1.1 500 Internal Server Error\r\n";
using page_t = web::basic_error_page<test_symbols>;

// Symbols that also describe their image, as an image's do (web_host::image_symbols).
struct imaged_symbols : test_symbols {
  static std::string_view image(std::span<char> out) noexcept {
    (void)out;
    return "build 0123abcd at 0x0000000010000000";
  }
};
static_assert(web::symbol_source<imaged_symbols>);
using imaged_page_t = web::basic_error_page<imaged_symbols>;

// Names every frame with a name of 150 characters, so a page of four traces runs past the
// response buffer.
struct long_symbols : test_symbols {
  static std::string_view function_at(std::uintptr_t pc, std::span<char> out,
                                      std::uintptr_t& out_offset) noexcept {
    (void)pc;
    (void)out;
    static const std::string name(150, 'n');
    out_offset = 0;
    return name;
  }
};
using long_page_t = web::basic_error_page<long_symbols>;

// Names /awaits' coroutines by the functions they saw, one with the clone suffix GCC's
// demangler gives a destroy function (which the page strips); a pc that is none of them
// is test_symbols'.
struct awaited_symbols : test_symbols {
  static std::string_view function_at(std::uintptr_t pc, std::span<char> out,
                                      std::uintptr_t& out_offset) noexcept {
    constexpr std::string_view names[] = {"one_deep(sleeper&) [clone .destroy]",
                                          "two_deep(sleeper&)", "awaits_route(sleeper&)"};
    for (std::size_t i = 0; i < 3; ++i) {
      if (awaited_functions[i] != 0 && pc - 1 == awaited_functions[i]) {
        out_offset = 1;
        return names[i];
      }
    }
    return test_symbols::function_at(pc, out, out_offset);
  }
};
using awaited_page_t = web::basic_error_page<awaited_symbols>;

// Symbols that class frames, as an image's do: raise_route and awaits_route's coroutine
// are the application's, every other frame the platform's.
struct classed_symbols : awaited_symbols {
  static web::frame_origin origin_at(std::uintptr_t pc) noexcept {
    std::uintptr_t offset = 0;
    char out[64];
    const std::string_view name = function_at(pc, out, offset);
    return name == "raise_route" || name == "awaits_route(sleeper&)"
               ? web::frame_origin::application
               : web::frame_origin::platform;
  }
};
static_assert(web::symbol_source<classed_symbols>);
using classed_page_t = web::basic_error_page<classed_symbols>;

// Classes as classed_symbols does, and names every frame of the platform's, which HTML
// folds, with markup and more than a line holds.
struct hostile_symbols : classed_symbols {
  static std::string_view function_at(std::uintptr_t pc, std::span<char> out,
                                      std::uintptr_t& out_offset) noexcept {
    static const std::string name =
        "</details><img src=x onerror='a(\"&\")'>" + std::string(200, 'n') + "TAIL";
    const std::string_view known = classed_symbols::function_at(pc, out, out_offset);
    return known == "raise_route" ? known : std::string_view(name);
  }
};
using hostile_page_t = web::basic_error_page<hostile_symbols>;

// Symbols that could class frames but cannot here (an image whose table is unclassed).
struct unclassed_symbols : awaited_symbols {
  static web::frame_origin origin_at(std::uintptr_t pc) noexcept {
    (void)pc;
    return web::frame_origin::unclassed;
  }
};
using unclassed_page_t = web::basic_error_page<unclassed_symbols>;

// The page line holding `part`, without its newline.
std::string_view line_of(std::string_view page, std::string_view part) {
  const std::size_t at = page.find(part);
  if (at == std::string_view::npos)
    return {};
  const std::size_t start = page.rfind('\n', at) + 1;
  return page.substr(start, page.find('\n', at) - start);
}

// How many times `part` occurs in `page`.
std::size_t count_of(std::string_view page, std::string_view part) {
  std::size_t n = 0;
  for (std::size_t at = page.find(part); at != std::string_view::npos; at = page.find(part, at + 1))
    ++n;
  return n;
}

constexpr std::string_view legend =
    "  (* the application's frames; the others are the platform's)\n";

// Whether http's boundary finds a failure_response on `Router`.
template <class Router>
concept answers_failures = requires(Router& r, const http::request_head& head, http::response& rs) {
  r.failure_response(head, nullptr, rs);
};

} // namespace

TEST_CASE("web errors: the default page shows a raised failure's kind, code, domain, what and "
          "named trace as HTML, and the connection serves the next request") {
  fixture f;
  page_t page;
  web::router<api, sleeper, page_t> r(f.sleep, page);
  std::string reply;
  REQUIRE(f.run(exchange(f, r, get("/raise") + get("/plain"), &reply)));
  CHECK(reply.starts_with(status_500));
  CHECK(has(reply, "Content-Type: text/html; charset=utf-8\r\n"));
  CHECK(has(reply, "<title>500 Internal Server Error</title>"));
  CHECK(has(reply, "request: GET /raise\n"));
  CHECK(has(reply, "exception: vtr::io_failure\n"));
  CHECK(has(reply, "code: I/O failure\n")); // errc_name's text
  CHECK(has(reply, "domain: demo (detail 9)\n"));
  CHECK(has(reply, "what: stuck &lt;&amp;&gt; &quot;here&quot;\n"));
  CHECK(!has(reply, "<&>"));
  CHECK(has(reply, "trace (the throw first):\n  #0 0x"));
  CHECK(has(reply, " raise_route+0x"));
  CHECK(has(reply, "</pre></body></html>\n"));
  CHECK(has(reply, "HTTP/1.1 200 OK\r\n"));
  CHECK(reply.ends_with("plain\n"));
  CHECK_EQ(r.stats().failures, 1u);
  CHECK_EQ(f.stats.handler_failures, 1u);
}

TEST_CASE("web errors: symbols that describe their image put an image line before the trace") {
  fixture f;
  imaged_page_t page;
  web::router<api, sleeper, imaged_page_t> r(f.sleep, page);
  std::string reply;
  REQUIRE(f.run(exchange(f, r, get("/raise"), &reply)));
  CHECK(has(reply, "what: stuck &lt;&amp;&gt; &quot;here&quot;\n"
                   "image: build 0123abcd at 0x0000000010000000\n"
                   "trace (the throw first):\n"));
  // Symbols without one print none.
  fixture g;
  page_t plain;
  web::router<api, sleeper, page_t> q(g.sleep, plain);
  std::string other;
  REQUIRE(g.run(exchange(g, q, get("/raise"), &other)));
  CHECK(!has(other, "image:"));
}

TEST_CASE("web errors: the default page is plain text when Accept prefers it or refuses HTML") {
  fixture f;
  page_t page;
  web::router<api, sleeper, page_t> r(f.sleep, page);
  for (const std::string_view accept : {"text/plain", "text/html;q=0.5, text/plain",
                                        "text/html;q=0, */*", "text/html;q=0, application/json"}) {
    std::string reply;
    REQUIRE(f.run(exchange(f, r, get("/raise", accept), &reply)));
    CHECK(reply.starts_with(status_500));
    CHECK(has(reply, "Content-Type: text/plain; charset=utf-8\r\n"));
    CHECK(has(reply, "\r\n\r\n500 Internal Server Error\n\n"));
    CHECK(has(reply, "what: stuck <&> \"here\"\n")); // as is: text, not markup
    CHECK(!has(reply, "<html"));
  }
  for (const std::string_view accept : {"text/html", "*/*", "text/*", "application/json"}) {
    std::string reply;
    REQUIRE(f.run(exchange(f, r, get("/raise", accept), &reply)));
    CHECK(has(reply, "Content-Type: text/html; charset=utf-8\r\n"));
  }
}

TEST_CASE("web errors: a std::exception that is not a vtr::failure shows its type, escaped "
          "what() and the trace of its throw") {
  fixture f;
  page_t page;
  web::router<api, sleeper, page_t> r(f.sleep, page);
  std::string reply;
  REQUIRE(f.run(exchange(f, r, get("/std"), &reply)));
  CHECK(reply.starts_with(status_500));
  CHECK(has(reply, "exception: peer_text_error\n"));
  CHECK(has(reply, "what: &lt;script&gt;alert(1)&lt;/script&gt;\n"));
  CHECK(!has(reply, "<script>"));
  CHECK(!has(reply, "code: "));
  CHECK(has(reply, "trace (the throw first):\n  #0 0x"));
  CHECK(has(reply, " std_route+0x"));
}

TEST_CASE("web errors: an exception that was never thrown shows that it has no trace") {
  fixture f;
  page_t page;
  web::router<api, sleeper, page_t> r(f.sleep, page);
  std::string reply;
  REQUIRE(f.run(exchange(f, r, get("/made"), &reply)));
  CHECK(reply.starts_with(status_500));
  CHECK(has(reply, "exception: peer_text_error\n"));
  CHECK(has(reply, "trace: none (never thrown, or its record overwritten)\n"));
}

TEST_CASE("web errors: a line longer than the page's line room is cut, an apostrophe escaped") {
  fixture f;
  page_t page;
  web::router<api, sleeper, page_t> r(f.sleep, page);
  std::string reply;
  REQUIRE(f.run(exchange(f, r, get("/long"), &reply)));
  CHECK(reply.starts_with(status_500));
  CHECK(has(reply, "what: &#39;xxxx"));
  CHECK(!has(reply, "TAIL"));
  CHECK(has(reply, "</pre></body></html>\n"));
}

TEST_CASE("web errors: a trace deeper than the record says its deeper frames were not kept") {
  fixture f;
  page_t page;
  web::router<api, sleeper, page_t> r(f.sleep, page);
  std::string reply;
  REQUIRE(f.run(exchange(f, r, get("/deep"), &reply)));
  CHECK(has(reply, "exception: vtr::out_of_space\n"));
  CHECK(has(reply, "  #15 0x"));
  CHECK(!has(reply, "  #16 0x"));
  CHECK(has(reply, "  (deeper frames not kept)\n"));
}

TEST_CASE("web errors: a thrown type not derived from std::exception is named as such") {
  fixture f;
  page_t page;
  web::router<api, sleeper, page_t> r(f.sleep, page);
  std::string reply;
  REQUIRE(f.run(exchange(f, r, get("/int"), &reply)));
  CHECK(reply.starts_with(status_500));
  CHECK(has(reply, "exception: a type not derived from std::exception\n"));
  CHECK(!has(reply, "what: "));
}

TEST_CASE("web errors: a coroutine handler's failure is answered by the page too") {
  fixture f;
  page_t page;
  web::router<api, sleeper, page_t> r(f.sleep, page);
  std::string reply;
  REQUIRE(f.run(exchange(f, r, get("/coro"), &reply)));
  CHECK(reply.starts_with(status_500));
  CHECK(has(reply, "exception: vtr::state_conflict\n"));
  CHECK(has(reply, "code: exists\n"));
  CHECK(has(reply, "trace (the throw first):\n  #0 0x"));
  // The handler's own boundary gave the record the coroutines awaiting it.
  CHECK(has(reply, " (awaited)\n"));
}

TEST_CASE("web errors: a handler two awaits above the throw shows its coroutines after the "
          "machine frames, innermost first, each marked awaited") {
  fixture f;
  awaited_page_t page;
  web::router<api, sleeper, awaited_page_t> r(f.sleep, page);
  std::string reply;
  REQUIRE(f.run(exchange(f, r, get("/awaits", "text/plain"), &reply)));
  CHECK(reply.starts_with(status_500));
  CHECK(has(reply, "exception: vtr::state_conflict\n"));
  const std::size_t trace_at = reply.find("trace (the throw first):\n  #0 0x");
  const std::size_t one = reply.find(" one_deep(sleeper&) (awaited)\n");
  const std::size_t two = reply.find(" two_deep(sleeper&) (awaited)\n");
  const std::size_t handler = reply.find(" awaits_route(sleeper&) (awaited)\n");
  REQUIRE(trace_at != std::string::npos);
  REQUIRE(one != std::string::npos);
  REQUIRE(two != std::string::npos);
  REQUIRE(handler != std::string::npos);
  CHECK(trace_at < one);
  CHECK(one < two);
  CHECK(two < handler);
  CHECK(!has(reply, "[clone"));
  // One numbering: the awaited frames go on from the machine frames'.
  CHECK_EQ(reply.find("  #0 0x"), reply.rfind("  #0 0x"));
  // The machine frames come first: the first "(awaited)" is the innermost coroutine's.
  CHECK_EQ(reply.find(" (awaited)\n"), one + std::string_view(" one_deep(sleeper&)").size());
  // The server's coroutines awaiting the handler follow it, unnamed by these symbols.
  CHECK(has(reply.substr(handler), "0x"));
  const std::size_t after = reply.find("(awaited)", handler + 1);
  CHECK(after != std::string::npos);
}

TEST_CASE("web errors: symbols that class frames star the application's in plain text, under "
          "a legend") {
  fixture f;
  classed_page_t page;
  web::router<api, sleeper, classed_page_t> r(f.sleep, page);
  std::string reply;
  REQUIRE(f.run(exchange(f, r, get("/raise", "text/plain"), &reply)));
  const std::string_view mine = line_of(reply, " raise_route+0x");
  REQUIRE(!mine.empty());
  CHECK(mine.starts_with("  #"));
  CHECK(has(std::string(mine), " * 0x"));
  // Only its frames are starred (one, or two where the raise's own lies beside it and so is
  // named by it); every other is the platform's, unmarked.
  const std::size_t named = count_of(reply, " raise_route+0x");
  CHECK_EQ(count_of(reply, " * 0x"), named);
  CHECK(count_of(reply, "  #") > named);
  CHECK_EQ(count_of(reply, legend), 1u);
  CHECK(reply.ends_with(legend));
  CHECK(!has(reply, "<span"));
}

TEST_CASE("web errors: symbols that class frames shade the application's in HTML and mute the "
          "platform's") {
  fixture f;
  classed_page_t page;
  web::router<api, sleeper, classed_page_t> r(f.sleep, page);
  std::string reply;
  REQUIRE(f.run(exchange(f, r, get("/raise"), &reply)));
  CHECK(has(reply, "</title><style>.platform{"));
  CHECK(has(reply, "</style></head>\n"));
  CHECK(has(reply, "trace (the throw first):\n<span class=\"platform\">"));
  const std::string_view mine = line_of(reply, " raise_route+0x");
  // After the platform span's opening when it is the first frame (Clang's).
  CHECK(has(std::string(mine), "<span class=\"app\">  #"));
  CHECK(has(std::string(mine), " * 0x"));
  CHECK(mine.ends_with("</span>"));
  const std::size_t named = count_of(reply, " raise_route+0x");
  CHECK_EQ(count_of(reply, "<span class=\"app\">"), named);
  CHECK_EQ(count_of(reply, "<span class=\"platform\">"), 1u);
  CHECK_EQ(count_of(reply, "</span>"), named + 1);
  CHECK(has(reply, "</span>" + std::string(legend) + "</pre></body></html>\n"));
}

TEST_CASE("web errors: a folded frame's name is escaped and cut as any text is") {
  fixture f;
  hostile_page_t page;
  web::router<api, sleeper, hostile_page_t> r(f.sleep, page);
  std::string reply;
  REQUIRE(f.run(exchange(f, r, get("/raise"), &reply)));
  const std::string_view escaped =
      "&lt;/details&gt;&lt;img src=x onerror=&#39;a(&quot;&amp;&quot;)&#39;&gt;nnn";
  REQUIRE(has(reply, "<details>"));
  const std::string fold = reply.substr(reply.find("<details>"));
  CHECK(has(fold.substr(0, fold.find("</details>")), escaped));
  CHECK(!has(reply, "<img"));
  CHECK(!has(reply, "TAIL"));
  // Only the page's own end tags close a fold.
  CHECK_EQ(count_of(reply, "</details>"), count_of(reply, "<details>"));
}

TEST_CASE("web errors: an awaited frame is classed by its coroutine") {
  fixture f;
  classed_page_t page;
  web::router<api, sleeper, classed_page_t> r(f.sleep, page);
  std::string reply;
  REQUIRE(f.run(exchange(f, r, get("/awaits", "text/plain"), &reply)));
  const std::string_view handler = line_of(reply, " awaits_route(sleeper&) (awaited)");
  REQUIRE(!handler.empty());
  CHECK(has(std::string(handler), " * 0x"));
  const std::string_view inner = line_of(reply, " one_deep(sleeper&) (awaited)");
  REQUIRE(!inner.empty());
  CHECK(!has(std::string(inner), " * "));
  CHECK_EQ(count_of(reply, " * 0x"), 1u);
  CHECK(has(reply, legend));
}

TEST_CASE("web errors: symbols that cannot class frames give no marks, style or legend") {
  fixture f;
  unclassed_page_t unclassed;
  web::router<api, sleeper, unclassed_page_t> r(f.sleep, unclassed);
  page_t page; // symbols with no origin_at
  web::router<api, sleeper, page_t> q(f.sleep, page);
  for (const std::string_view accept : {"text/html", "text/plain"}) {
    std::string a;
    std::string b;
    REQUIRE(f.run(exchange(f, r, get("/raise", accept), &a)));
    REQUIRE(f.run(exchange(f, q, get("/raise", accept), &b)));
    for (const std::string& reply : {a, b}) {
      CHECK(has(reply, " raise_route+0x"));
      CHECK(!has(reply, " * 0x"));
      CHECK(!has(reply, "the platform's"));
      CHECK(!has(reply, "<style"));
      CHECK(!has(reply, "<span"));
    }
  }
}

TEST_CASE("web errors: a wrapped failure shows its cause under caused by, with the cause's "
          "own trace and the frames both share said once") {
  fixture f;
  imaged_page_t page;
  web::router<api, sleeper, imaged_page_t> r(f.sleep, page);
  std::string reply;
  REQUIRE(f.run(exchange(f, r, get("/nested", "text/plain"), &reply)));
  CHECK(reply.starts_with(status_500));
  const std::size_t outer = reply.find("what: wrapped <once>\n");
  const std::size_t cause = reply.find("caused by: vtr::io_failure\n");
  REQUIRE(outer != std::string::npos);
  REQUIRE(cause != std::string::npos);
  CHECK(outer < cause);
  CHECK_EQ(count_of(reply, "trace (the throw first):\n"), 2u);
  CHECK_EQ(count_of(reply, "image: "), 1u);
  const std::string_view below = std::string_view(reply).substr(cause);
  CHECK(below.starts_with("caused by: vtr::io_failure\ncode: I/O failure\n"
                          "domain: demo (detail 9)\nwhat: stuck <&> \"here\"\n"
                          "trace (the throw first):\n  #0 0x"));
  // The cause's own frames: raise_route's, which the outer trace does not hold.
  CHECK(!has(reply.substr(0, cause), " raise_route+0x"));
  CHECK(has(std::string(below), " raise_route+0x"));
  // The frames from nested_route outward are the outer trace's too: one line for them.
  const std::string_view shared = line_of(below, " frames as above)");
  REQUIRE(!shared.empty());
  CHECK(shared.starts_with("  ("));
  CHECK(!has(reply, "caused by: a type"));
  CHECK(!has(reply, "(more causes not shown)"));
}

TEST_CASE("web errors: a nest is named by the class it was made around, not the runtime's "
          "nest type") {
  fixture f;
  web::basic_error_page<web::no_symbols> page; // types by their mangled names
  web::router<api, sleeper, web::basic_error_page<web::no_symbols>> r(f.sleep, page);
  std::string reply;
  REQUIRE(f.run(exchange(f, r, get("/nested", "text/plain"), &reply)));
  const std::string_view line = line_of(reply, "exception: ");
  CHECK(line.ends_with(typeid(wrapped_error).name()));
  CHECK(!has(reply, "_Nested_exception"));
}

TEST_CASE("web errors: two wraps show both causes, outermost first, each with a trace") {
  fixture f;
  page_t page;
  web::router<api, sleeper, page_t> r(f.sleep, page);
  std::string reply;
  REQUIRE(f.run(exchange(f, r, get("/twice", "text/plain"), &reply)));
  const std::size_t first = reply.find("what: wrapped twice\n");
  const std::size_t second = reply.find("what: wrapped <once>\n");
  const std::size_t third = reply.find("caused by: vtr::io_failure\n");
  REQUIRE(first != std::string::npos);
  REQUIRE(second != std::string::npos);
  REQUIRE(third != std::string::npos);
  CHECK(first < second);
  CHECK(second < third);
  CHECK_EQ(count_of(reply, "caused by: "), 2u);
  CHECK_EQ(count_of(reply, "trace (the throw first):\n"), 3u);
}

TEST_CASE("web errors: a wrap's cause of a type not derived from std::exception is named so") {
  fixture f;
  page_t page;
  web::router<api, sleeper, page_t> r(f.sleep, page);
  std::string reply;
  REQUIRE(f.run(exchange(f, r, get("/nested_int", "text/plain"), &reply)));
  CHECK(has(reply, "what: wrapped <once>\n"));
  CHECK_EQ(count_of(reply, "trace (the throw first):\n"), 1u);
  CHECK(has(reply, "caused by: a type not derived from std::exception\n"));
}

TEST_CASE("web errors: a nest deeper than the page names says the rest were left out") {
  fixture f;
  page_t page;
  web::router<api, sleeper, page_t> r(f.sleep, page);
  std::string reply;
  REQUIRE(f.run(exchange(f, r, get("/many", "text/plain"), &reply)));
  CHECK(reply.starts_with(status_500));
  CHECK_EQ(count_of(reply, "caused by: "), 3u);
  CHECK_EQ(count_of(reply, "trace (the throw first):\n"), 4u);
  CHECK(has(reply, "(more causes not shown)\n"));
  CHECK(!has(reply, "vtr::out_of_space"));
}

TEST_CASE("web errors: a page with causes longer than the response buffer arrives whole") {
  fixture f;
  long_page_t page;
  web::router<api, sleeper, long_page_t> r(f.sleep, page);
  std::string reply;
  REQUIRE(f.run(exchange(f, r, get("/many"), &reply)));
  CHECK(reply.starts_with(status_500));
  const std::size_t head_end = reply.find("\r\n\r\n");
  REQUIRE(head_end != std::string::npos);
  const std::string body = reply.substr(head_end + 4);
  CHECK(body.size() > f.resp_pool.buffer_size()); // past the response buffer
  CHECK(has(reply, "Content-Length: " + std::to_string(body.size()) + "\r\n"));
  CHECK(body.starts_with("<!DOCTYPE html>\n"));
  CHECK(body.ends_with("</pre></body></html>\n"));
  CHECK_EQ(count_of(body, "caused by: "), 3u);
  CHECK_EQ(count_of(body, "trace (the throw first):\n"), 4u);
  CHECK(has(body, "(more causes not shown)\n"));
}

TEST_CASE("web errors: a page with no buffer left for the rest says it was left out") {
  fixture f;
  f.sleep.starve = &f.resp_pool;
  long_page_t page;
  web::router<api, sleeper, long_page_t> r(f.sleep, page);
  std::string reply;
  REQUIRE(f.run(exchange(f, r, get("/starved"), &reply)));
  f.sleep.held.clear();
  CHECK(reply.starts_with(status_500));
  CHECK(has(reply, "Content-Type: text/plain; charset=utf-8\r\n"));
  CHECK(reply.ends_with("\r\n\r\n500 Internal Server Error\n\n"
                        "(the page was left out: no memory for it)\n"));
  CHECK(!has(reply, "caused by: "));
}

TEST_CASE("web errors: a wrapped coroutine failure shows the cause's awaited frames, those it "
          "shares with the wrapper's said once") {
  fixture f;
  awaited_page_t page;
  web::router<api, sleeper, awaited_page_t> r(f.sleep, page);
  std::string reply;
  REQUIRE(f.run(exchange(f, r, get("/awaited_nest", "text/plain"), &reply)));
  const std::size_t cause = reply.find("caused by: vtr::state_conflict\n");
  REQUIRE(cause != std::string::npos);
  const std::string below = reply.substr(cause);
  // The cause left one_deep first; the server's coroutines awaiting the handler are the
  // wrapper's too, so they are one line.
  CHECK(has(below, " one_deep(sleeper&) (awaited)\n"));
  CHECK(!has(reply.substr(0, cause), " one_deep(sleeper&) (awaited)\n"));
  CHECK(has(below, " awaited frames as above)\n"));
  CHECK(has(reply.substr(0, cause), " (awaited)\n"));
}

TEST_CASE("web errors: a classed page with causes has one legend, its spans closed") {
  fixture f;
  classed_page_t page;
  web::router<api, sleeper, classed_page_t> r(f.sleep, page);
  std::string reply;
  REQUIRE(f.run(exchange(f, r, get("/nested"), &reply)));
  CHECK(has(reply, "caused by: vtr::io_failure\n"));
  CHECK_EQ(count_of(reply, legend), 1u);
  CHECK_EQ(count_of(reply, "<span class=\"platform\">"), 2u);
  CHECK_EQ(count_of(reply, "</span>"), count_of(reply, "<span"));
  CHECK(has(reply, "</span>" + std::string(legend) + "</pre></body></html>\n"));
  // The cause's raise_route frame is the application's.
  const std::string_view mine = line_of(reply, " raise_route+0x");
  CHECK(has(std::string(mine), " * 0x"));
}

TEST_CASE("web errors: a cause's frames are elided only from where the two traces meet, "
          "not at an earlier frame they share") {
  fixture f;
  page_t page;
  web::router<api, sleeper, page_t> r(f.sleep, page);
  std::string reply;
  REQUIRE(f.run(exchange(f, r, get("/recursion", "text/plain"), &reply)));
  const std::size_t cause = reply.find("caused by: vtr::out_of_space\n");
  REQUIRE(cause != std::string::npos);
  const std::string below = reply.substr(cause);
  // Below the cause's own frames, the wrapper's caller's, the route's and the server's are
  // the wrapper's too: more than one.
  const std::size_t open = below.find("\n  (");
  REQUIRE(open != std::string::npos);
  const std::size_t elided = std::stoul(below.substr(open + 4));
  CHECK(below.substr(open + 4).find(" frames as above)") != std::string::npos);
  CHECK(elided >= 2u);
  // The raise's frame, its site in the bottom call and the two calls below the wrapper's
  // are the cause's own; the wrapper's caller's call is where the two meet.
  CHECK(has(below, "  #3 0x"));
  CHECK(!has(below, "  #4 0x"));
}

TEST_CASE("web errors: a nest with no trace of its own is classed by its cause's") {
  fixture f;
  classed_page_t page;
  web::router<api, sleeper, classed_page_t> r(f.sleep, page);
  std::string reply;
  REQUIRE(f.run(exchange(f, r, get("/made_nest", "text/plain"), &reply)));
  const std::size_t cause = reply.find("caused by: vtr::io_failure\n");
  REQUIRE(cause != std::string::npos);
  CHECK(has(reply.substr(0, cause), "trace: none (never thrown, or its record overwritten)\n"));
  CHECK(has(reply.substr(cause), " * 0x"));
  CHECK(reply.ends_with(legend));
}

TEST_CASE("web errors: an application's own error handler answers every failure") {
  fixture f;
  json_errors mine;
  web::router<api, json_errors, sleeper> r(mine, f.sleep);
  std::string reply;
  REQUIRE(f.run(exchange(f, r, get("/raise") + get("/int") + get("/plain"), &reply)));
  CHECK(reply.starts_with("HTTP/1.1 503 Service Unavailable\r\n"));
  CHECK(has(reply, "Content-Type: application/json\r\n"));
  CHECK(has(reply, "{\"failed\":\"/raise\"}"));
  CHECK(has(reply, "{\"failed\":\"/int\"}"));
  CHECK(reply.ends_with("plain\n"));
  CHECK_EQ(mine.answered, 2);
  CHECK_EQ(mine.not_std, 1);
  CHECK_EQ(r.stats().failures, 2u);
}

TEST_CASE("web errors: a router without an error handler answers a bare 500") {
  fixture f;
  web::router<plain_api> r;
  static_assert(!answers_failures<web::router<plain_api>>);
  static_assert(answers_failures<web::router<api, sleeper, page_t>>);
  std::string reply;
  REQUIRE(f.run(exchange(f, r, get("/raise"), &reply)));
  CHECK(reply.starts_with(status_500));
  CHECK(has(reply, "Content-Length: 0\r\n"));
  CHECK(!has(reply, "stuck"));
}
