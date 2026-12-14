// The generated router against a hand-written dispatcher for the same twelve routes: the
// same handlers (out of line), the same requests, the same response helpers. Each
// benchmark sends the 32 requests below in turn, one per operation: matches, 404s
// (a trailing slash, a non-numeric id, an unknown path), 405s, a 415, a 406 and a 400
// (an id past 2^32 - 1). The hand-written side is what a careful author writes: nested
// ifs on the segments, a switch on the field name's length, Allow strings as constants.
// It does not decode escaped literals, which the router does (one search for '%' per
// request).
//
// Also: the sizes of the two dispatchers (everything but the handlers) are read from the
// symbol table by benchmarks/dispatch_size.py, not here.
#include <array>
#include <charconv>
#include <cstdint>
#include <cstring>
#include <string_view>
#include <vector>
#include <vtr/allocators/arena.hpp>
#include <vtr/bench/bench.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/web/router.hpp>

namespace web = vtr::web;
namespace http = vtr::http;
using sv = std::string_view;

// The handlers: out of line, so both dispatchers call the same code.
[[gnu::noinline]] sv h_root() { return "root"; }
[[gnu::noinline]] sv h_list() { return "list"; }
[[gnu::noinline]] sv h_add() { return "added"; }
[[gnu::noinline]] sv h_stats() { return "stats"; }
[[gnu::noinline]] sv h_get(std::uint32_t id) { return id & 1 ? "odd" : "even"; }
[[gnu::noinline]] sv h_put(std::uint32_t id) { return id & 1 ? "put odd" : "put even"; }
[[gnu::noinline]] sv h_del(std::uint32_t id) { return id & 1 ? "del odd" : "del even"; }
[[gnu::noinline]] sv h_post(std::uint32_t uid, std::uint32_t pid) {
  return (uid ^ pid) & 1 ? "post odd" : "post even";
}
[[gnu::noinline]] sv h_user(sv name) { return name; }
[[gnu::noinline]] sv h_json() { return "json"; }
[[gnu::noinline]] sv h_html() { return "html"; }
[[gnu::noinline]] sv h_config() { return "config"; }

struct api
    : web::routes<web::get<"/", h_root>, web::get<"/todos", h_list>,
                  web::post<"/todos", h_add, web::content_type<"application/json">>,
                  web::get<"/todos/stats", h_stats>, web::get<"/todos/{id}", h_get>,
                  web::put<"/todos/{id}", h_put>, web::delete_<"/todos/{id}", h_del>,
                  web::get<"/users/{uid}/posts/{pid}", h_post>, web::get<"/users/{name}", h_user>,
                  web::get<"/items", h_json, web::accepts<"application/json">>,
                  web::get<"/items", h_html, web::accepts<"text/html">>,
                  web::get<"/config", h_config, web::header<"x-api-version", "2">>> {};

namespace hand {

bool name_is(sv name, sv lower) noexcept { return web::detail::name_is(name, lower); }

bool to_u32(sv s, std::uint32_t& out) noexcept {
  if (s.empty())
    return false;
  for (const char c : s)
    if (c < '0' || c > '9')
      return false;
  const auto [end, ec] = std::from_chars(s.data(), s.data() + s.size(), out);
  return ec == std::errc{} && end == s.data() + s.size();
}

void allow(http::response& rs, sv methods) {
  (void)rs.add_field("Allow", methods);
  web::detail::write_status(rs, 405);
}

// The hand-written dispatcher.
[[gnu::noinline]] void dispatch(const http::request& rq, http::response& rs) {
  const sv target = rq.target();
  const sv path = target.substr(0, target.find('?'));
  const sv method = rq.method();
  const bool get = method == "GET" || method == "HEAD";
  sv ctype, accept, version;
  bool has_ctype = false, has_accept = false, has_version = false;
  for (const http::field& f : rq.head.all_fields()) {
    switch (f.name.size()) {
    case 6:
      if (!has_accept && name_is(f.name, "accept")) {
        accept = f.value;
        has_accept = true;
      }
      break;
    case 12:
      if (!has_ctype && name_is(f.name, "content-type")) {
        ctype = f.value;
        has_ctype = true;
      }
      break;
    case 13:
      if (!has_version && name_is(f.name, "x-api-version")) {
        version = f.value;
        has_version = true;
      }
      break;
    default:
      break;
    }
  }
  std::array<sv, 5> seg{};
  std::size_t count = 0;
  if (path != "/") {
    sv rest = path;
    while (!rest.empty() && count < seg.size()) {
      rest.remove_prefix(1);
      const std::size_t slash = rest.find('/');
      seg[count++] = rest.substr(0, slash);
      rest = slash == sv::npos ? sv{} : rest.substr(slash);
    }
    if (!rest.empty())
      return web::detail::write_status(rs, 404);
  }
  if (count == 0) {
    if (!get)
      return allow(rs, "GET, HEAD");
    return web::detail::write_text(rs, h_root());
  }
  if (seg[0] == "todos") {
    if (count == 1) {
      if (get)
        return web::detail::write_text(rs, h_list());
      if (method == "POST") {
        if (!has_ctype || !web::equal_without_case(web::media_type_of(ctype), "application/json"))
          return web::detail::write_status(rs, 415);
        return web::detail::write_text(rs, h_add());
      }
      return allow(rs, "GET, POST, HEAD");
    }
    if (count == 2) {
      if (seg[1] == "stats" && get)
        return web::detail::write_text(rs, h_stats());
      const bool digits = !seg[1].empty() && seg[1].find_first_not_of("0123456789") == sv::npos;
      if (!digits)
        return seg[1] == "stats" ? allow(rs, "GET, HEAD") : web::detail::write_status(rs, 404);
      std::uint32_t id = 0;
      if (!to_u32(seg[1], id))
        return web::detail::write_status(rs, 400);
      if (get)
        return web::detail::write_text(rs, h_get(id));
      if (method == "PUT")
        return web::detail::write_text(rs, h_put(id));
      if (method == "DELETE")
        return web::detail::write_text(rs, h_del(id));
      return allow(rs, "GET, PUT, DELETE, HEAD");
    }
    return web::detail::write_status(rs, 404);
  }
  if (seg[0] == "users") {
    if (count == 4 && seg[2] == "posts") {
      std::uint32_t uid = 0, pid = 0;
      const bool d1 = !seg[1].empty() && seg[1].find_first_not_of("0123456789") == sv::npos;
      const bool d3 = !seg[3].empty() && seg[3].find_first_not_of("0123456789") == sv::npos;
      if (d1 && d3) {
        if (!get)
          return allow(rs, "GET, HEAD");
        if (!to_u32(seg[1], uid) || !to_u32(seg[3], pid))
          return web::detail::write_status(rs, 400);
        return web::detail::write_text(rs, h_post(uid, pid));
      }
    }
    if (count == 2 && !seg[1].empty()) {
      if (!get)
        return allow(rs, "GET, HEAD");
      return web::detail::write_text(rs, h_user(seg[1]));
    }
    return web::detail::write_status(rs, 404);
  }
  if (seg[0] == "items" && count == 1) {
    if (!get)
      return allow(rs, "GET, HEAD");
    const web::weight json = has_accept ? web::accept_weight(accept, "application/json") : 1000;
    const web::weight html = has_accept ? web::accept_weight(accept, "text/html") : 1000;
    if (json == 0 && html == 0)
      return web::detail::write_status(rs, 406);
    return web::detail::write_text(rs, html > json ? h_html() : h_json());
  }
  if (seg[0] == "config" && count == 1) {
    if (!get)
      return allow(rs, "GET, HEAD");
    if (!has_version || version != "2")
      return web::detail::write_status(rs, 404);
    return web::detail::write_text(rs, h_config());
  }
  return web::detail::write_status(rs, 404);
}

} // namespace hand

namespace {

struct sample {
  sv method, target;
  std::vector<http::field> fields;
};

const std::vector<sample>& requests() {
  static const std::vector<sample> all = {
      {"GET", "/", {}},
      {"GET", "/todos", {}},
      {"POST", "/todos", {{"Content-Type", "application/json"}}},
      {"POST", "/todos", {{"Content-Type", "text/plain"}}},
      {"GET", "/todos/stats", {}},
      {"GET", "/todos/17", {}},
      {"PUT", "/todos/17", {}},
      {"DELETE", "/todos/4", {}},
      {"PATCH", "/todos/4", {}},
      {"GET", "/todos/x", {}},
      {"GET", "/todos/99999999999", {}},
      {"GET", "/todos/", {}},
      {"GET", "/users/12/posts/7", {}},
      {"POST", "/users/12/posts/7", {}},
      {"GET", "/users/ada", {}},
      {"GET", "/users/ada/x", {}},
      {"GET", "/items", {{"Accept", "application/json"}}},
      {"GET", "/items", {{"Accept", "text/html;q=0.9, application/json;q=0.5"}}},
      {"GET", "/items", {{"Accept", "image/png"}}},
      {"GET", "/items", {}},
      {"GET", "/config", {{"X-API-Version", "2"}}},
      {"GET", "/config", {{"x-api-version", "1"}}},
      {"GET", "/nothing", {}},
      {"DELETE", "/", {}},
      {"GET", "/todos?limit=3", {{"User-Agent", "bench"}, {"Accept", "*/*"}}},
      {"HEAD", "/todos/8", {}},
      {"GET", "/users/12/posts/x", {}},
      {"GET", "/users/12/comments/7", {}},
      {"GET", "/a/b/c/d/e/f", {}},
      {"POST", "/todos", {{"content-type", "application/json; charset=utf-8"}}},
      {"GET", "/todos/0", {{"Host", "example.com"}, {"Accept", "text/plain"}}},
      {"OPTIONS", "/items", {}},
  };
  return all;
}

// One arena, rewound for each request.
struct one_arena {
  using arena_type = vtr::alloc::span_arena;
  arena_type* acquire() noexcept {
    arena.reset();
    return &arena;
  }
  void release(arena_type*) noexcept {}
  std::array<std::byte, 1024> room{};
  arena_type arena{room};
};

struct bench_state {
  std::vector<http::request_head> heads;
  std::vector<std::byte> memory =
      std::vector<std::byte>(vtr::buffer_pool::memory_required(2048, 1));
  vtr::buffer_pool pool{memory, 2048, 1};
  vtr::lease out = pool.try_acquire(http::response::header_room);
  one_arena arenas;
  bench_state() {
    for (const sample& s : requests()) {
      http::request_head h{};
      h.method = s.method;
      h.target = s.target;
      h.host = "example.com";
      h.fields = s.fields.data();
      h.field_count = static_cast<std::uint16_t>(s.fields.size());
      heads.push_back(h);
    }
  }
  template <class Dispatch>
  std::uint16_t send(std::size_t i, Dispatch& d) {
    vtr::alloc::owned_arena arena(arenas, arenas.acquire());
    const http::request rq(heads[i % heads.size()], {}, nullptr, &arena);
    out.clear(http::response::header_room);
    http::response rs(out);
    d(rq, rs);
    return rs.status;
  }
};

bench_state& state() {
  static bench_state s;
  return s;
}

web::router<api> generated;
auto& handwritten = hand::dispatch;

// Both dispatchers must answer every request alike before they are timed.
[[maybe_unused]] const bool agree = [] {
  for (std::size_t i = 0; i < requests().size(); ++i) {
    const std::uint16_t a = state().send(i, generated);
    const auto ab = state().out.bytes();
    const std::string body_a(reinterpret_cast<const char*>(ab.data()), ab.size());
    const std::uint16_t b = state().send(i, handwritten);
    const auto bb = state().out.bytes();
    const std::string body_b(reinterpret_cast<const char*>(bb.data()), bb.size());
    if (a != b || body_a != body_b) {
      std::fprintf(stderr, "request %zu: generated %u \"%s\", hand-written %u \"%s\"\n", i, a,
                   body_a.c_str(), b, body_b.c_str());
      std::abort();
    }
  }
  return true;
}();

} // namespace

BENCHMARK("web: generated router, 12 routes, 32 requests in turn (ns per request)", n) {
  for (std::uint64_t i = 0; i < n; ++i)
    vtr::bench::do_not_optimize(state().send(i, generated));
}

BENCHMARK("web: hand-written dispatcher, the same routes and requests (ns per request)", n) {
  for (std::uint64_t i = 0; i < n; ++i)
    vtr::bench::do_not_optimize(state().send(i, handwritten));
}

VTR_BENCH_MAIN
