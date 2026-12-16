// Route predicates (predicates.hpp) and negotiation (negotiate.hpp): Content-Type (415),
// Accept groups (406), custom fields, Host and query predicates, and the rule that each
// field is read once and not at all without a field predicate.
#include <cstdint>
#include <string>
#include <string_view>
#include <vtr/testing/testing.hpp>
#include <vtr/web/negotiate.hpp>
#include <vtr/web/router.hpp>

#include "web_fixture.hpp"

namespace web = vtr::web;
using std::string_view_literals::operator""sv;
using vtr::http::field;
using web_test::fixture;

namespace {

std::string_view add() { return "added"; }
std::string_view list() { return "list"; }
std::string_view as_json() { return "json"; }
std::string_view as_html() { return "html"; }
std::string_view as_text() { return "text"; }
std::string_view v1() { return "v1"; }
std::string_view v2() { return "v2"; }
std::string_view site_a() { return "a"; }
std::string_view site_b() { return "b"; }
std::string_view report_csv() { return "csv"; }
std::string_view report_pdf() { return "pdf"; }

using api = web::routes<web::post<"/todos", add, web::content_type<"application/json">>,
                        web::get<"/todos", list>,
                        web::get<"/items", as_json, web::accepts<"application/json">>,
                        web::get<"/items", as_html, web::accepts<"text/html">>,
                        web::get<"/plain", as_text, web::accepts<"text/plain">>,
                        web::get<"/api", v1, web::header<"x-api-version", "1">>,
                        web::get<"/api", v2, web::header<"x-api-version", "2", 403>>,
                        web::get<"/site", site_a, web::host<"a.example">>,
                        web::get<"/site", site_b, web::host<"b.example">>,
                        web::get<"/report", report_csv, web::query_is<"format", "csv">>,
                        web::get<"/report", report_pdf, web::query_is<"format", "pdf">>>;

using plain_api = web::routes<web::get<"/", list>>;

} // namespace

TEST_CASE("web: a Content-Type predicate compares the media type without case or parameters") {
  fixture f;
  web::router<api> r;
  CHECK_EQ(f.send(r, "POST", "/todos", {{"Content-Type", "application/json"}}).body, "added"sv);
  CHECK_EQ(f.send(r, "POST", "/todos", {{"content-type", "Application/JSON; charset=utf-8"}}).body,
           "added"sv);
}

TEST_CASE("web: a Content-Type that differs, or none, is 415") {
  fixture f;
  web::router<api> r;
  const auto a = f.send(r, "POST", "/todos", {{"Content-Type", "text/plain"}});
  CHECK_EQ(a.status, 415);
  CHECK_EQ(a.body, "Unsupported Media Type\n"sv);
  CHECK_EQ(f.send(r, "POST", "/todos").status, 415);
  CHECK_EQ(f.send(r, "POST", "/todos", {{"Content-Type", "application/jsonx"}}).status, 415);
  CHECK_EQ(r.stats().unsupported_media, 3u);
  CHECK_EQ(f.send(r, "GET", "/todos").body, "list"sv); // another route on the path still takes
}

TEST_CASE("web: a predicate's status wins over 405") {
  fixture f;
  web::router<api> r;
  // POST /todos refuses the type; the path has GET too: 415, not 405.
  CHECK_EQ(f.send(r, "POST", "/todos", {{"Content-Type", "text/plain"}}).status, 415);
}

TEST_CASE("web: routes that differ by accepts are negotiated by weight") {
  fixture f;
  web::router<api> r;
  CHECK_EQ(f.send(r, "GET", "/items", {{"Accept", "application/json"}}).body, "json"sv);
  CHECK_EQ(f.send(r, "GET", "/items", {{"Accept", "text/html"}}).body, "html"sv);
  CHECK_EQ(f.send(r, "GET", "/items", {{"Accept", "text/html;q=0.5, application/json;q=0.4"}}).body,
           "html"sv);
  CHECK_EQ(f.send(r, "GET", "/items", {{"Accept", "text/*;q=0.9, application/json;q=0.8"}}).body,
           "html"sv);
  CHECK_EQ(f.send(r, "GET", "/items", {{"Accept", "*/*, text/html;q=0.1"}}).body, "json"sv);
}

TEST_CASE("web: among equal weights, or without Accept, the first declared route answers") {
  fixture f;
  web::router<api> r;
  CHECK_EQ(f.send(r, "GET", "/items").body, "json"sv);
  CHECK_EQ(f.send(r, "GET", "/items", {{"Accept", "*/*"}}).body, "json"sv);
  CHECK_EQ(f.send(r, "GET", "/items", {{"Accept", "text/html, application/json"}}).body, "json"sv);
}

TEST_CASE("web: an Accept that allows none of a group's types is 406") {
  fixture f;
  web::router<api> r;
  const auto a = f.send(r, "GET", "/items", {{"Accept", "image/png"}});
  CHECK_EQ(a.status, 406);
  CHECK_EQ(a.body, "Not Acceptable\n"sv);
  CHECK_EQ(f.send(r, "GET", "/items", {{"Accept", "application/json;q=0, text/html;q=0"}}).status,
           406);
  CHECK_EQ(f.send(r, "GET", "/plain", {{"Accept", "text/plain;q=0, */*"}}).status, 406);
  CHECK_EQ(f.send(r, "GET", "/plain", {{"Accept", "text/plain;level=1"}}).status, 406);
  CHECK_EQ(r.stats().not_acceptable, 4u);
}

TEST_CASE("web: a response Accept chose, its 406 included, says Vary: Accept, once; others do "
          "not") {
  fixture f;
  web::router<api> r;
  for (const char* accept : {"application/json", "text/html", "*/*"}) {
    const auto a = f.send(r, "GET", "/items", {{"Accept", accept}});
    CHECK_EQ(a.status, 200);
    CHECK_EQ(a.vary, "Accept"); // one field: "Accept, Accept" would show two
  }
  CHECK_EQ(f.send(r, "GET", "/items").vary, "Accept"); // without Accept too: it would vary
  CHECK_EQ(f.send(r, "GET", "/plain").vary, "Accept"); // a group of one
  const auto refused = f.send(r, "GET", "/items", {{"Accept", "image/png"}});
  CHECK_EQ(refused.status, 406);
  CHECK_EQ(refused.vary, "Accept");
  // Routes no Accept chooses, and their refusals, in a table that negotiates elsewhere.
  CHECK(!f.send(r, "GET", "/todos").has_vary);
  CHECK(!f.send(r, "POST", "/todos", {{"Content-Type", "text/plain"}}).has_vary); // 415
  CHECK(!f.send(r, "GET", "/api", {{"X-Api-Version", "2"}}).has_vary);
  CHECK(!f.send(r, "GET", "/nowhere").has_vary);
  web::router<plain_api> plain;
  CHECK(!f.send(plain, "GET", "/").has_vary);
}

TEST_CASE("web: Accept split across fields is read as one list") {
  fixture f;
  web::router<api> r;
  CHECK_EQ(f.send(r, "GET", "/items", {{"Accept", "image/png"}, {"Accept", "text/html"}}).body,
           "html"sv);
  CHECK_EQ(f.send(r, "GET", "/items",
                  {{"Accept", "application/json;q=0.2"}, {"accept", "text/html;q=0.3"}})
               .body,
           "html"sv);
}

TEST_CASE("web: a header predicate compares its first value; a refusal answers its status") {
  fixture f;
  web::router<api> r;
  CHECK_EQ(f.send(r, "GET", "/api", {{"X-API-Version", "1"}}).body, "v1"sv);
  CHECK_EQ(f.send(r, "GET", "/api", {{"x-api-version", "2"}, {"x-api-version", "1"}}).body, "v2"sv);
  const auto a = f.send(r, "GET", "/api", {{"x-api-version", "3"}});
  CHECK_EQ(a.status, 404); // the first route's refusal
  CHECK_EQ(f.send(r, "GET", "/api").status, 404);
}

TEST_CASE("web: a header predicate's own status is counted as refused") {
  fixture f;
  using only_v2 = web::routes<web::get<"/api", v2, web::header<"x-api-version", "2", 403>>>;
  web::router<only_v2> r;
  const auto a = f.send(r, "GET", "/api", {{"x-api-version", "3"}});
  CHECK_EQ(a.status, 403);
  CHECK_EQ(a.body, "Forbidden\n"sv);
  CHECK_EQ(r.stats().refused, 1u);
}

TEST_CASE("web: a host predicate compares the host without case and without its port") {
  fixture f;
  web::router<api> r;
  CHECK_EQ(f.send(r, "GET", "/site", {}, "a.example").body, "a"sv);
  CHECK_EQ(f.send(r, "GET", "/site", {}, "B.Example:8080").body, "b"sv);
  CHECK_EQ(f.send(r, "GET", "/site", {}, "c.example").status, 404);
  CHECK_EQ(f.send(r, "GET", "/site", {}, "").status, 404);
}

// An IP literal's port follows its ']': the ':' inside it are the address's.
TEST_CASE("web: a host predicate on an IP literal takes the port off after its bracket") {
  fixture f;
  using v6_api = web::routes<web::get<"/v6", site_a, web::host<"[::1]">>>;
  web::router<v6_api> r;
  CHECK_EQ(f.send(r, "GET", "/v6", {}, "[::1]").body, "a"sv);
  CHECK_EQ(f.send(r, "GET", "/v6", {}, "[::1]:8080").body, "a"sv);
  CHECK_EQ(f.send(r, "GET", "/v6", {}, "[::2]:8080").status, 404);
}

TEST_CASE("web: a query predicate compares the first parameter as it decodes") {
  fixture f;
  web::router<api> r;
  CHECK_EQ(f.send(r, "GET", "/report?format=csv").body, "csv"sv);
  CHECK_EQ(f.send(r, "GET", "/report?x=1&format=%70df").body, "pdf"sv);
  CHECK_EQ(f.send(r, "GET", "/report?form%61t=pdf&format=csv").body, "pdf"sv);
  CHECK_EQ(f.send(r, "GET", "/report?format=xml").status, 404);
  CHECK_EQ(f.send(r, "GET", "/report?format").status, 404);
  CHECK_EQ(f.send(r, "GET", "/report").status, 404);
}

TEST_CASE("web: a table without field predicates never reads the fields") {
  fixture f;
  web::router<plain_api> r;
  // A head whose fields cannot be read: any read of them would fault.
  vtr::http::request_head head{};
  head.method = "GET";
  head.target = "/";
  head.fields = nullptr;
  head.field_count = 1000;
  vtr::alloc::owned_arena arena(*f.source, f.source->acquire());
  vtr::http::request rq(head, {}, nullptr, &arena);
  vtr::lease out = f.pool.try_acquire(vtr::http::response::header_room);
  vtr::http::response rs(out);
  r(rq, rs);
  CHECK_EQ(rs.status, 200);
}

TEST_CASE("web: match_accept rates a type by the most specific range") {
  CHECK_EQ(web::match_accept("text/html", "text/html").specificity, 3);
  CHECK_EQ(web::match_accept("text/*;q=0.3", "text/html").value, 300);
  CHECK_EQ(web::match_accept("text/*;q=0.3", "text/html").specificity, 2);
  CHECK_EQ(web::match_accept("*/*;q=0.1, text/*;q=0.3, text/html;q=0.7", "text/html").value, 700);
  CHECK_EQ(web::match_accept("*/*;q=0.1, text/*;q=0.3", "image/png").value, 100);
  CHECK_EQ(web::match_accept("TEXT/HTML", "text/html").value, 1000);
  CHECK_EQ(web::match_accept("", "text/html").specificity, 0);
  CHECK_EQ(web::match_accept("text/html;level=1", "text/html").specificity, 0);
  CHECK_EQ(web::match_accept("text/html;q=0.5;ext=1", "text/html").value, 500);
  CHECK_EQ(web::match_accept("text/html;Q=0.25", "text/html").value, 250);
  CHECK_EQ(web::match_accept("text/html;q=1.000", "text/html").value, 1000);
  CHECK_EQ(web::match_accept("text/html;q=0", "text/html").specificity, 3);
}

TEST_CASE("web: match_accept ignores elements that do not parse") {
  CHECK_EQ(web::match_accept("text/html;q=1.5", "text/html").specificity, 0);
  CHECK_EQ(web::match_accept("text/html;q=0.1234", "text/html").specificity, 0);
  CHECK_EQ(web::match_accept("text/html;q=", "text/html").specificity, 0);
  CHECK_EQ(web::match_accept("text/html;q", "text/html").specificity, 0);
  CHECK_EQ(web::match_accept("text/html;q=1.01", "text/html").specificity, 0);
  CHECK_EQ(web::match_accept("*/html", "text/html").specificity, 0);
  CHECK_EQ(web::match_accept("texthtml, text/html;q=0.5", "text/html").value, 500);
  CHECK_EQ(web::match_accept(",,, text/html ,", "text/html").value, 1000);
  CHECK_EQ(web::match_accept("text/html;x=\"a,b;q=0\", text/html;q=0.2", "text/html").value, 200);
  CHECK_EQ(web::match_accept("nonsense", "").specificity, 0); // rates no type, an empty one too
}

namespace {

// How many one-byte changes of `text` equals_lower judges unlike a byte-wise case-blind
// compare: every byte value at every position, and the text a byte shorter and longer.
template <web::fixed_string Text>
int word_compare_errors() {
  static constexpr std::string_view lower = Text.view();
  const auto same = [](std::string_view text) {
    return web::detail::equals_lower<web::detail::lower_text<Text.length()>(Text.view())>(text);
  };
  int errors = 0;
  for (std::size_t at = 0; at < lower.size(); ++at)
    for (int b = 0; b < 256; ++b) {
      std::string text(lower);
      text[at] = static_cast<char>(b);
      const char want = b >= 'A' && b <= 'Z' ? static_cast<char>(b + 32) : static_cast<char>(b);
      errors += same(text) != (want == lower[at]) ? 1 : 0;
    }
  errors += same(lower.substr(0, lower.size() - 1)) ? 1 : 0;
  errors += same(std::string(lower) + "x") ? 1 : 0;
  // Read from a longer buffer: only the view's bytes count.
  const std::string longer = std::string(lower) + "zzzzzzzz";
  errors += same(std::string_view(longer).substr(0, lower.size())) ? 0 : 1;
  return errors;
}

} // namespace

// Field names, media types and hosts are compared without case against constants a word at
// a time: a letter's byte takes the letter and its capital, any other byte only itself.
TEST_CASE("web: a case-blind compare against a constant takes each letter's capital, no other "
          "byte") {
  CHECK_EQ(word_compare_errors<"a">(), 0);
  CHECK_EQ(word_compare_errors<"accept">(), 0);
  CHECK_EQ(word_compare_errors<"x-api-ve">(), 0);         // one whole word
  CHECK_EQ(word_compare_errors<"x-api-ver">(), 0);        // a word and a byte
  CHECK_EQ(word_compare_errors<"application/json">(), 0); // two words
  CHECK_EQ(word_compare_errors<"[::1]@`{~ 09z">(), 0);    // the bytes beside the letters
}

// RFC 9110 5.6.2: a token is one or more tchars, the letters, the digits and fifteen marks.
TEST_CASE("web: match_accept takes a range of every tchar and no other byte") {
  const std::string_view all = "!#$%&'*+-.^_`|~09azAZ/!#$%&'*+-.^_`|~09azAZ";
  CHECK_EQ(web::match_accept(all, all).specificity, 3);
  for (const char mark : std::string_view("!#$%&'*+-.^_`|~")) {
    const std::string range = std::string("a") + mark + "/b" + mark;
    CHECK_EQ(web::match_accept(range, range).specificity, 3);
  }
  for (const char other : std::string_view("@()<>[]{}:?=\\\x7f\x80")) {
    const std::string range = std::string("a") + other + "/b";
    CHECK_EQ(web::match_accept(range, range).specificity, 0);
  }
}

// RFC 9110 5.6.4: a quoted-pair ("\"") inside a quoted string does not end it, so the ','
// after it is the string's, not the list's: one element, text/* at 0.2, not a second
// element text/html at 0.9.
TEST_CASE("web: match_accept keeps a quoted-pair's quote inside its quoted string") {
  const auto r = web::match_accept("text/*;q=0.2;x=\"\\\", text/html;q=0.9, x\"", "text/html");
  CHECK_EQ(r.value, 200);
  CHECK_EQ(r.specificity, 2);
}

TEST_CASE("web: media_type_of drops the parameters and surrounding space") {
  CHECK_EQ(web::media_type_of(" application/json ; charset=utf-8"), "application/json"sv);
  CHECK_EQ(web::media_type_of("text/plain"), "text/plain"sv);
  CHECK_EQ(web::media_type_of(""), ""sv);
  CHECK(web::equal_without_case("Text/HTML", "text/html"));
  CHECK(!web::equal_without_case("text/html", "text/htm"));
}
