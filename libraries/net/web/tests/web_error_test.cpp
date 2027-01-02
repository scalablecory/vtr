// Error handlers (errors.hpp, decision 0105) served by http's connection over simulated
// streams: the default page as HTML and as plain text, its escaping, the trace of a throw
// named by the page's symbols and marked by their classes, a failure that is not a vtr::failure
// or not a std::exception, one never thrown, a coroutine handler's, an application's handler, no
// handler. The run loop and the exchange are mirrored from web_serve_test.cpp: change both.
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
#include <vtr/allocators/limited.hpp>
#include <vtr/arena/testing/memory.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/coro/async_frame.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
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
  bool waiting = false; // /slow is in its sleep
};
web::handler_task<std::string_view> coro_route(sleeper& s, web::arena& arena) {
  (void)arena;
  (void)co_await s.ex->sleep_for(milliseconds(10));
  vtr::raise<vtr::state_conflict>(vtr::errc::exists);
}

// The function naming each coroutine of /awaits (vtr::frame_function of its frame), as
// each saw it: what the record's awaited part holds for it.
std::uintptr_t awaited_functions[3]{};
#if VTR_ASYNC_FRAMES
// With the full tier, where the coroutine awaiting each waits for it: the return address its
// header's `site` holds.
std::uintptr_t awaited_sites[3]{};
#endif
// one_deep's resume function, the first word of its frame: its calls return into it.
std::uintptr_t one_deep_resume = 0;
struct own_frame {
  std::uintptr_t* out;
  bool await_ready() noexcept { return false; }
  bool await_suspend(std::coroutine_handle<> self) noexcept {
    *out = vtr::frame_function(self.address());
    if (out == &awaited_functions[0])
      std::memcpy(&one_deep_resume, self.address(), sizeof one_deep_resume);
#if VTR_ASYNC_FRAMES
    awaited_sites[out - awaited_functions] =
        std::coroutine_handle<vtr::async_frame>::from_address(self.address()).promise().site;
#endif
    return false;
  }
  void await_resume() noexcept {}
};
// What the record holds for /awaits' coroutine `i` (one_deep, two_deep, awaits_route): the
// running one's frame function; a waiting one's too, or with the full tier the place it waits
// in, one byte into its call.
std::uintptr_t awaited_entry(std::size_t i) {
#if VTR_ASYNC_FRAMES
  if (i != 0)
    return awaited_sites[i - 1] - 1;
#endif
  return awaited_functions[i];
}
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
[[gnu::noinline]] std::string_view int_twice_route() {
  try {
    nested_int_route();
  } catch (const wrapped_error&) {
    std::throw_with_nested(rewrapped_error{});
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
// /many with every response buffer taken first, so the page finds none past its first.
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
    : web::routes<
          web::get<"/raise", raise_route>, web::get<"/std", std_route>, web::get<"/int", int_route>,
          web::get<"/made", made_route>, web::get<"/plain", plain>, web::get<"/coro", coro_route>,
          web::get<"/long", long_route>, web::get<"/deep", deep_route>,
          web::get<"/awaits", awaits_route>, web::get<"/nested", nested_route>,
          web::get<"/twice", twice_route>, web::get<"/nested_int", nested_int_route>,
          web::get<"/int_twice", int_twice_route>, web::get<"/many", many_route>,
          web::get<"/awaited_nest", awaited_nest_route>, web::get<"/made_nest", made_nest_route>,
          web::get<"/recursion", recursion_route>, web::get<"/starved", starved_route>> {};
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
  vtr::alloc::limited<> pages{64 * 1024}; // /starved reaches it
  vtr::paged_buffer_pool<vtr::alloc::allocator_ref<vtr::alloc::limited<>>> resp_pool{4096, pages};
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
      if (awaited_functions[i] != 0 && pc - 1 == awaited_entry(i)) {
        // A function's start, or a place inside it where it waits.
        out_offset = awaited_entry(i) == awaited_functions[i] ? 1 : 0x40;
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

// Also names one_deep's calls, by its resume function, and classes it as the application's:
// the coroutine that runs when /awaits fails.
struct running_symbols : classed_symbols {
  static std::string_view function_at(std::uintptr_t pc, std::span<char> out,
                                      std::uintptr_t& out_offset) noexcept {
    // The other coroutines' functions may lie within the range that is taken for this one's:
    // its destroy function ends it, AddressSanitizer's instrumentation stretching the resume
    // function past a fixed bound.
    const std::string_view known = classed_symbols::function_at(pc, out, out_offset);
    const std::uintptr_t end =
        awaited_functions[0] > one_deep_resume ? awaited_functions[0] : one_deep_resume + 1024;
    if (!known.empty() || one_deep_resume == 0 || pc <= one_deep_resume || pc >= end)
      return known;
    out_offset = pc - one_deep_resume;
    return "one_deep(sleeper&)";
  }
  static web::frame_origin origin_at(std::uintptr_t pc) noexcept {
    std::uintptr_t offset = 0;
    char out[64];
    return function_at(pc, out, offset).starts_with("one_deep") ? web::frame_origin::application
                                                                : classed_symbols::origin_at(pc);
  }
};
using running_page_t = web::basic_error_page<running_symbols>;

// Knows the application's calls by file and line, and the text of the lines, which holds
// markup; asked for a frame of the platform's it would answer too.
struct placed_symbols : classed_symbols {
  static std::string_view place_at(std::uintptr_t pc, std::uint32_t level,
                                   std::span<char> out) noexcept {
    (void)pc;
    (void)level;
    std::copy_n("a<b>.cpp:12", 11, out.begin());
    return {out.data(), 11};
  }
  static std::string_view source_at(std::uintptr_t pc, std::uint32_t level) noexcept {
    (void)pc;
    (void)level;
    return "raise<io>(\"&\");";
  }
};
static_assert(web::symbol_source<placed_symbols>);
// The same places and lines, and one_deep, the coroutine that runs at /awaits' throw, is the
// application's too.
struct placed_running_symbols : running_symbols {
  static std::string_view place_at(std::uintptr_t pc, std::uint32_t level,
                                   std::span<char> out) noexcept {
    return placed_symbols::place_at(pc, level, out);
  }
  static std::string_view source_at(std::uintptr_t pc, std::uint32_t level) noexcept {
    return placed_symbols::source_at(pc, level);
  }
};
using placed_running_page_t = web::basic_error_page<placed_running_symbols>;
using placed_page_t = web::basic_error_page<placed_symbols>;

// Two of the application's functions are inlined where raise_route's frame is: check<int>()
// into handler(), and that into raise_route, which is the application's or, when `Holder` is
// platform, a router of the platform's. Each has a place and a source line of its own.
template <web::frame_origin Holder>
struct inlined_symbols : classed_symbols {
  static bool raises(std::uintptr_t pc) noexcept {
    std::uintptr_t offset = 0;
    char out[64];
    return function_at(pc, out, offset) == "raise_route";
  }
  static web::frame_origin origin_at(std::uintptr_t pc) noexcept {
    return raises(pc) ? Holder : web::frame_origin::platform;
  }
  static std::string_view inlined_at(std::uintptr_t pc, std::uint32_t level,
                                     std::span<char> out) noexcept {
    constexpr std::string_view names[] = {"check<int>()", "handler()"};
    if (!raises(pc) || level >= 2)
      return {};
    return {out.data(), names[level].copy(out.data(), out.size())};
  }
  static std::string_view place_at(std::uintptr_t pc, std::uint32_t level,
                                   std::span<char> out) noexcept {
    (void)out;
    constexpr std::string_view places[] = {"app.cpp:10", "app.cpp:20", "app.cpp:30"};
    return raises(pc) && level < 3 ? places[level] : std::string_view();
  }
  static std::string_view source_at(std::uintptr_t pc, std::uint32_t level) noexcept {
    constexpr std::string_view rows[] = {"throw &x;", "check<int>();", "handler();"};
    return raises(pc) && level < 3 ? rows[level] : std::string_view();
  }
};
using inlined_page_t = web::basic_error_page<inlined_symbols<web::frame_origin::platform>>;
using inlined_own_page_t = web::basic_error_page<inlined_symbols<web::frame_origin::application>>;
using sourceless_page_t = web::basic_error_page_without_source<placed_symbols>;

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

constexpr std::string_view root_cause = "\nthrown while handling this, the root cause:\n";
constexpr std::string_view a_cause = "\nthrown while handling this:\n";
constexpr std::string_view page_end = "</pre></details></body></html>\n";
// What says how a page that classes frames marks them, in the text and in the layout.
constexpr std::string_view legend = " (*: the application's own code):\n";
constexpr std::string_view shading = " (shaded: the application's own code):</h2>\n";

// An address as the page writes it: "0x" and lowercase hex digits.
std::string hex(std::uintptr_t value) {
  std::string digits;
  do {
    digits.insert(digits.begin(), "0123456789abcdef"[value % 16]);
    value /= 16;
  } while (value != 0);
  return "0x" + digits;
}
// The layout of an HTML page: what is before its text.
std::string layout_of(const std::string& page) {
  return page.substr(0, page.find("<details class=\"raw\">"));
}
// Its headings, one a line, "1 " or "2 " for their level, without the markup in them: what
// a screen reader lists.
std::string headings_of(const std::string& page) {
  std::string out;
  for (std::size_t at = page.find("<h"); at != std::string::npos; at = page.find("<h", at + 1)) {
    if (page[at + 2] < '1' || page[at + 2] > '6')
      continue;
    out += page[at + 2];
    out += ' ';
    const std::size_t end = page.find("</h", at);
    bool tag = false;
    for (const char c : page.substr(at, end - at)) {
      tag = tag || c == '<';
      if (!tag)
        out += c;
      tag = tag && c != '>';
    }
    out += '\n';
  }
  return out;
}

// `Page` of nested_route's failure, written in the handler that caught it.
template <class Page>
std::string page_of_nest() {
  vtr::fixed_buffer_pool<16384, 1> pool;
  vtr::lease buffer = pool.try_acquire(http::response::header_room);
  http::response rs(buffer);
  http::request_head head{};
  head.method = "GET";
  head.target = "/nested";
  Page page;
  try {
    wrap_raise_fn();
  } catch (const std::exception& e) {
    page.answer_failure(head, &e, rs);
  }
  const auto bytes = buffer.bytes();
  return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}

// An application that switches its page off while it runs.
std::string_view hide_route(placed_page_t& page) {
  page.shown = false;
  return "hidden\n";
}
web::handler_task<std::string_view> slow_route(sleeper& s, web::arena& arena) {
  (void)arena;
  s.waiting = true;
  (void)co_await s.ex->sleep_for(seconds(1));
  vtr::raise<vtr::state_conflict>(vtr::errc::exists);
}
struct switch_api : web::routes<web::get<"/hide", hide_route>, web::get<"/slow", slow_route>> {};

// Whether `Page` has the run-time switch of its source lines.
template <class Page>
concept has_source_lines_field = requires(Page& page) { page.source_lines; };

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
  CHECK(has(reply, "calls, the latest first:\n  #0 0x"));
  CHECK(has(reply, " raise_route+0x"));
  CHECK(has(reply, page_end));
  // The layout above that text: what() as the heading, then the type, the code and the calls.
  CHECK(has(reply, "<p><i>500 Internal Server Error: GET /raise</i></p>\n"
                   "<h1>stuck &lt;&amp;&gt; &quot;here&quot;</h1>\n"
                   "<p><b>vtr::io_failure</b></p>\n"
                   "<p>code: I/O failure</p>\n<p>domain: demo (detail 9)</p>\n"
                   "<h2 class=\"led\">The calls that led to <b>vtr::io_failure</b>, the latest "
                   "first:</h2>\n<div>"));
  CHECK(has(reply, "<div>raise_route</div>\n"));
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
  CHECK(has(reply, "domain: demo (detail 9)\n\n"
                   "image: build 0123abcd at 0x0000000010000000\n"
                   "calls, the latest first:\n"));
  CHECK(!has(layout_of(reply), "0123abcd"));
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
  CHECK(has(reply, "<h1>&lt;script&gt;alert(1)&lt;/script&gt;</h1>\n"));
  CHECK(has(reply, "calls, the latest first:\n  #0 0x"));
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
  CHECK(has(reply, "calls: none (never thrown, or its record overwritten)\n"));
  CHECK(has(reply, "<h2 class=\"led\">The calls that led to <b>peer_text_error</b> are not known "
                   "(never thrown, or its record overwritten)</h2>\n"));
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
  CHECK(has(reply, page_end));
}

TEST_CASE("web errors: a trace deeper than the record says its deeper frames were not kept") {
  fixture f;
  page_t page;
  web::router<api, sleeper, page_t> r(f.sleep, page);
  std::string reply;
  REQUIRE(f.run(exchange(f, r, get("/deep"), &reply)));
  CHECK(has(reply, "exception: vtr::out_of_space\n"));
  const std::string calls = reply.substr(0, reply.find("its coroutines"));
  CHECK(has(calls, "  #15 0x"));
  CHECK(!has(calls, "  #16 0x"));
  CHECK(has(calls, "\n  (deeper frames not kept)\n"));
#if VTR_ASYNC_FRAMES
  // The server's coroutines that ran the handler follow, numbered on.
  CHECK(has(reply, "\n  (deeper frames not kept)\nits coroutines, the running one first, each "
                   "awaited by the next:\n  #16 0x"));
#else
  CHECK(!has(reply, "its coroutines"));
#endif
  CHECK(has(reply, "<p class=\"by\">(deeper frames not kept)</p>\n"));
}

TEST_CASE("web errors: a thrown type not derived from std::exception is named as such") {
  fixture f;
  page_t page;
  web::router<api, sleeper, page_t> r(f.sleep, page);
  std::string reply;
  REQUIRE(f.run(exchange(f, r, get("/int"), &reply)));
  CHECK(reply.starts_with(status_500));
  CHECK(has(reply, "exception: a type not derived from std::exception\n"));
  CHECK(has(reply, "<h1>a type not derived from std::exception</h1>\n"));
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
  // The layout does not say the code again below a heading that is only its text.
  CHECK(has(reply, "<h1>exists</h1>\n<p><b>vtr::state_conflict</b></p>\n<h2"));
  CHECK(has(reply, "calls, the latest first:\n  #0 0x"));
  // The handler's own boundary gave the record the coroutines awaiting it. No call is known by
  // the running one's name here, so the layout lists them all as coroutines.
  CHECK(has(reply, "its coroutines, the running one first, each awaited by the next:\n  #"));
  CHECK(has(reply, " (awaited)\n"));
  CHECK(has(reply, "<p class=\"by\">in coroutines, each awaited by the next</p>\n<div>"));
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
  const std::size_t trace_at = reply.find("calls, the latest first:\n  #0 0x");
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
  // Each line's address is what the record holds for that coroutine: the running one's
  // function, and with the full tier each waiting one's await, a place inside its function.
  CHECK(has(reply, " " + hex(awaited_entry(0)) + " one_deep(sleeper&) (awaited)\n"));
  CHECK(has(reply, " " + hex(awaited_entry(1)) + " two_deep(sleeper&) (awaited)\n"));
  CHECK(has(reply, " " + hex(awaited_entry(2)) + " awaits_route(sleeper&) (awaited)\n"));
#if VTR_ASYNC_FRAMES
  CHECK(awaited_entry(1) != awaited_functions[1]);
  CHECK(awaited_entry(2) != awaited_functions[2]);
  CHECK(awaited_entry(1) != awaited_entry(2));
#endif
}

TEST_CASE("web errors: symbols that class frames star the application's in plain text, under "
          "a legend") {
  fixture f;
  classed_page_t page;
  web::router<api, sleeper, classed_page_t> r(f.sleep, page);
  std::string whole;
  REQUIRE(f.run(exchange(f, r, get("/raise", "text/plain"), &whole)));
  // The line that says where it was thrown is above the calls, with no star.
  CHECK(has(whole, "\nthrown from: raise_route+0x"));
  const std::size_t calls = whole.find("calls, the latest first");
  REQUIRE(calls != std::string::npos);
  const std::string reply = whole.substr(calls);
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
  CHECK(!has(reply, "<"));
}

TEST_CASE("web errors: symbols that class frames shade the application's in HTML and fold the "
          "platform's, counted, those in a row together") {
  fixture f;
  classed_page_t page;
  web::router<api, sleeper, classed_page_t> r(f.sleep, page);
  std::string reply;
  REQUIRE(f.run(exchange(f, r, get("/raise"), &reply)));
  const std::string layout = layout_of(reply);
  CHECK(has(layout, "<p><b>vtr::io_failure</b> <i>thrown from</i> <b>raise_route</b></p>\n"));
  CHECK_EQ(count_of(layout, shading), 1u);
  CHECK(has(layout, "<div class=\"app\"><b>raise_route</b></div>\n"));
  // One or two frames bear the name (as in the text), each a line of its own.
  const std::string text = reply.substr(layout.size());
  const std::size_t calls = text.find("calls, the latest first");
  REQUIRE(calls != std::string::npos);
  CHECK_EQ(count_of(layout, "<div class=\"app\">"),
           count_of(text.substr(calls), " raise_route+0x"));
  CHECK_EQ(count_of(layout, "<div>"), 0u);
  // The calls below it, all the platform's, are one fold, which counts its lines.
  const std::size_t last = layout.find("<details><summary>", layout.rfind("<div class=\"app\">"));
  REQUIRE(last != std::string::npos);
  const std::string fold = layout.substr(last + std::string_view("<details><summary>").size());
#if VTR_ASYNC_FRAMES
  // With the full tier the server's coroutines that ran the handler follow, a fold of their
  // own: none is known by name among the calls, so none is the running one.
  CHECK(has(fold, "</pre></details>\n<p class=\"by\">in coroutines, each awaited by the next</p>\n"
                  "<details><summary>"));
  CHECK(has(fold, " platform coroutines</summary><pre>"));
#else
  CHECK_EQ(last, layout.rfind("<details><summary>"));
#endif
  const std::size_t named = std::stoul(fold);
  CHECK(named > 1u);
  CHECK(fold.starts_with(std::to_string(named) + " platform calls</summary><pre>0x"));
  CHECK_EQ(count_of(fold.substr(0, fold.find("</pre>")), "\n"), named);
  CHECK_EQ(count_of(reply, "</details>"), count_of(reply, "<details"));
}

TEST_CASE("web errors: the layout of a coroutine's failure lists its calls, the coroutines that "
          "await it, then what ran them") {
  fixture f;
  running_page_t page;
  web::router<api, sleeper, running_page_t> r(f.sleep, page);
  std::string reply;
  REQUIRE(f.run(exchange(f, r, get("/awaits"), &reply)));
  const std::string layout = layout_of(reply);
  // The running coroutine is a call; it is not listed again among those that await.
  CHECK(has(layout, "<div class=\"app\"><b>one_deep(sleeper&amp;)</b></div>\n"
                    "<p class=\"by\">awaited by</p>\n"
                    "<details><summary>1 platform coroutine</summary><pre>two_deep(sleeper&amp;)\n"
                    "</pre></details>\n"
                    "<div class=\"app\"><b>awaits_route(sleeper&amp;)</b></div>\n"
                    "<details><summary>"));
  CHECK(has(layout, "</pre></details>\n<p class=\"by\">run by</p>\n<details><summary>"));
  CHECK(!has(layout, "in coroutines"));
  // The text keeps both lists whole, with the word that symbolize.py knows an awaited one by.
  CHECK(has(reply, " one_deep(sleeper&amp;) (awaited)\n"));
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
  CHECK(has(reply.substr(layout_of(reply).size()), escaped)); // and in the text at the end
  CHECK(!has(reply, "<img"));
  CHECK(!has(reply, "TAIL"));
  // Only the page's own end tags close a fold.
  CHECK_EQ(count_of(reply, "</details>"), count_of(reply, "<details"));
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

TEST_CASE("web errors: symbols that cannot class frames give no marks, folds or legend") {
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
      CHECK(!has(reply, "the application's own code"));
      CHECK(!has(reply, "thrown from"));
      CHECK(!has(reply, "class=\"app\""));
      CHECK(!has(reply, " platform "));
    }
  }
}

TEST_CASE("web errors: a wrapped failure is said to be thrown while handling its cause, which "
          "has a trace of its own, the frames both share said once") {
  fixture f;
  imaged_page_t page;
  web::router<api, sleeper, imaged_page_t> r(f.sleep, page);
  std::string reply;
  REQUIRE(f.run(exchange(f, r, get("/nested", "text/plain"), &reply)));
  CHECK(reply.starts_with(status_500));
  const std::size_t outer = reply.find("what: wrapped <once>\n");
  const std::size_t cause = reply.find(root_cause);
  REQUIRE(outer != std::string::npos);
  REQUIRE(cause != std::string::npos);
  CHECK(outer < cause);
  CHECK_EQ(count_of(reply, "calls, the latest first:\n"), 2u);
  CHECK_EQ(count_of(reply, "image: "), 1u);
  const std::string_view below = std::string_view(reply).substr(cause + root_cause.size());
  CHECK(below.starts_with("exception: vtr::io_failure\nwhat: stuck <&> \"here\"\n"
                          "code: I/O failure\ndomain: demo (detail 9)\n\n"
                          "calls, the latest first:\n  #0 0x"));
  // The cause's own frames: raise_route's, which the outer trace does not hold.
  CHECK(!has(reply.substr(0, cause), " raise_route+0x"));
  CHECK(has(std::string(below), " raise_route+0x"));
  // The frames from nested_route outward are the outer trace's too: one line for them.
  const std::string_view shared = line_of(below, " calls as above)");
  REQUIRE(!shared.empty());
  CHECK(shared.starts_with("  (from here the same "));
  CHECK(!has(reply, "thrown while handling a type"));
  CHECK(!has(reply, "(more causes not shown)"));
}

TEST_CASE("web errors: the layout of a wrapped failure says first how the two relate, then the "
          "calls of the one thrown first, whole, then the other's own") {
  fixture f;
  placed_page_t page;
  web::router<api, sleeper, placed_page_t> r(f.sleep, page);
  std::string reply;
  REQUIRE(f.run(exchange(f, r, get("/nested"), &reply)));
  const std::string layout = layout_of(reply);
  // The cause stands inside the exception that was thrown while it was handled.
  CHECK(has(layout, "<h1>wrapped &lt;once&gt;</h1>\n<p><b>peer_text_error</b></p>\n"
                    "<section><p>It was thrown while handling this, the root cause:</p>\n"
                    "<h2>stuck &lt;&amp;&gt; &quot;here&quot;</h2>\n"
                    "<p><b>vtr::io_failure</b> <i>thrown from</i> <b>raise_route</b> at <b>"));
  CHECK_EQ(count_of(layout, "</section>"), count_of(layout, "<section>"));
  // What a screen reader lists: no level is left out, and the shading is explained once,
  // where it first is.
  CHECK_EQ(headings_of(layout), std::string("1 wrapped &lt;once&gt;\n"
                                            "2 stuck &lt;&amp;&gt; &quot;here&quot;\n"
                                            "2 The calls that led to vtr::io_failure, the latest "
                                            "first (shaded: the application's own code):\n"
                                            "2 The calls that led to peer_text_error, the latest "
                                            "first:\n"));
}

TEST_CASE("web errors: the layout's second list of calls ends where it meets the first, naming "
          "the function there when that is in sight") {
  // Called without a server, whose calls alone can fill a record.
  const std::string marked = layout_of(page_of_nest<placed_page_t>());
  CHECK(marked.ends_with("<p class=\"by\">the platform, as above</p>\n")); // folded in the first
  CHECK_EQ(count_of(marked, "as above"), 1u);
  CHECK(!has(marked, "not kept"));
  const std::string unmarked = layout_of(page_of_nest<page_t>());
  CHECK(unmarked.ends_with("</b>, and from there as above</p>\n"));
  CHECK(!has(unmarked, "the platform"));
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
  const std::size_t third = reply.find("exception: vtr::io_failure\n");
  REQUIRE(first != std::string::npos);
  REQUIRE(second != std::string::npos);
  REQUIRE(third != std::string::npos);
  CHECK(first < second);
  CHECK(second < third);
  // Only the last is called the root cause, in the text and in the layout.
  CHECK_EQ(count_of(reply, a_cause), 1u);
  CHECK_EQ(count_of(reply, root_cause), 1u);
  CHECK(reply.find(a_cause) < reply.find(root_cause));
  CHECK_EQ(count_of(reply, "calls, the latest first:\n"), 3u);
  std::string html;
  REQUIRE(f.run(exchange(f, r, get("/twice"), &html)));
  const std::size_t once = html.find("<p>It was thrown while handling this:</p>\n");
  const std::size_t root = html.find("<p>It was thrown while handling this, the root cause:</p>\n");
  REQUIRE(once != std::string::npos);
  REQUIRE(root != std::string::npos);
  CHECK(once < root);
  // The calls are the other way round: the first thrown first.
  CHECK(html.find("led to <b>vtr::io_failure</b>") < html.find("led to <b>peer_text_error</b>"));
}

TEST_CASE("web errors: a wrap's cause of a type not derived from std::exception is named so") {
  fixture f;
  page_t page;
  web::router<api, sleeper, page_t> r(f.sleep, page);
  std::string reply;
  REQUIRE(f.run(exchange(f, r, get("/nested_int", "text/plain"), &reply)));
  CHECK(has(reply, "what: wrapped <once>\n"));
  CHECK_EQ(count_of(reply, "calls, the latest first:\n"), 1u);
  CHECK(has(reply, "\nthrown while handling a type not derived from std::exception\n"));
  std::string html;
  REQUIRE(f.run(exchange(f, r, get("/nested_int"), &html)));
  CHECK(has(html, "<section><p>It was thrown while handling a type not derived from "
                  "std::exception.</p></section>"));
  // The exception that wraps it is not the root cause when it is a cause itself.
  std::string twice;
  REQUIRE(f.run(exchange(f, r, get("/int_twice", "text/plain"), &twice)));
  CHECK_EQ(count_of(twice, a_cause), 1u);
  CHECK(!has(twice, root_cause));
  CHECK(has(twice, "\nthrown while handling a type not derived from std::exception\n"));
}

TEST_CASE("web errors: a nest deeper than the page names says the rest were left out") {
  fixture f;
  page_t page;
  web::router<api, sleeper, page_t> r(f.sleep, page);
  std::string reply;
  REQUIRE(f.run(exchange(f, r, get("/many", "text/plain"), &reply)));
  CHECK(reply.starts_with(status_500));
  CHECK_EQ(count_of(reply, a_cause), 3u);
  CHECK(!has(reply, root_cause)); // the last one shown is not it
  CHECK_EQ(count_of(reply, "calls, the latest first:\n"), 4u);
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
  CHECK(body.ends_with(page_end));
  CHECK_EQ(count_of(body, a_cause), 3u);
  CHECK_EQ(count_of(body, "calls, the latest first:\n"), 4u);
  CHECK(has(body, "(more causes not shown)\n"));
  CHECK(has(body, "<p>It has more causes, not shown.</p>"));
  CHECK_EQ(count_of(body, "</section>"), count_of(body, "<section>"));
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
  CHECK(!has(reply, "while handling"));
}

TEST_CASE("web errors: a wrapped coroutine failure shows the cause's awaited frames, those it "
          "shares with the wrapper's said once") {
  fixture f;
  awaited_page_t page;
  web::router<api, sleeper, awaited_page_t> r(f.sleep, page);
  std::string reply;
  REQUIRE(f.run(exchange(f, r, get("/awaited_nest", "text/plain"), &reply)));
  const std::size_t cause = reply.find("exception: vtr::state_conflict\n");
  REQUIRE(cause != std::string::npos);
  const std::string below = reply.substr(cause);
  // The cause left one_deep first; the server's coroutines awaiting the handler are the
  // wrapper's too, so they are one line.
  CHECK(has(below, " one_deep(sleeper&) (awaited)\n"));
  CHECK(!has(reply.substr(0, cause), " one_deep(sleeper&) (awaited)\n"));
  CHECK(has(below, " coroutines as above)\n"));
  CHECK(has(reply.substr(0, cause), " (awaited)\n"));
  // The layout lists the cause's first, so the wrapper's are the ones cut short.
  std::string html;
  REQUIRE(f.run(exchange(f, r, get("/awaited_nest"), &html)));
  const std::string layout = layout_of(html);
  const std::string second = layout.substr(layout.rfind("<h2"));
  CHECK(has(second, "<p class=\"by\">awaited by <b>"));
  CHECK(has(second, ", and from there as above</p>\n"));
  CHECK(!has(layout.substr(0, layout.rfind("<h2")), "as above"));
}

TEST_CASE("web errors: a classed page with causes stars the frames of each") {
  fixture f;
  classed_page_t page;
  web::router<api, sleeper, classed_page_t> r(f.sleep, page);
  std::string reply;
  REQUIRE(f.run(exchange(f, r, get("/nested"), &reply)));
  const std::size_t cause = reply.find(root_cause);
  REQUIRE(cause != std::string::npos);
  // Each list of calls says what the star is.
  CHECK_EQ(count_of(reply, legend), 2u);
  const std::size_t calls = reply.find("calls, the latest first", cause);
  REQUIRE(calls != std::string::npos);
  // The cause's raise_route frame is the application's.
  const std::string below = reply.substr(calls);
  const std::string_view mine = line_of(below, " raise_route+0x");
  CHECK(has(std::string(mine), " * 0x"));
}

TEST_CASE("web errors: a cause's frames are elided only from where the two traces meet, "
          "not at an earlier frame they share") {
  fixture f;
  page_t page;
  web::router<api, sleeper, page_t> r(f.sleep, page);
  std::string reply;
  REQUIRE(f.run(exchange(f, r, get("/recursion", "text/plain"), &reply)));
  const std::size_t cause = reply.find("exception: vtr::out_of_space\n");
  REQUIRE(cause != std::string::npos);
  const std::string below = reply.substr(cause);
  // Below the cause's own frames, the wrapper's caller's, the route's and the server's are
  // the wrapper's too: more than one.
  constexpr std::string_view same = "\n  (from here the same ";
  const std::size_t open = below.find(same);
  REQUIRE(open != std::string::npos);
  const std::size_t elided = std::stoul(below.substr(open + same.size()));
  CHECK(has(below.substr(open), " calls as above)\n"));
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
  const std::size_t cause = reply.find("exception: vtr::io_failure\n");
  REQUIRE(cause != std::string::npos);
  CHECK(has(reply.substr(0, cause), "calls: none (never thrown, or its record overwritten)\n"));
  CHECK(has(reply.substr(cause), " * 0x"));
  CHECK(has(reply.substr(cause), legend));
}

TEST_CASE("web errors: an application's frame shows its file, line and source line, escaped, in "
          "HTML and as text, and no other frame does") {
  fixture f;
  placed_page_t page;
  web::router<api, sleeper, placed_page_t> r(f.sleep, page);
  std::string reply;
  REQUIRE(f.run(exchange(f, r, get("/raise"), &reply)));
  const std::string layout = layout_of(reply);
  const std::string text = reply.substr(layout.size());
  constexpr std::string_view source = "raise&lt;io&gt;(&quot;&amp;&quot;);";
  CHECK(has(layout, "<i>thrown from</i> <b>raise_route</b> at <b>a&lt;b&gt;.cpp:12</b><code>" +
                        std::string(source) + "</code></p>\n"));
  CHECK(has(layout, "<div class=\"app\"><b>raise_route</b> at <b>a&lt;b&gt;.cpp:12</b><code>" +
                        std::string(source) + "</code></div>\n"));
  CHECK(has(layout, "code{display:block")); // the line's own style
  CHECK(has(text, " raise_route at a&lt;b&gt;.cpp:12\n       " + std::string(source) + "\n"));
  // The place stands for the offset, which it says better.
  CHECK(!has(reply, "raise_route+0x"));
  // As many as the application has frames, and the line that says where it was thrown.
  CHECK_EQ(count_of(text, ".cpp:12"), count_of(text, " * 0x") + 1);
  CHECK_EQ(count_of(text, source), count_of(text, " * 0x") + 1);
  CHECK_EQ(count_of(layout, source), count_of(layout, "class=\"app\"") + 1);
  std::string awaited;
  REQUIRE(f.run(exchange(f, r, get("/awaits", "text/plain"), &awaited)));
#if VTR_ASYNC_FRAMES
  // With the full tier a waiting coroutine's place is where it waits, with that line's text.
  // Marked awaited on its first line, the one tools/symbolize reads, before the source line.
  CHECK(has(awaited, " awaits_route(sleeper&), waiting at a<b>.cpp:12 (awaited)\n"
                     "       raise<io>(\"&\");\n"));
  CHECK(!has(awaited, "which begins at"));
#else
  // An awaited coroutine's place is where it begins: that line is not where it waits, so its
  // text is not shown.
  CHECK(has(awaited, " awaits_route(sleeper&), which begins at a<b>.cpp:12 (awaited)\n"));
  CHECK(!has(awaited, "raise<io>"));
#endif
}

TEST_CASE("web errors: the running coroutine's place is where it begins, without that line's "
          "text") {
  fixture f;
  placed_running_page_t page;
  web::router<api, sleeper, placed_running_page_t> r(f.sleep, page);
  std::string reply;
  REQUIRE(f.run(exchange(f, r, get("/awaits", "text/plain"), &reply)));
  const std::size_t coroutines = reply.find("its coroutines");
  REQUIRE(coroutines != std::string::npos);
  // Its record's frame is its function's start: no await of its own is known.
  CHECK(has(reply.substr(coroutines),
            " one_deep(sleeper&), which begins at a<b>.cpp:12 (awaited)\n"));
#if VTR_ASYNC_FRAMES
  CHECK(has(reply, " awaits_route(sleeper&), waiting at a<b>.cpp:12 (awaited)\n"
                   "       raise<io>(\"&\");\n"));
#endif
}

TEST_CASE("web errors: the application's functions inlined into one of the platform's are calls "
          "of their own, innermost first, and the platform's is folded as it was") {
  fixture f;
  inlined_page_t page;
  web::router<api, sleeper, inlined_page_t> r(f.sleep, page);
  std::string reply;
  REQUIRE(f.run(exchange(f, r, get("/raise"), &reply)));
  const std::string layout = layout_of(reply);
  const std::string text = reply.substr(layout.size());
  CHECK(has(layout, "<i>thrown from</i> <b>check&lt;int&gt;()</b> at <b>app.cpp:10</b>"
                    "<code>throw &amp;x;</code></p>\n"));
  CHECK(has(layout, "<div class=\"app\"><b>check&lt;int&gt;()</b> at <b>app.cpp:10</b>"
                    "<code>throw &amp;x;</code></div>\n"
                    "<div class=\"app\"><b>handler()</b> at <b>app.cpp:20</b>"
                    "<code>check&lt;int&gt;();</code></div>\n<details><summary>"));
  // The fold's first frame is the one that holds them, by name alone; no other is shaded.
  CHECK(has(layout, "</summary><pre>raise_route\n"));
  const std::size_t frames = count_of(text, " * 0x"); // more than one when a neighbour is near
  CHECK_EQ(count_of(layout, "class=\"app\""), 2 * frames);
  CHECK(!has(reply, "app.cpp:30"));
  CHECK(has(text, "check&lt;int&gt;() at app.cpp:10\n       throw &amp;x;\n"
                  "       inlined into handler() at app.cpp:20\n       check&lt;int&gt;();\n"
                  "       inlined into raise_route+0x"));
  CHECK_EQ(count_of(text, "inlined into"), 2 * frames);
}

TEST_CASE("web errors: the application's functions inlined into another of its own come before "
          "that one") {
  fixture f;
  inlined_own_page_t page;
  web::router<api, sleeper, inlined_own_page_t> r(f.sleep, page);
  std::string reply;
  REQUIRE(f.run(exchange(f, r, get("/raise"), &reply)));
  const std::string layout = layout_of(reply);
  CHECK(has(layout, "<div class=\"app\"><b>handler()</b> at <b>app.cpp:20</b>"
                    "<code>check&lt;int&gt;();</code></div>\n"
                    "<div class=\"app\"><b>raise_route</b> at <b>app.cpp:30</b>"
                    "<code>handler();</code></div>\n"));
  CHECK_EQ(count_of(layout, "class=\"app\""), 3 * count_of(reply, " * 0x"));
  CHECK(has(reply, "       inlined into raise_route at app.cpp:30\n       handler();\n"));
}

TEST_CASE("web errors: source_lines off shows no source line, in HTML or as text, from the next "
          "request on, and nothing else changes") {
  fixture f;
  placed_page_t page;
  web::router<api, sleeper, placed_page_t> r(f.sleep, page);
  for (const std::string_view accept : {"text/html", "text/plain"}) {
    std::string replies[3];
    // One call site, so that the traces are the same; `volatile`, or the compiler unrolls the
    // loop into three.
    const volatile std::size_t rounds = 3;
    for (std::size_t i = 0; i < rounds; ++i) {
      page.source_lines = i != 1;
      REQUIRE(f.run(exchange(f, r, get("/raise", accept), &replies[i])));
    }
    const auto& [with, without, again] = replies;
    CHECK(has(with, "raise") && count_of(with, ".cpp:12") != 0u);
    CHECK(has(with, "(\"&\");") || has(with, "(&quot;&amp;&quot;);"));
    CHECK(!has(without, "\"&\""));
    CHECK(!has(without, "&quot;&amp;&quot;"));
    CHECK(!has(without, "<code>"));
    CHECK_EQ(count_of(without, ".cpp:12"), count_of(with, ".cpp:12"));
    CHECK_EQ(count_of(without, "\n  #"), count_of(with, "\n  #"));
    CHECK_EQ(again, with);
  }
}

TEST_CASE("web errors: a page without source has the places and no source line, nor their "
          "style") {
  fixture f;
  sourceless_page_t page;
  web::router<api, sleeper, sourceless_page_t> r(f.sleep, page);
  for (const std::string_view accept : {"text/html", "text/plain"}) {
    std::string reply;
    REQUIRE(f.run(exchange(f, r, get("/raise", accept), &reply)));
    CHECK(has(reply, ".cpp:12"));
    CHECK(!has(reply, "\"&\""));
    CHECK(!has(reply, "&quot;&amp;&quot;"));
    CHECK(!has(reply, "code{"));
  }
  static_assert(!has_source_lines_field<sourceless_page_t>);
  static_assert(has_source_lines_field<placed_page_t>);
}

TEST_CASE("web errors: a page not shown answers the bytes of a program without one, until it is "
          "shown again") {
  fixture f;
  web::router<plain_api> none;
  std::string bare;
  REQUIRE(f.run(exchange(f, none, get("/raise"), &bare)));
  placed_page_t page{.shown = false};
  sourceless_page_t sourceless{.shown = false};
  web::router<api, sleeper, placed_page_t> r(f.sleep, page);
  web::router<api, sleeper, sourceless_page_t> q(f.sleep, sourceless);
  std::string first;
  std::string second;
  std::string third;
  REQUIRE(f.run(exchange(f, r, get("/raise"), &first)));
  REQUIRE(f.run(exchange(f, q, get("/raise"), &second)));
  CHECK(first == bare);
  CHECK(second == bare);
  CHECK_EQ(r.stats().failures, 1u); // still counted
  page.shown = true;
  REQUIRE(f.run(exchange(f, r, get("/raise"), &third)));
  CHECK(has(third, page_end));
}

TEST_CASE("web errors: a handler that takes the page changes it for the requests after it, one "
          "under way included") {
  fixture f;
  placed_page_t page;
  web::router<switch_api, sleeper, placed_page_t> r(f.sleep, page);
  // /slow is waiting when /hide turns the page off, on another connection.
  std::string slow;
  std::string hide;
  struct hook_t : vtr::detached_hook {
    bool done = false;
  } hook;
  hook.on_done = [](vtr::detached_hook* hk) noexcept { static_cast<hook_t*>(hk)->done = true; };
  vtr::start_detached(exchange(f, r, get("/slow"), &slow), &hook);
  REQUIRE(f.run_until([&] { return f.sleep.waiting; }, seconds(1)));
  REQUIRE(f.run(exchange(f, r, get("/hide"), &hide)));
  CHECK(!hook.done);
  REQUIRE(f.run_until([&] { return hook.done; }, seconds(10)));
  CHECK(hide.ends_with("hidden\n"));
  CHECK(slow.starts_with(status_500));
  CHECK(has(slow, "Content-Length: 0\r\n"));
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
