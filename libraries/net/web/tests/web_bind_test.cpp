// Binding and results (bind.hpp, results.hpp): state objects, the arena, the request and
// response, queries, controllers and groups, captureless lambdas, what each result type
// answers, and a handler's throw passing to the server's boundary.
#include <cstdint>
#include <cstring>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <vtr/testing/testing.hpp>
#include <vtr/web/events.hpp>
#include <vtr/web/router.hpp>

#include "web_fixture.hpp"

namespace web = vtr::web;
using std::string_view_literals::operator""sv;
using web_test::fixture;

namespace {

struct counter {
  unsigned hits = 0;
};
struct greeting {
  std::string_view word = "hello";
};

// A capture type of its own: a two-letter code.
struct code {
  char text[2]{};
  static std::optional<code> from_text(std::string_view t) noexcept {
    if (t.size() != 2)
      return std::nullopt;
    return code{{t[0], t[1]}};
  }
};

std::string_view count(counter& c) {
  ++c.hits;
  return "counted";
}
vtr::task<void> counts_on(web::event_writer&, counter&) { co_return; }
std::string_view greet(const greeting& g, counter& c) {
  ++c.hits;
  return g.word;
}
// Builds "<word>, <name>!" in the request's arena.
std::string_view hello(web::arena& arena, const greeting& g, std::string_view name) {
  const std::size_t n = g.word.size() + 2 + name.size() + 1;
  char* out = static_cast<char*>(arena.allocate(n, 1));
  if (out == nullptr)
    return "no room";
  std::memcpy(out, g.word.data(), g.word.size());
  std::memcpy(out + g.word.size(), ", ", 2);
  std::memcpy(out + g.word.size() + 2, name.data(), name.size());
  out[n - 1] = '!';
  return {out, n};
}
std::string_view target_of(const vtr::http::request& rq) { return rq.target(); }
void raw(vtr::http::response& rs) {
  rs.status = 202;
  rs.content_type = "application/octet-stream";
  (void)rs.write("raw");
}
void nothing() {}
std::string_view page(web::query<"page", std::uint32_t, 1> p,
                      web::query<"sort", std::string_view, "name"> sort) {
  return p.value == 1 ? (sort.present ? sort.value : "page one") : sort.value;
}
std::string_view search(web::required_query<"q", std::string_view> q) { return q.value; }
std::string_view limit(web::required_query<"n", std::uint8_t> n) {
  return n.value > 9 ? "big" : "small";
}
std::string_view country(code c) { return c.text[0] == 'n' ? "north" : "south"; }
web::status teapot() { return {418}; }
web::status runtime_401() { return {401}; }
web::not_found_t gone() { return web::not_found(); }
web::unauthorized_t<"Bearer"> unverified() { return web::unauthorized<"Bearer">(); }
web::result<std::string_view, web::unauthorized_t<"Bearer">,
            web::unauthorized_t<"Basic realm=\"x\"">>
auth(std::uint32_t id) {
  if (id == 1)
    return web::unauthorized<"Bearer">();
  if (id == 2)
    return web::unauthorized<"Basic realm=\"x\"">();
  return "ok"sv;
}
web::insufficient_storage_t full() { return web::insufficient_storage(); }
web::unauthorized_t<"Bearer"> full_response(vtr::http::response& rs) {
  for (int i = 0; i < 9; ++i)
    (void)rs.add_field("X-Fill", "v");
  rs.content_type = "text/x";
  return web::unauthorized<"Bearer">();
}
web::result<std::string_view, web::not_found_t> find(std::uint32_t id) {
  if (id == 1)
    return "one"sv;
  return web::not_found();
}
web::result<std::string_view> any_status(std::uint32_t id) {
  if (id == 0)
    return web::status{503};
  if (id == 401)
    return web::status{401};
  if (id == 2)
    return web::status{0}; // what a failed request to another server leaves behind
  return "fine"sv;
}
web::status created() { return web::created(); }
std::string_view too_big() {
  static char big[4096];
  std::memset(big, 'x', sizeof big);
  return {big, sizeof big};
}
std::string_view boom() { throw std::runtime_error("boom"); }

// A controller: its state and handlers together, its routes under a prefix.
struct todos {
  std::string_view names[3] = {"boot", "serve", "ship"};
  bool done[3] = {true, true, false};
  std::string_view get(std::uint32_t id) const { return id < 3 ? names[id] : "none"; }
  std::string_view finish(std::uint32_t id) {
    if (id < 3)
      done[id] = true;
    return "done";
  }
  std::string_view list() const { return "all"; }
  using routes = web::group<"/todos", web::get<"", &todos::list>, web::get<"/{id}", &todos::get>,
                            web::post<"/{id}/done", &todos::finish>>;
};

using api = web::routes<
    web::get<"/count", count>, web::get<"/greet", greet>, web::get<"/hello/{name}", hello>,
    web::get<"/target", target_of>, web::get<"/raw", raw>, web::get<"/nothing", nothing>,
    web::get<"/page", page>, web::get<"/search", search>, web::get<"/limit", limit>,
    web::get<"/country/{c}", country>, web::get<"/teapot", teapot>,
    web::get<"/runtime401", runtime_401>, web::get<"/gone", gone>,
    web::get<"/unverified", unverified>, web::get<"/auth/{id}", auth>, web::get<"/full", full>,
    web::get<"/full-response", full_response>, web::get<"/find/{id}", find>,
    web::get<"/any/{id}", any_status>, web::post<"/create", created>, web::get<"/big", too_big>,
    web::get<"/boom", boom>, web::get<"/ping", [] { return "pong"; }>, todos::routes,
    web::group<"/v1", web::group<"/inner", web::get<"/{id}", find>>>>;

struct app {
  counter count;
  greeting greet;
  todos list;
  web::router<api, counter, greeting, todos> handler{count, greet, list};
};

} // namespace

TEST_CASE("web: an integer capture converts as from_chars does: digits, a sign when signed, "
          "no overflow") {
  using vtr::web::detail::parse_integer;
  std::uint8_t u8 = 7;
  CHECK(parse_integer("255"sv, u8));
  CHECK_EQ(u8, 255u);
  CHECK(!parse_integer("256"sv, u8));
  CHECK(!parse_integer("-1"sv, u8));
  CHECK(!parse_integer(""sv, u8));
  CHECK(!parse_integer("1x"sv, u8));
  CHECK(!parse_integer("+1"sv, u8));
  std::int8_t i8 = 0;
  CHECK(parse_integer("-128"sv, i8));
  CHECK_EQ(i8, -128);
  CHECK(parse_integer("127"sv, i8));
  CHECK_EQ(i8, 127);
  CHECK(!parse_integer("128"sv, i8));
  CHECK(!parse_integer("-129"sv, i8));
  CHECK(!parse_integer("-"sv, i8));
  std::uint64_t u64 = 0;
  CHECK(parse_integer("18446744073709551615"sv, u64));
  CHECK_EQ(u64, 18446744073709551615u);
  CHECK(!parse_integer("18446744073709551616"sv, u64));
  std::int64_t i64 = 0;
  CHECK(parse_integer("-9223372036854775808"sv, i64));
  CHECK_EQ(i64, std::numeric_limits<std::int64_t>::min());
}

TEST_CASE("web: binds_state says which state types a table's handlers take") {
  CHECK(web::binds_state<api, counter>);           // count(counter&)
  CHECK(web::binds_state<api, greeting>);          // greet(const greeting&, ...)
  CHECK(web::binds_state<api, todos>);             // member functions of todos
  CHECK(!web::binds_state<api, std::string_view>); // a capture, not a state
  CHECK(!web::binds_state<web::routes<web::get<"/c/{c}", country>>, counter>);
  using only_events = web::routes<web::events<"/count", counts_on>>;
  CHECK(web::binds_state<only_events, counter>);
  CHECK(!web::binds_state<only_events, greeting>);
}

TEST_CASE("web: a handler binds the state objects by type") {
  fixture f;
  app a;
  CHECK_EQ(f.send(a.handler, "GET", "/count").body, "counted"sv);
  CHECK_EQ(f.send(a.handler, "GET", "/greet").body, "hello"sv);
  CHECK_EQ(a.count.hits, 2u);
}

namespace {
struct opening {
  std::string_view hours;
};
std::string_view when_open(opening of) { return of.hours; }
} // namespace

TEST_CASE("web: a handler takes a copy of a state object that is const") {
  using asking = web::routes<web::get<"/open", when_open>>;
  CHECK(web::binds_state<asking, const opening>);
  CHECK(!web::binds_state<asking, opening>); // it would be one that the client sends
  fixture f;
  const opening today{.hours = "9 to 17"};
  web::router<asking, const opening> handler{today};
  CHECK_EQ(f.send(handler, "GET", "/open").body, "9 to 17"sv);
}

TEST_CASE("web: a state object that is const goes to the handlers that take it as const") {
  using reading = web::routes<web::get<"/greet", greet>, web::get<"/todos", &todos::list>,
                              web::get<"/todos/{id}", &todos::get>>;
  CHECK(web::binds_state<reading, const greeting>);
  CHECK(web::binds_state<reading, const todos>);
  CHECK(!web::binds_state<reading, const code>);
  fixture f;
  counter count;
  const greeting greet{.word = "good evening"};
  const todos list;
  web::router<reading, const greeting, counter, const todos> handler{greet, count, list};
  CHECK_EQ(f.send(handler, "GET", "/greet").body, "good evening"sv);
  CHECK_EQ(f.send(handler, "GET", "/todos").body, "all"sv);
  CHECK_EQ(f.send(handler, "GET", "/todos/1").body, "serve"sv);
  CHECK_EQ(count.hits, 1u);
}

TEST_CASE("web: a handler allocates from the request's arena through web::arena") {
  fixture f;
  app a;
  CHECK_EQ(f.send(a.handler, "GET", "/hello/ada").body, "hello, ada!"sv);
  CHECK_EQ(f.used, 11u);
  CHECK_EQ(f.send(a.handler, "GET", "/hello/caf%C3%A9").body, "hello, caf\xc3\xa9!"sv);
}

TEST_CASE("web: a handler binds the request and the response") {
  fixture f;
  app a;
  CHECK_EQ(f.send(a.handler, "GET", "/target?x=1").body, "/target?x=1"sv);
  const auto raw = f.send(a.handler, "GET", "/raw");
  CHECK_EQ(raw.status, 202);
  CHECK_EQ(raw.body, "raw"sv);
  CHECK_EQ(raw.content_type, "application/octet-stream"sv);
  const auto none = f.send(a.handler, "GET", "/nothing");
  CHECK_EQ(none.status, 200);
  CHECK_EQ(none.body, ""sv);
}

TEST_CASE("web: a query parameter that is sent twice is 400") {
  fixture f;
  app a;
  CHECK_EQ(f.send(a.handler, "GET", "/page?sort=b&page=2&sort=c").status, 400);
  CHECK_EQ(f.send(a.handler, "GET", "/page?sort=b&so%72t=b").status, 400);
  CHECK_EQ(f.send(a.handler, "GET", "/page?sort&sort=b").status, 400);
  CHECK_EQ(f.send(a.handler, "GET", "/search?q=a&q=b").status, 400);
  CHECK_EQ(a.handler.stats().bad_request, 4u);
  CHECK_EQ(f.send(a.handler, "GET", "/search?q=a&p=b&p=c").body, "a"sv); // of no route's
}

TEST_CASE("web: a query binds its value, decoded, or its default") {
  fixture f;
  app a;
  CHECK_EQ(f.send(a.handler, "GET", "/page").body, "page one"sv);
  CHECK_EQ(f.send(a.handler, "GET", "/page?page=2").body, "name"sv);
  CHECK_EQ(f.send(a.handler, "GET", "/page?page=2&sort=date").body, "date"sv);
  CHECK_EQ(f.send(a.handler, "GET", "/page?page=2&sort=a+b%21").body, "a b!"sv);
  CHECK_EQ(f.send(a.handler, "GET", "/page?page=x&sort=s").body, "s"sv); // not a number: default
  CHECK_EQ(f.send(a.handler, "GET", "/page?page=99999999999&sort=s").body, "s"sv);
  CHECK_EQ(f.send(a.handler, "GET", "/page?sort").body, "page one"sv);     // no '=': absent
  CHECK_EQ(f.send(a.handler, "GET", "/page?sort=%zz").body, "page one"sv); // bad escape: default
}

TEST_CASE("web: a required query that is absent or does not convert is 400") {
  fixture f;
  app a;
  CHECK_EQ(f.send(a.handler, "GET", "/search?q=vtr+web").body, "vtr web"sv);
  CHECK_EQ(f.send(a.handler, "GET", "/search?q=").body, ""sv);
  CHECK_EQ(f.send(a.handler, "GET", "/search").status, 400);
  CHECK_EQ(f.send(a.handler, "GET", "/search?q").status, 400);
  CHECK_EQ(f.send(a.handler, "GET", "/search?q=%2").status, 400);
  CHECK_EQ(f.send(a.handler, "GET", "/limit?n=3").body, "small"sv);
  CHECK_EQ(f.send(a.handler, "GET", "/limit?n=300").status, 400);
  CHECK_EQ(a.handler.stats().bad_request, 4u);
}

TEST_CASE("web: a query whose decoded value the arena cannot hold is 500") {
  fixture f;
  app a;
  f.source->none = true;
  CHECK_EQ(f.send(a.handler, "GET", "/search?q=a%20b").status, 500);
  CHECK_EQ(f.send(a.handler, "GET", "/page?page=2&sort=a%20b").status, 500);
}

TEST_CASE("web: a binding that fails rewinds what earlier bindings decoded") {
  fixture f;
  app a;
  // The capture decodes into the arena, then the required query fails.
  using t =
      web::routes<web::get<"/x/{s}", [](std::string_view s,
                                        web::required_query<"n", std::uint8_t>) { return s; }>>;
  web::router<t> r;
  CHECK_EQ(f.send(r, "GET", "/x/%41%42?n=1").body, "AB"sv);
  CHECK_EQ(f.used, 2u);
  CHECK_EQ(f.send(r, "GET", "/x/%41%42?n=x").status, 400);
  CHECK_EQ(f.used, 0u);
}

TEST_CASE("web: a rejected route's decoding goes back to the arena's memory before the request "
          "ends") {
  fixture f;
  using t = web::routes<
      web::get<"/x/{s}", [](std::string_view s, web::required_query<"n", std::uint8_t>) {
        return s.size() == 3000 ? "decoded"sv : "short"sv;
      }>>;
  web::router<t> r;
  // 3,000 decoded bytes: more than a 2 KiB page holds, so a run of their own.
  std::string target = "/x/";
  for (int i = 0; i < 3000; ++i)
    target += "%41";
  CHECK_EQ(f.send(r, "GET", target + "?n=1").body, "decoded"sv);
  CHECK_EQ(f.blocks, 1u); // the run, held while the request lasts
  CHECK_EQ(f.send(r, "GET", target + "?n=x").status, 400);
  CHECK_EQ(f.blocks, 0u); // given back by the rewind, not at the request's end
  CHECK_EQ(f.held, 0u);
  CHECK_EQ(f.used, 0u);
}

namespace {
// What the arena held around a handler's own mark and rewind.
struct marks {
  std::size_t before = 0, taken = 0, after = 0;
};
std::string_view rewinds(web::arena& arena, marks& m) {
  m.before = arena.held();
  const web::arena::position at = arena.mark();
  if (arena.allocate(3000, 1) == nullptr) // a run: more than a page
    return "no room";
  m.taken = arena.held();
  arena.rewind(at);
  m.after = arena.held();
  return "rewound";
}
} // namespace

TEST_CASE("web: a handler's web::arena& rewinds to a mark it took, giving back what came after") {
  fixture f;
  marks m;
  web::router<web::routes<web::get<"/r", rewinds>>, marks> r(m);
  CHECK_EQ(f.send(r, "GET", "/r").body, "rewound"sv);
  CHECK(m.taken > m.before + 3000);
  CHECK_EQ(m.after, m.before);
  CHECK_EQ(f.blocks, 0u);
}

TEST_CASE("web: a from_text capture converts, and its refusal is 400") {
  fixture f;
  app a;
  CHECK_EQ(f.send(a.handler, "GET", "/country/no").body, "north"sv);
  CHECK_EQ(f.send(a.handler, "GET", "/country/se").body, "south"sv);
  CHECK_EQ(f.send(a.handler, "GET", "/country/nor").status, 400);
  // The default refusals of decoded text come first: "n\0" would convert.
  CHECK_EQ(f.send(a.handler, "GET", "/country/n%00").status, 400);
  CHECK_EQ(f.send(a.handler, "GET", "/country/n%2F").status, 400);
}

TEST_CASE("web: a query value holding a decoded control byte does not convert") {
  fixture f;
  app a;
  CHECK_EQ(f.send(a.handler, "GET", "/page?page=2&sort=a%00b").body, "name"sv); // the default
  CHECK_EQ(f.send(a.handler, "GET", "/page?page=2&sort=a%0D%0A").body, "name"sv);
  CHECK_EQ(f.send(a.handler, "GET", "/search?q=%7F").status, 400);
  CHECK_EQ(f.send(a.handler, "GET", "/search?q=a%2F..%2Fb").body, "a/../b"sv); // data
}

namespace {
// A from_text type that takes any bytes (bind.hpp's opt-out): it sees what text refuses.
struct any_text {
  static constexpr bool any_bytes = true;
  std::string_view text;
  static std::optional<any_text> from_text(std::string_view t) noexcept { return any_text{t}; }
};
static_assert(web::takes_any_bytes<any_text> && !web::takes_any_bytes<code>);
std::string_view echo_any(any_text t) { return t.text; }
std::string_view echo_any_query(web::required_query<"v", any_text> v) { return v.value.text; }
using any_api = web::routes<web::get<"/any/{t}", echo_any>, web::get<"/anyq", echo_any_query>>;
} // namespace

TEST_CASE("web: a from_text type that takes any bytes binds what text refuses") {
  fixture f;
  web::router<any_api> r;
  CHECK_EQ(f.send(r, "GET", "/any/a%00b").body, "a\0b"sv);
  CHECK_EQ(f.send(r, "GET", "/any/..%2Fx").body, "../x"sv);
  CHECK_EQ(f.send(r, "GET", "/any/..").body, ".."sv);
  CHECK_EQ(f.send(r, "GET", "/anyq?v=%0A").body, "\n"sv);
}

TEST_CASE("web: a status result answers that status with its reason as the body") {
  fixture f;
  app a;
  const auto t = f.send(a.handler, "GET", "/teapot");
  CHECK_EQ(t.status, 418);
  CHECK_EQ(t.body, "Client Error\n"sv);
  const auto g = f.send(a.handler, "GET", "/gone");
  CHECK_EQ(g.status, 404);
  CHECK_EQ(g.body, "Not Found\n"sv);
  const auto c = f.send(a.handler, "POST", "/create");
  CHECK_EQ(c.status, 201);
  CHECK_EQ(c.body, ""sv);
}

TEST_CASE("web: a result answers its value or its declared status") {
  fixture f;
  app a;
  CHECK_EQ(f.send(a.handler, "GET", "/find/1").body, "one"sv);
  CHECK_EQ(f.send(a.handler, "GET", "/find/2").status, 404);
  CHECK_EQ(f.send(a.handler, "GET", "/any/1").body, "fine"sv);
  CHECK_EQ(f.send(a.handler, "GET", "/any/0").status, 503);
  const auto none = f.send(a.handler, "GET", "/any/2");
  CHECK_EQ(none.status, 500);
  CHECK_EQ(none.body, "Internal Server Error\n"sv);
  static_assert(std::is_constructible_v<web::result<int, web::not_found_t>, web::not_found_t>);
  static_assert(!std::is_constructible_v<web::result<int, web::not_found_t>, web::conflict_t>);
  static_assert(!std::is_constructible_v<web::result<int, web::not_found_t>, web::status>);
  static_assert(std::is_constructible_v<web::result<int>, web::status>);
}

TEST_CASE("web: a 401 carries its WWW-Authenticate challenge and its standard reason") {
  fixture f;
  app a;
  const auto got = f.send(a.handler, "GET", "/unverified");
  CHECK_EQ(got.status, 401);
  CHECK_EQ(got.body, "Unauthorized\n"sv);
  CHECK(got.has_www_authenticate);
  CHECK_EQ(got.www_authenticate, "Bearer"sv);
  REQUIRE(got.head != nullptr);
  CHECK(std::string_view(got.head).starts_with("HTTP/1.1 401 Unauthorized\r\n"));
}

TEST_CASE("web: a result answers its unauthorized alternative with its challenge") {
  fixture f;
  app a;
  const auto bearer = f.send(a.handler, "GET", "/auth/1");
  CHECK_EQ(bearer.status, 401);
  CHECK_EQ(bearer.body, "Unauthorized\n"sv);
  CHECK_EQ(bearer.www_authenticate, "Bearer"sv);
  const auto basic = f.send(a.handler, "GET", "/auth/2");
  CHECK_EQ(basic.status, 401);
  CHECK_EQ(basic.www_authenticate, "Basic realm=\"x\""sv);
  const auto ok = f.send(a.handler, "GET", "/auth/3");
  CHECK_EQ(ok.status, 200);
  CHECK_EQ(ok.body, "ok"sv);
  static_assert(std::is_constructible_v<web::result<int, web::unauthorized_t<"Bearer">>,
                                        web::unauthorized_t<"Bearer">>);
  static_assert(!std::is_constructible_v<web::result<int, web::unauthorized_t<"Bearer">>,
                                         web::unauthorized_t<"Basic">>);
  static_assert(!std::is_constructible_v<web::result<int>, web::unauthorized_t<"Bearer">>);
}

TEST_CASE("web: a 401 with no room for its challenge is a 500 instead") {
  fixture f;
  app a;
  const auto got = f.send(a.handler, "GET", "/full-response");
  CHECK_EQ(got.status, 500);
  CHECK_EQ(got.body, "Internal Server Error\n"sv);
  CHECK_EQ(got.content_type, "text/plain; charset=utf-8"sv);
  CHECK(!got.has_www_authenticate);
}

TEST_CASE("web: a runtime 401 without a challenge is a 500 instead") {
  fixture f;
  app a;
  const auto direct = f.send(a.handler, "GET", "/runtime401");
  CHECK_EQ(direct.status, 500);
  CHECK_EQ(direct.body, "Internal Server Error\n"sv);
  CHECK_EQ(direct.content_type, "text/plain; charset=utf-8"sv);
  CHECK(!direct.has_www_authenticate);
  const auto wrapped = f.send(a.handler, "GET", "/any/401");
  CHECK_EQ(wrapped.status, 500);
  CHECK_EQ(wrapped.body, "Internal Server Error\n"sv);
  CHECK_EQ(wrapped.content_type, "text/plain; charset=utf-8"sv);
  CHECK(!wrapped.has_www_authenticate);
}

TEST_CASE("web: a 507 has its standard reason on the status line and as the body") {
  fixture f;
  app a;
  const auto got = f.send(a.handler, "GET", "/full");
  CHECK_EQ(got.status, 507);
  CHECK_EQ(got.body, "Insufficient Storage\n"sv);
  REQUIRE(got.head != nullptr);
  CHECK(std::string_view(got.head).starts_with("HTTP/1.1 507 Insufficient Storage\r\n"));
}

TEST_CASE("web: every status the framework answers has its standard reason body") {
  struct status_body {
    std::uint16_t code;
    std::string_view body;
  };
  static constexpr status_body cases[] = {
      {400, "Bad Request\n"},
      {401, "Unauthorized\n"},
      {402, "Payment Required\n"},
      {403, "Forbidden\n"},
      {404, "Not Found\n"},
      {405, "Method Not Allowed\n"},
      {406, "Not Acceptable\n"},
      {407, "Proxy Authentication Required\n"},
      {408, "Request Timeout\n"},
      {409, "Conflict\n"},
      {410, "Gone\n"},
      {411, "Length Required\n"},
      {412, "Precondition Failed\n"},
      {413, "Content Too Large\n"},
      {414, "URI Too Long\n"},
      {415, "Unsupported Media Type\n"},
      {416, "Range Not Satisfiable\n"},
      {417, "Expectation Failed\n"},
      {421, "Misdirected Request\n"},
      {422, "Unprocessable Content\n"},
      {423, "Locked\n"},
      {424, "Failed Dependency\n"},
      {425, "Too Early\n"},
      {426, "Upgrade Required\n"},
      {428, "Precondition Required\n"},
      {429, "Too Many Requests\n"},
      {431, "Request Header Fields Too Large\n"},
      {451, "Unavailable For Legal Reasons\n"},
      {500, "Internal Server Error\n"},
      {501, "Not Implemented\n"},
      {502, "Bad Gateway\n"},
      {503, "Service Unavailable\n"},
      {504, "Gateway Timeout\n"},
      {505, "HTTP Version Not Supported\n"},
      {506, "Variant Also Negotiates\n"},
      {507, "Insufficient Storage\n"},
      {508, "Loop Detected\n"},
      {510, "Not Extended\n"},
      {511, "Network Authentication Required\n"},
  };
  for (const status_body& item : cases)
    CHECK_EQ(web::detail::reason_of(item.code), item.body);
  CHECK_EQ(web::detail::reason_of(418), "Client Error\n");
  CHECK_EQ(web::detail::reason_of(599), "Server Error\n");
}

TEST_CASE("web: a body larger than the response buffer is 500") {
  fixture f;
  app a;
  const auto b = f.send(a.handler, "GET", "/big");
  CHECK_EQ(b.status, 500);
  CHECK_EQ(b.body, ""sv);
}

TEST_CASE("web: a captureless lambda is a handler") {
  fixture f;
  app a;
  CHECK_EQ(f.send(a.handler, "GET", "/ping").body, "pong"sv);
}

TEST_CASE("web: a controller's handlers run on its state under its group's prefix") {
  fixture f;
  app a;
  CHECK_EQ(f.send(a.handler, "GET", "/todos").body, "all"sv);
  CHECK_EQ(f.send(a.handler, "GET", "/todos/1").body, "serve"sv);
  CHECK(!a.list.done[2]);
  CHECK_EQ(f.send(a.handler, "POST", "/todos/2/done").body, "done"sv);
  CHECK(a.list.done[2]);
  CHECK_EQ(f.send(a.handler, "GET", "/todos/").status, 404);
}

TEST_CASE("web: groups nest, their prefixes joined") {
  fixture f;
  app a;
  CHECK_EQ(f.send(a.handler, "GET", "/v1/inner/1").body, "one"sv);
  CHECK_EQ(f.send(a.handler, "GET", "/v1/1").status, 404);
  CHECK_EQ(web::route_count<api>, 27u);
}

namespace {
struct shelf {
  std::string_view count() const { return "3"; }
  struct routes : web::group<"/shelf", web::get<"/count", &shelf::count>> {};
};
using letter_a = web::get<"/a", [] { return "a"; }>;
struct named : web::routes<letter_a, shelf::routes> {};
} // namespace

TEST_CASE("web: a table or group may be a struct derived from one") {
  fixture f;
  shelf s;
  web::router<named, shelf> r(s);
  CHECK_EQ(f.send(r, "GET", "/a").body, "a"sv);
  CHECK_EQ(f.send(r, "GET", "/shelf/count").body, "3"sv);
  CHECK_EQ(web::route_count<named>, 2u);
}

TEST_CASE("web: a handler's throw passes through the router, and on_failure names its route") {
  fixture f;
  app a;
  CHECK(a.handler.last_failure().path.empty());
  bool thrown = false;
  try {
    (void)f.send(a.handler, "GET", "/boom");
  } catch (const std::runtime_error&) {
    thrown = true;
    vtr::http::request_head h{};
    a.handler.on_failure(h, nullptr);
  }
  CHECK(thrown);
  CHECK_EQ(a.handler.stats().failures, 1u);
  CHECK_EQ(a.handler.last_failure().method, "GET"sv);
  CHECK_EQ(a.handler.last_failure().path, "/boom"sv);
}

namespace {
// The cause a handler was given, as its body: "none" for id 0, else "#<id>".
std::string_view caused(web::cause c) {
  switch (c.id) {
  case 0:
    return "none";
  case 7:
    return "#7";
  default:
    return "other";
  }
}
using caused_api = web::routes<web::get<"/caused", caused>, web::get<"/plain", nothing>>;
} // namespace

TEST_CASE("web: binds_cause says whether some handler of a table takes a web::cause") {
  CHECK(web::binds_cause<caused_api>);
  CHECK(!web::binds_cause<api>);
}

TEST_CASE("web: a handler's web::cause is the cause_source's current one, and none without a "
          "source") {
  fixture f;
  web::cause_source source;
  web::router<caused_api, web::cause_source> r(source);
  CHECK_EQ(f.send(r, "GET", "/caused").body, "none"sv); // the source says none yet
  source.current = web::cause{7};
  CHECK_EQ(f.send(r, "GET", "/caused").body, "#7"sv);
  web::router<web::routes<web::get<"/caused", caused>>> sourceless;
  CHECK_EQ(f.send(sourceless, "GET", "/caused").body, "none"sv);
}
