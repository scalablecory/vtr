// Routing (routes.hpp, router.hpp): the routes' precedence, captures and their syntax and
// conversion, the catch-all, escapes, methods and Allow, HEAD, targets, and what each
// rejection answers.
#include <cstdint>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vtr/testing/testing.hpp>
#include <vtr/web/router.hpp>

#include "web_fixture.hpp"

namespace web = vtr::web;
using std::string_view_literals::operator""sv;
using web_test::fixture;

namespace {

std::string_view root() { return "root"; }
std::string_view me() { return "me"; }
std::string_view user_by_name(std::string_view name) { return name; }
std::string_view put_user(std::string_view) { return "put"; }
std::string_view todo(std::uint32_t id) { return id == 7 ? "seven" : "todo"; }
std::string_view todo_stats() { return "stats"; }
std::string_view small(std::uint8_t) { return "small"; }
std::string_view offset(std::int32_t v) { return v < 0 ? "negative" : "positive"; }
std::string_view flag(bool on) { return on ? "on" : "off"; }
std::string_view file(std::string_view path) { return path; }
std::string_view head_only() { return "head route"; }
std::string_view deep(std::uint32_t, std::string_view b) { return b; }

using api =
    web::routes<web::get<"/", root>, web::get<"/users/me", me>,
                web::get<"/users/{name}", user_by_name>, web::put<"/users/{name}", put_user>,
                web::get<"/todos/stats", todo_stats>, web::get<"/todos/{id}", todo>,
                web::get<"/small/{v}", small>, web::get<"/offset/{v}", offset>,
                web::get<"/flag/{on}", flag>, web::get<"/files/{path...}", file>,
                web::head<"/probe", head_only>, web::get<"/probe", root>, web::get<"/probe2", root>,
                web::head<"/probe2", head_only>, web::get<"/a/{x}/b/{y}", deep>>;

struct state {};

} // namespace

TEST_CASE("web: a literal route answers its handler's text as text/plain") {
  fixture f;
  web::router<api> r;
  const auto a = f.send(r, "GET", "/");
  CHECK_EQ(a.status, 200);
  CHECK_EQ(a.body, "root"sv);
  CHECK_EQ(a.content_type, "text/plain; charset=utf-8"sv);
}

TEST_CASE("web: a literal segment beats a capture beside it") {
  fixture f;
  web::router<api> r;
  CHECK_EQ(f.send(r, "GET", "/users/me").body, "me"sv);
  CHECK_EQ(f.send(r, "GET", "/users/ada").body, "ada"sv);
  CHECK_EQ(f.send(r, "GET", "/todos/stats").body, "stats"sv);
  CHECK_EQ(f.send(r, "GET", "/todos/7").body, "seven"sv);
}

TEST_CASE("web: a request the literal's routes refuse falls through to the capture") {
  fixture f;
  web::router<api> r;
  const auto a = f.send(r, "PUT", "/users/me"); // /users/me has GET only
  CHECK_EQ(a.status, 200);
  CHECK_EQ(a.body, "put"sv);
}

TEST_CASE("web: a segment without the capture's syntax matches no route: 404") {
  fixture f;
  web::router<api> r;
  CHECK_EQ(f.send(r, "GET", "/todos/x").status, 404);
  CHECK_EQ(f.send(r, "GET", "/todos/-1").status, 404);
  CHECK_EQ(f.send(r, "GET", "/todos/%31").status, 404); // an escaped digit is not a digit
  CHECK_EQ(f.send(r, "GET", "/flag/yes").status, 404);
  CHECK_EQ(f.send(r, "GET", "/offset/--1").status, 404);
  const auto a = f.send(r, "GET", "/nothing");
  CHECK_EQ(a.status, 404);
  CHECK_EQ(a.body, "Not Found\n"sv);
  CHECK_EQ(r.stats().not_found, 6u);
}

TEST_CASE("web: an integer capture that overflows its type is 400") {
  fixture f;
  web::router<api> r;
  CHECK_EQ(f.send(r, "GET", "/todos/4294967295").status, 200);
  CHECK_EQ(f.send(r, "GET", "/todos/4294967296").status, 400);
  CHECK_EQ(f.send(r, "GET", "/small/255").status, 200);
  const auto a = f.send(r, "GET", "/small/256");
  CHECK_EQ(a.status, 400);
  CHECK_EQ(a.body, "Bad Request\n"sv);
  CHECK_EQ(r.stats().bad_request, 2u);
}

TEST_CASE("web: signed and boolean captures convert") {
  fixture f;
  web::router<api> r;
  CHECK_EQ(f.send(r, "GET", "/offset/-5").body, "negative"sv);
  CHECK_EQ(f.send(r, "GET", "/offset/5").body, "positive"sv);
  CHECK_EQ(f.send(r, "GET", "/offset/-2147483649").status, 400);
  CHECK_EQ(f.send(r, "GET", "/flag/true").body, "on"sv);
  CHECK_EQ(f.send(r, "GET", "/flag/false").body, "off"sv);
}

TEST_CASE("web: captures bind in the pattern's order") {
  fixture f;
  web::router<api> r;
  CHECK_EQ(f.send(r, "GET", "/a/1/b/two").body, "two"sv);
  CHECK_EQ(f.send(r, "GET", "/a/x/b/two").status, 404);
}

TEST_CASE("web: a text capture is borrowed without an escape and decoded into the arena with "
          "one") {
  fixture f;
  web::router<api> r;
  CHECK_EQ(f.send(r, "GET", "/users/bob").body, "bob"sv);
  CHECK_EQ(f.used, 0u);
  CHECK_EQ(f.send(r, "GET", "/users/caf%C3%A9").body, "caf\xc3\xa9"sv);
  CHECK_EQ(f.used, 5u);
  CHECK_EQ(f.send(r, "GET", "/users/a+b").body, "a+b"sv); // '+' is itself in a path
}

TEST_CASE("web: an invalid escape in a capture is 400") {
  fixture f;
  web::router<api> r;
  CHECK_EQ(f.send(r, "GET", "/users/bad%2").status, 400);
  CHECK_EQ(f.send(r, "GET", "/users/bad%zz").status, 400);
  CHECK_EQ(f.used, 0u);
}

TEST_CASE("web: a decoded capture the arena cannot hold is 500, and nothing stays allocated") {
  fixture f;
  web::router<api> r;
  f.source->none = true;
  const auto a = f.send(r, "GET", "/users/caf%C3%A9");
  CHECK_EQ(a.status, 500);
  CHECK_EQ(a.body, "Internal Server Error\n"sv);
  CHECK_EQ(r.stats().no_room, 1u);
}

TEST_CASE("web: a literal matches its percent-encoded form") {
  fixture f;
  web::router<api> r;
  CHECK_EQ(f.send(r, "GET", "/%75sers/m%65").body, "me"sv);
  CHECK_EQ(f.send(r, "GET", "/todos/%73tats").body, "stats"sv);
  CHECK_EQ(f.used, 0u);
}

TEST_CASE("web: a catch-all takes the rest of the path after its '/', decoded") {
  fixture f;
  web::router<api> r;
  CHECK_EQ(f.send(r, "GET", "/files/a/b/c.txt").body, "a/b/c.txt"sv);
  CHECK_EQ(f.send(r, "GET", "/files/").body, ""sv);
  CHECK_EQ(f.send(r, "GET", "/files/caf%C3%A9").body, "caf\xc3\xa9"sv);
  CHECK_EQ(f.send(r, "GET", "/files").status, 404);
}

TEST_CASE("web: a catch-all holding an encoded '/' is 400") {
  fixture f;
  web::router<api> r;
  CHECK_EQ(f.send(r, "GET", "/files/a%2Fb").status, 400);
  CHECK_EQ(f.send(r, "GET", "/files/a%2fb").status, 400);
  CHECK_EQ(f.send(r, "GET", "/files/a%2").status, 400);
}

TEST_CASE("web: a trailing slash or a deeper path is another path: 404") {
  fixture f;
  web::router<api> r;
  CHECK_EQ(f.send(r, "GET", "/users/").status, 404);
  CHECK_EQ(f.send(r, "GET", "/users/me/").status, 404);
  CHECK_EQ(f.send(r, "GET", "/users/me/x").status, 404);
  CHECK_EQ(f.send(r, "GET", "//").status, 404);
}

TEST_CASE("web: a path matched with other methods only is 405 with Allow") {
  fixture f;
  web::router<api> r;
  const auto a = f.send(r, "POST", "/todos/7");
  CHECK_EQ(a.status, 405);
  CHECK(a.has_allow);
  CHECK_EQ(a.allow, "GET, HEAD"sv);
  CHECK_EQ(a.body, "Method Not Allowed\n"sv);
  CHECK_EQ(r.stats().method_not_allowed, 1u);
}

TEST_CASE("web: Allow lists the methods of every route the path matched") {
  fixture f;
  web::router<api> r;
  // /users/me (GET) and /users/{name} (GET, PUT): the literal's refusal falls through.
  const auto a = f.send(r, "DELETE", "/users/me");
  CHECK_EQ(a.status, 405);
  CHECK_EQ(a.allow, "GET, PUT, HEAD"sv);
  CHECK_EQ(f.send(r, "PATCH", "/").allow, "GET, HEAD"sv); // a standard method no route names
}

TEST_CASE("web: a 405 whose path reached one leaf takes no arena for its Allow") {
  fixture f;
  web::router<api> r;
  f.source->none = true; // every allocation from the request's arena fails
  const auto a = f.send(r, "POST", "/");
  CHECK_EQ(a.status, 405);
  CHECK_EQ(a.allow, "GET, HEAD"sv);
  const auto b = f.send(r, "DELETE", "/users/ada"); // GET and PUT end at the capture
  CHECK_EQ(b.status, 405);
  CHECK_EQ(b.allow, "GET, PUT, HEAD"sv);
  CHECK_EQ(r.stats().no_room, 0u);
  CHECK_EQ(r.stats().method_not_allowed, 2u);
}

namespace {
// /jobs/run (POST) falls through to /jobs/{id} (GET): no leaf's set, nor every method (PUT
// too), is their union.
using union_api = web::routes<web::post<"/jobs/run", root>, web::get<"/jobs/{id}", user_by_name>,
                              web::put<"/other", root>>;
} // namespace

TEST_CASE("web: a 405 whose path reached leaves of different sets lists their union") {
  fixture f;
  web::router<union_api> r;
  const auto a = f.send(r, "DELETE", "/jobs/run");
  CHECK_EQ(a.status, 405);
  CHECK_EQ(a.allow, "POST, GET, HEAD"sv);
  CHECK_EQ(f.send(r, "DELETE", "/jobs/7").allow, "GET, HEAD"sv);
}

namespace {
using one_way_api = web::routes<web::get<"/", root>, web::get<"/items/{id}", todo>,
                                web::post<"/items", root>, web::get<"/files/{path...}", file>>;
using root_rest_api = web::routes<web::get<"/", root>, web::put<"/{path...}", file>>;
template <class Api>
constexpr bool builds_unions = web::detail::allow_values<web::detail::table<Api>>::unions;
} // namespace

// Only a node with two ways on (a literal beside a capture, two capture kinds, a catch-all
// beside either, the root's "/" beside a catch-all) lets one path reach two leaves.
TEST_CASE("web: only a table whose paths may reach two leaves builds an Allow at run time") {
  CHECK(builds_unions<api>);
  CHECK(builds_unions<union_api>);
  CHECK(builds_unions<root_rest_api>);
  CHECK(!builds_unions<one_way_api>);
  fixture f;
  web::router<one_way_api> r;
  f.source->none = true;
  CHECK_EQ(f.send(r, "PUT", "/items").allow, "POST"sv);
  CHECK_EQ(f.send(r, "PUT", "/items/1").allow, "GET, HEAD"sv);
  CHECK_EQ(f.send(r, "PUT", "/files/a").allow, "GET, HEAD"sv);
  CHECK_EQ(f.send(r, "PUT", "/").allow, "GET, HEAD"sv);
  CHECK_EQ(f.send(r, "OPTIONS", "*").allow, "GET, POST, HEAD"sv);
  web::router<root_rest_api> b;
  CHECK_EQ(f.send(b, "POST", "/").allow, "GET, PUT, HEAD"sv);
}

TEST_CASE("web: a union of leaves' Allow sets the arena cannot hold is 500") {
  fixture f;
  web::router<union_api> r;
  f.source->none = true;
  const auto a = f.send(r, "DELETE", "/jobs/run");
  CHECK_EQ(a.status, 500);
  CHECK(!a.has_allow);
  CHECK_EQ(r.stats().no_room, 1u);
}

TEST_CASE("web: HEAD runs the GET route unless a HEAD route is beside it") {
  fixture f;
  web::router<api> r;
  CHECK_EQ(f.send(r, "HEAD", "/users/ada").body, "ada"sv);
  CHECK_EQ(f.send(r, "HEAD", "/probe").body, "head route"sv);
  CHECK_EQ(f.send(r, "GET", "/probe").body, "root"sv);
  CHECK_EQ(f.send(r, "HEAD", "/probe2").body, "head route"sv); // the GET declared first
  CHECK_EQ(f.send(r, "GET", "/probe2").body, "root"sv);
}

// RFC 9110 9.1: a method is case-sensitive, so "get" is no standard's method.
TEST_CASE("web: methods compare with case") {
  fixture f;
  web::router<api> r;
  CHECK_EQ(f.send(r, "get", "/").status, 501);
}

// RFC 9110 15.6.2: a method the server recognizes for no resource.
TEST_CASE("web: a method no route names and no standard defines is 501, whatever the target") {
  fixture f;
  web::router<api> r;
  // The last three are no request target of a GET: 400 with a method the server knows.
  const std::string_view targets[] = {"/", "/nowhere",       "/now%here",  "http://h/users/me",
                                      "*", "example.com:80", "http://a b/"};
  for (const std::string_view target : targets) {
    const auto a = f.send(r, "BREW", target);
    CHECK_EQ(a.status, 501);
    CHECK_EQ(a.body, "Not Implemented\n"sv);
    CHECK(!a.has_allow);
  }
  CHECK_EQ(r.stats().not_implemented, std::size(targets));
  CHECK_EQ(r.stats().method_not_allowed, 0u);
}

TEST_CASE("web: every standard method a table does not route is 405 or 404, not 501") {
  fixture f;
  web::router<api> r;
  for (const std::string_view method :
       {"POST"sv, "PUT"sv, "DELETE"sv, "CONNECT"sv, "OPTIONS"sv, "TRACE"sv, "PATCH"sv})
    CHECK_EQ(f.send(r, method, "/").status, 405);
  CHECK_EQ(f.send(r, "TRACE", "/nowhere").status, 404);
  CHECK_EQ(r.stats().not_implemented, 0u);
}

namespace {
std::string_view brew() { return "brewed"; }
using brew_api = web::routes<web::get<"/pot", root>, web::route<"BREW", "/pot", brew>>;
} // namespace

TEST_CASE("web: a method a route names is routed, though no standard defines it") {
  fixture f;
  web::router<brew_api> r;
  CHECK_EQ(f.send(r, "BREW", "/pot").body, "brewed"sv);
  const auto a = f.send(r, "BREW", "/kettle");
  CHECK_EQ(a.status, 404);
  CHECK_EQ(f.send(r, "POST", "/pot").allow, "GET, BREW, HEAD"sv);
  CHECK_EQ(r.stats().not_implemented, 0u);
}

// RFC 9110 9.3.7: OPTIONS with "*" asks about the server, not a resource.
TEST_CASE("web: OPTIONS * is 200 with Allow listing the table's methods and no content") {
  fixture f;
  web::router<api> r;
  const auto a = f.send(r, "OPTIONS", "*");
  CHECK_EQ(a.status, 200);
  CHECK(a.has_allow);
  CHECK_EQ(a.allow, "GET, PUT, HEAD"sv);
  CHECK_EQ(a.body, ""sv);
  CHECK_EQ(r.stats().server_options, 1u);
  web::router<brew_api> b;
  CHECK_EQ(f.send(b, "OPTIONS", "*").allow, "GET, BREW, HEAD"sv);
}

TEST_CASE("web: * with a method other than OPTIONS is 400") {
  fixture f;
  web::router<api> r;
  for (const std::string_view method : {"GET"sv, "HEAD"sv, "POST"sv, "TRACE"sv})
    CHECK_EQ(f.send(r, method, "*").status, 400);
  CHECK_EQ(f.send(r, "OPTIONS", "/*").status, 404); // a path, not the asterisk
  CHECK_EQ(r.stats().bad_request, 4u);
  CHECK_EQ(r.stats().server_options, 0u);
}

TEST_CASE("web: OPTIONS * takes no arena for its Allow") {
  fixture f;
  web::router<api> r;
  f.source->none = true; // every allocation from the request's arena fails
  const auto a = f.send(r, "OPTIONS", "*");
  CHECK_EQ(a.status, 200);
  CHECK_EQ(a.allow, "GET, PUT, HEAD"sv);
  CHECK_EQ(r.stats().no_room, 0u);
  CHECK_EQ(r.stats().server_options, 1u);
}

TEST_CASE("web: an absolute-form target routes by its path and query") {
  fixture f;
  web::router<api> r;
  CHECK_EQ(f.send(r, "GET", "http://example.com/users/me").body, "me"sv);
  CHECK_EQ(f.send(r, "GET", "http://example.com").body, "root"sv);
  CHECK_EQ(f.send(r, "GET", "http://example.com/users/ada?x=1").body, "ada"sv);
  CHECK_EQ(f.send(r, "GET", "http://[::1]:8080/users/me").body, "me"sv);
  CHECK_EQ(f.send(r, "GET", "foo://h/users/me").body, "me"sv);
  // The host is not used, but it is checked: a malformed IP literal is a bad target.
  CHECK_EQ(f.send(r, "GET", "http://[1::2::3]/users/me").status, 400);
}

namespace {
struct boot_clock {
  std::int64_t unix_time() const noexcept { return 784111777; }
};
struct later_clock {
  std::int64_t unix_time() const noexcept { return 1; }
};
// A source whose clock may not be set (NTP before its first adjustment).
struct unset_clock {
  std::optional<std::int64_t> time;
  std::optional<std::int64_t> unix_time() const noexcept { return time; }
};
struct wrong_clock {
  int unix_time() const noexcept { return 1; }
};
template <class Router>
concept has_time = requires(const Router& r) { r.unix_time(); };
} // namespace

// The server sends Date only when its handler has unix_time() (web_serve_test's served
// case shows the field itself).
TEST_CASE("web: a router over a date source state has its time, and one without has none") {
  CHECK(web::date_source<boot_clock>);
  CHECK(web::date_source<unset_clock>);
  CHECK(!web::date_source<state>);
  CHECK(!web::date_source<wrong_clock>);
  static_assert(!has_time<web::router<api, state>>);
  static_assert(!has_time<web::router<api>>);
  static_assert(has_time<web::router<api, state, boot_clock>>);
  state s;
  boot_clock boot;
  later_clock later;
  const web::router<api, state, boot_clock, later_clock> r(s, boot, later);
  CHECK_EQ(r.unix_time(), 784111777); // the first clock
  const web::router<api, later_clock> l(later);
  CHECK_EQ(l.unix_time(), 1);
  // An optional source: the router's time is its, empty until it is set.
  unset_clock unset;
  const web::router<api, unset_clock> u(unset);
  CHECK(!u.unix_time().has_value());
  unset.time = 5;
  CHECK(u.unix_time() == std::optional<std::int64_t>(5));
}

// RFC 9110 4.2.3: an empty path with an authority is "/"; without one it is no target.
TEST_CASE("web: an empty path is the root's after an authority, and 400 without one") {
  fixture f;
  web::router<api> r;
  CHECK_EQ(f.send(r, "GET", "http://h").body, "root"sv);
  CHECK_EQ(f.send(r, "GET", "http://h?q").body, "root"sv);
  CHECK_EQ(f.send(r, "GET", "").status, 400);
  CHECK_EQ(f.send(r, "GET", "?q").status, 400);
  CHECK_EQ(r.stats().bad_request, 2u);
}

TEST_CASE("web: a target that is neither origin- nor absolute-form is 400") {
  fixture f;
  web::router<api> r;
  CHECK_EQ(f.send(r, "GET", "*").status, 400);
  CHECK_EQ(f.send(r, "GET", "example.com:80").status, 400);
  CHECK_EQ(f.send(r, "GET", "http://exa mple.com/").status, 400);
  CHECK_EQ(r.stats().bad_request, 3u);
}

TEST_CASE("web: the query does not take part in path matching") {
  fixture f;
  web::router<api> r;
  CHECK_EQ(f.send(r, "GET", "/users/me?name=x").body, "me"sv);
  CHECK_EQ(f.send(r, "GET", "/?").body, "root"sv);
}

// A catch-all is where a static-file handler takes its path: a "." or ".." segment, raw or
// decoded from "%2E", would climb out of its root, so it is 400 (bind.hpp).
TEST_CASE("web: a catch-all never binds a dot segment") {
  fixture f;
  web::router<api> r;
  for (const std::string_view target :
       {"/files/../secret"sv, "/files/%2e%2e/secret"sv, "/files/a/%2E%2E/%2e%2e/secret"sv,
        "/files/./x"sv, "/files/%2e/x"sv, "/files/a/.."sv, "/files/a/.%2E"sv, "/files/.."sv}) {
    const auto a = f.send(r, "GET", target);
    CHECK_EQ(a.status, 400);
  }
  CHECK_EQ(r.stats().bad_request, 8u);
  // A segment that only begins or ends with dots is a name.
  CHECK_EQ(f.send(r, "GET", "/files/.a/b../...").body, ".a/b../..."sv);
  CHECK_EQ(f.send(r, "GET", "/files/%2Ea/x").body, ".a/x"sv);
}

// An empty first segment ("//") would make the catch-all an absolute path, which a join
// (std::filesystem's operator/, or a "root" + "/" + path that a later step resolves) takes
// instead of the root; an empty segment inside it is refused too, a trailing '/' is not.
TEST_CASE("web: a catch-all never binds a path that begins with '/' or holds an empty segment") {
  fixture f;
  web::router<api> r;
  for (const std::string_view target :
       {"/files//etc/passwd"sv, "/files///x"sv, "/files/a//b"sv, "/files/a/%2Fb"sv,
        "/files/%2Fetc/passwd"sv, "/files//"sv}) {
    const auto a = f.send(r, "GET", target);
    CHECK_EQ(a.status, 400);
  }
  CHECK_EQ(r.stats().bad_request, 6u);
  CHECK_EQ(f.send(r, "GET", "/files/a/b/").body, "a/b/"sv); // a directory's trailing '/'
}

// A '\' is a separator to Windows-style joins: "..\\x" is one segment to the router but
// climbs out of a directory there. Refused raw or decoded, in a catch-all or a capture.
TEST_CASE("web: a catch-all or text capture never binds a backslash") {
  fixture f;
  web::router<api> r;
  for (const std::string_view target :
       {"/files/..\\x"sv, "/files/a/%5C..%5Cx"sv, "/files/a%5cb"sv, "/files/\\etc"sv,
        "/users/a\\b"sv, "/users/%5C"sv, "/users/..%5c..%5cx"sv}) {
    const auto a = f.send(r, "GET", target);
    CHECK_EQ(a.status, 400);
  }
  CHECK_EQ(r.stats().bad_request, 7u);
}

// The catch-all refuses "%2F"; a one-segment text capture refuses it too, and "." and "..".
TEST_CASE("web: a text capture never binds a '/' or a dot segment") {
  fixture f;
  web::router<api> r;
  CHECK_EQ(f.send(r, "GET", "/users/..%2F..%2Fetc").status, 400);
  CHECK_EQ(f.send(r, "GET", "/users/a%2fb").status, 400);
  CHECK_EQ(f.send(r, "GET", "/users/%2e%2e").status, 400);
  CHECK_EQ(f.send(r, "GET", "/users/..").status, 400);
  CHECK_EQ(f.send(r, "GET", "/users/.").status, 400);
  CHECK_EQ(f.send(r, "GET", "/users/%2E").status, 400);
  CHECK_EQ(f.send(r, "GET", "/users/...").body, "..."sv);
  CHECK_EQ(f.send(r, "GET", "/users/%7Eada").body, "~ada"sv);
}

TEST_CASE("web: a capture never binds a NUL or another control byte") {
  fixture f;
  web::router<api> r;
  for (const std::string_view target : {"/users/a%00b"sv, "/users/a%0D%0Ab"sv, "/users/%1F"sv,
                                        "/files/a%00.txt"sv, "/files/x%7F"sv, "/files/a/%0a"sv})
    CHECK_EQ(f.send(r, "GET", target).status, 400);
  CHECK_EQ(f.send(r, "GET", "/users/a%20b").body, "a b"sv); // a space is not a control byte
  CHECK_EQ(f.send(r, "GET", "/files/%7E%C3%A9").body, "~\xc3\xa9"sv);
}

// RFC 3986 2.2 and 6.2.2.2: a reserved character and its percent-encoding are not
// equivalent; an unreserved one and its encoding are.
namespace {
std::string_view matrix() { return "matrix"; }
using reserved_api =
    web::routes<web::get<"/v;1", matrix>, web::get<"/a:b", matrix>, web::get<"/~me", matrix>>;
} // namespace

TEST_CASE("web: a literal's reserved character does not match its percent-encoding") {
  fixture f;
  web::router<reserved_api> r;
  CHECK_EQ(f.send(r, "GET", "/v;1").status, 200);
  CHECK_EQ(f.send(r, "GET", "/v%3B1").status, 404);
  CHECK_EQ(f.send(r, "GET", "/a%3Ab").status, 404);
  CHECK_EQ(f.send(r, "GET", "/%7Eme").status, 200);
  CHECK_EQ(f.send(r, "GET", "/%7e%6De").status, 200);
}

// RFC 9110 15.6.4 and 10.2.3: a service not ready yet answers 503 with Retry-After.
namespace {
std::uint32_t wait_s = 0;
web::unavailable_t later() { return web::unavailable(wait_s); }
web::result<std::string_view, web::unavailable_t, web::not_found_t> maybe(std::uint32_t id) {
  if (id == 0)
    return web::unavailable(wait_s);
  if (id == 1)
    return web::not_found();
  return "ready"sv;
}
using retry_api = web::routes<web::get<"/later", later>, web::get<"/maybe/{id}", maybe>>;
} // namespace

TEST_CASE("web: unavailable answers 503 with Retry-After rounded up to a power of two") {
  fixture f;
  web::router<retry_api> r;
  const std::pair<std::uint32_t, std::string_view> cases[] = {
      {0, "1"},   {1, "1"},    {2, "2"},           {3, "4"},
      {64, "64"}, {65, "128"}, {131072, "131072"}, {4000000000u, "131072"}};
  for (const auto& [seconds, field] : cases) {
    wait_s = seconds;
    const auto a = f.send(r, "GET", "/later");
    CHECK_EQ(a.status, 503);
    CHECK_EQ(a.retry_after, std::string(field));
    CHECK_EQ(a.body, "Service Unavailable\n"sv);
  }
  wait_s = 30;
  const auto u = f.send(r, "GET", "/maybe/0");
  CHECK_EQ(u.status, 503);
  CHECK_EQ(u.retry_after, std::string("32"));
  const auto n = f.send(r, "GET", "/maybe/1");
  CHECK_EQ(n.status, 404);
  CHECK(n.retry_after.empty());
  const auto ok = f.send(r, "GET", "/maybe/2");
  CHECK_EQ(ok.status, 200);
  CHECK_EQ(ok.body, "ready"sv);
  CHECK(ok.retry_after.empty());
}
