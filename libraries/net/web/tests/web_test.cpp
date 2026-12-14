// Routing (routes.hpp, router.hpp): the trie's precedence, captures and their syntax and
// conversion, the catch-all, escapes, methods and Allow, HEAD, targets, and what each
// rejection answers.
#include <cstdint>
#include <string_view>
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
  f.source->fail_at = 1;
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
  CHECK_EQ(f.send(r, "BREW", "/").allow, "GET, HEAD"sv); // a method no route names
}

TEST_CASE("web: an Allow the arena cannot hold is 500") {
  fixture f;
  web::router<api> r;
  f.source->fail_at = 1;
  const auto a = f.send(r, "POST", "/");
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

TEST_CASE("web: methods compare with case") {
  fixture f;
  web::router<api> r;
  CHECK_EQ(f.send(r, "get", "/").status, 405);
}

TEST_CASE("web: an absolute-form target routes by its path and query") {
  fixture f;
  web::router<api> r;
  CHECK_EQ(f.send(r, "GET", "http://example.com/users/me").body, "me"sv);
  CHECK_EQ(f.send(r, "GET", "http://example.com").body, "root"sv);
  CHECK_EQ(f.send(r, "GET", "http://example.com/users/ada?x=1").body, "ada"sv);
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
