// Probe for research/web-minimal-api.md: one route set dispatched twice, by the
// compile-time router of route_gen.hpp and by hand, with the same handlers. The run
// checks that both give the same outcome for every request in a list, then times both
// over that list. The compiled sizes of the two dispatch functions are read with nm
// (run_generated, run_by_hand and everything they call but the handlers, which are out
// of line in both).
//
//   tools/probe.py research/web-minimal-api/route_trie_probe.cpp --cxx clang
//   tools/probe.py research/web-minimal-api/route_trie_probe.cpp --no-run \
//       --flags=-DAMBIGUOUS_CAPTURE     (and AMBIGUOUS_HEADER: each must fail to
//                                        compile, naming ambiguous_routes)
//   tools/probe.py research/web-minimal-api/route_trie_probe.cpp \
//       --flags=-DLITERAL_BESIDE_CAPTURE (compiles; prints where /users/me goes)
#include "route_gen.hpp"

#include <chrono>
#include <cstdio>

namespace {

std::uint64_t sink;

[[gnu::noinline]] int root() { return sink += 1, 200; }
[[gnu::noinline]] int list() { return sink += 2, 200; }
[[gnu::noinline]] int create() { return sink += 3, 201; }
[[gnu::noinline]] int stats() { return sink += 4, 200; }
[[gnu::noinline]] int get(std::uint32_t id) { return sink += id, 200; }
[[gnu::noinline]] int put(std::uint32_t id) { return sink += id * 3, 204; }
[[gnu::noinline]] int del(std::uint32_t id) { return sink += id * 5, 204; }
[[gnu::noinline]] int tag(std::uint32_t id, std::string_view t) { return sink += id + t.size(), 200; }
[[gnu::noinline]] int user(std::string_view name) { return sink += name.size(), 200; }
[[gnu::noinline]] int items_json() { return sink += 7, 200; }
[[gnu::noinline]] int items_text() { return sink += 8, 200; }
[[gnu::noinline]] int get_v2(std::uint32_t id) { return sink += id * 7, 200; }

using json_body = gen::header<"content-type", "application/json", 415>;
using generated = gen::router<
    gen::route<"GET /", root>,                                                   // 0
    gen::route<"GET /todos", list>,                                              // 1
    gen::route<"POST /todos", create, json_body>,                                // 2
    gen::route<"GET /todos/stats", stats>,                                       // 3
    gen::route<"GET /todos/{id:u32}", get>,                                      // 4
    gen::route<"PUT /todos/{id:u32}", put>,                                      // 5
    gen::route<"DELETE /todos/{id:u32}", del>,                                   // 6
    gen::route<"GET /todos/{id:u32}/tags/{tag:str}", tag>,                       // 7
    gen::route<"GET /users/{name:str}", user>,                                   // 8
    gen::route<"GET /items", items_json, gen::header<"accept", "application/json", 406>>,
    gen::route<"GET /items", items_text, gen::header<"accept", "text/plain", 406>>,
    gen::route<"GET /v2/todos/{id:u32}", get_v2, gen::header<"x-api-version", "2">>
#ifdef LITERAL_BESIDE_CAPTURE
    , gen::route<"GET /users/me", create> // compiles: the literal takes precedence
#endif
#ifdef AMBIGUOUS_CAPTURE
    , gen::route<"GET /users/{id:u32}", get> // digits are also a {name:str}
#endif
#ifdef AMBIGUOUS_HEADER
    , gen::route<"GET /items", items_text, gen::header<"x-api-version", "2">> // not exclusive
#endif
    >;

// ---- The same routes by hand ----

namespace hand {
enum : std::uint32_t { GET = 1, POST = 2, PUT = 4, DELETE = 8 }; // generated's method bits

struct outcome {
  int status;
  std::uint32_t allow = 0;
};

inline bool next_segment(std::string_view& rest, std::string_view& seg) noexcept {
  if (rest.empty())
    return false;
  rest.remove_prefix(1);
  const std::size_t end = rest.find('/');
  seg = rest.substr(0, end);
  rest = end == std::string_view::npos ? std::string_view{} : rest.substr(end);
  return true;
}

inline bool u32(std::string_view s, std::uint32_t& out) noexcept {
  return gen::convert(s, out);
}

outcome dispatch(const gen::request& r) noexcept {
  std::string_view type{}, accept{}, version{};
  for (const gen::field& f : r.fields) {
    switch (f.name.size()) {
    case 12:
      if (!type.data() && gen::ieq(f.name, "content-type"))
        type = f.value;
      break;
    case 6:
      if (!accept.data() && gen::ieq(f.name, "accept"))
        accept = f.value;
      break;
    case 13:
      if (!version.data() && gen::ieq(f.name, "x-api-version"))
        version = f.value;
      break;
    default:
      break;
    }
  }
  const std::string_view path = r.target.substr(0, r.target.find('?'));
  const std::string_view m = r.method;
  if (path.empty() || path[0] != '/')
    return {404};
  if (path == "/")
    return m == "GET" ? outcome{root()} : outcome{405, GET};
  std::string_view rest = path, s1, s2, s3, s4;
  next_segment(rest, s1);
  if (s1 == "todos") {
    if (!next_segment(rest, s2)) {
      if (m == "GET")
        return {list()};
      if (m == "POST")
        return type.data() && gen::media_type(type) == "application/json" ? outcome{create()}
                                                                          : outcome{415};
      return {405, GET | POST};
    }
    if (s2 == "stats") {
      if (!rest.empty())
        return {404};
      return m == "GET" ? outcome{stats()} : outcome{405, GET};
    }
    if (!gen::is_u32(s2))
      return {404};
    std::uint32_t id;
    if (rest.empty()) {
      if (m == "GET")
        return u32(s2, id) ? outcome{get(id)} : outcome{400};
      if (m == "PUT")
        return u32(s2, id) ? outcome{put(id)} : outcome{400};
      if (m == "DELETE")
        return u32(s2, id) ? outcome{del(id)} : outcome{400};
      return {405, GET | PUT | DELETE};
    }
    next_segment(rest, s3);
    if (s3 != "tags" || !next_segment(rest, s4) || s4.empty() || !rest.empty())
      return {404};
    if (m != "GET")
      return {405, GET};
    return u32(s2, id) ? outcome{tag(id, s4)} : outcome{400};
  }
  if (s1 == "users") {
    if (!next_segment(rest, s2) || s2.empty() || !rest.empty())
      return {404};
    return m == "GET" ? outcome{user(s2)} : outcome{405, GET};
  }
  if (s1 == "items") {
    if (!rest.empty())
      return {404};
    if (m != "GET")
      return {405, GET};
    if (accept.data() && accept == "application/json")
      return {items_json()};
    if (accept.data() && accept == "text/plain")
      return {items_text()};
    return {406};
  }
  if (s1 == "v2") {
    if (!next_segment(rest, s2) || s2 != "todos" || !next_segment(rest, s3) ||
        !gen::is_u32(s3) || !rest.empty())
      return {404};
    if (m != "GET")
      return {405, GET};
    if (!version.data() || version != "2")
      return {404};
    std::uint32_t id;
    return u32(s3, id) ? outcome{get_v2(id)} : outcome{400};
  }
  return {404};
}
} // namespace hand

} // namespace

// The two entry points the sizes are read from.
[[gnu::noinline]] generated::outcome run_generated(const gen::request& r) {
  if (r.target.empty() || r.target[0] != '/')
    return {404};
  return generated::dispatch(r);
}
[[gnu::noinline]] hand::outcome run_by_hand(const gen::request& r) { return hand::dispatch(r); }

namespace {
constexpr gen::field json_type[] = {{"Host", "a"},
                                    {"Content-Type", "application/json; charset=utf-8"}};
constexpr gen::field text_type[] = {{"Host", "a"}, {"Content-Type", "text/plain"}};
constexpr gen::field accept_json[] = {
    {"Host", "a"}, {"User-Agent", "x"}, {"Accept", "application/json"}};
constexpr gen::field accept_text[] = {{"Host", "a"}, {"accept", "text/plain"}};
constexpr gen::field version_2[] = {{"Host", "a"}, {"X-API-Version", "2"}};
constexpr gen::field version_3[] = {{"Host", "a"}, {"X-API-Version", "3"}};
constexpr gen::field plain[] = {{"Host", "a"}, {"User-Agent", "curl/8"}, {"Accept", "*/*"}};

constexpr gen::request requests[] = {
    {"GET", "/", plain},
    {"POST", "/", plain},
    {"GET", "/todos", plain},
    {"GET", "/todos?limit=2", plain},
    {"POST", "/todos", json_type},
    {"POST", "/todos", text_type},
    {"PUT", "/todos", plain},
    {"GET", "/todos/stats", plain},
    {"PUT", "/todos/stats", plain},
    {"GET", "/todos/17", plain},
    {"PUT", "/todos/17", plain},
    {"DELETE", "/todos/17", plain},
    {"PATCH", "/todos/17", plain},
    {"GET", "/todos/4294967296", plain},
    {"GET", "/todos/99999999999", plain},
    {"GET", "/todos/x", plain},
    {"GET", "/todos/", plain},
    {"GET", "/todos/17/tags/red", plain},
    {"POST", "/todos/17/tags/red", plain},
    {"GET", "/todos/17/tags/", plain},
    {"GET", "/todos/17/other", plain},
    {"GET", "/users/ada", plain},
    {"GET", "/users/", plain},
    {"GET", "/users/ada/x", plain},
    {"GET", "/items", accept_json},
    {"GET", "/items", accept_text},
    {"GET", "/items", plain},
    {"POST", "/items", accept_json},
    {"GET", "/v2/todos/5", version_2},
    {"GET", "/v2/todos/5", version_3},
    {"PUT", "/v2/todos/5", version_2},
    {"GET", "/nothing/here", plain},
};
constexpr std::size_t request_count = sizeof requests / sizeof requests[0];

template <class F>
double ns_per_request(F f, int rounds) {
  double best = 1e30;
  for (int k = 0; k < rounds; ++k) {
    const auto t0 = std::chrono::steady_clock::now();
    constexpr int reps = 20000;
    std::uint64_t acc = 0;
    for (int rep = 0; rep < reps; ++rep)
      for (const gen::request& r : requests)
        acc += static_cast<std::uint64_t>(f(r).status);
    const auto t1 = std::chrono::steady_clock::now();
    sink += acc;
    const double ns = std::chrono::duration<double, std::nano>(t1 - t0).count() /
                      (static_cast<double>(reps) * request_count);
    best = ns < best ? ns : best;
  }
  return best;
}
} // namespace

int main() {
#ifdef LITERAL_BESIDE_CAPTURE
  // GET /users/me takes the literal route (create: 201); PUT falls through the literal
  // and the capture, both GET only (405); GET /users/ada takes the capture (200).
  for (const gen::request& r : {gen::request{"GET", "/users/me", plain},
                                gen::request{"PUT", "/users/me", plain},
                                gen::request{"GET", "/users/ada", plain}}) {
    const auto a = run_generated(r);
    std::printf("%.*s %.*s -> %d allow %u\n", static_cast<int>(r.method.size()),
                r.method.data(), static_cast<int>(r.target.size()), r.target.data(), a.status,
                static_cast<unsigned>(a.allow));
  }
  return 0;
#endif
  int mismatches = 0;
  for (const gen::request& r : requests) {
    const auto a = run_generated(r);
    const auto b = run_by_hand(r);
    const bool same = a.status == b.status && a.allow == b.allow;
    mismatches += !same;
    std::printf("%-6.*s %-22.*s generated %d allow %u, by hand %d allow %u%s\n",
                static_cast<int>(r.method.size()), r.method.data(),
                static_cast<int>(r.target.size()), r.target.data(), a.status,
                static_cast<unsigned>(a.allow), b.status, static_cast<unsigned>(b.allow),
                same ? "" : "  MISMATCH");
  }
  std::printf("%d mismatches over %zu requests\n", mismatches, request_count);
  for (int pass = 0; pass < 3; ++pass) {
    const double g = ns_per_request(run_generated, 15);
    const double h = ns_per_request(run_by_hand, 15);
    std::printf("pass %d: generated %.2f ns/request, by hand %.2f ns/request\n", pass, g, h);
  }
  return mismatches != 0;
}
