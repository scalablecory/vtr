// The matcher (detail/match.hpp) by itself, over tables made to reach each of its ways: which
// route takes a path, with which captures, and what the refusals said. web_match_test runs
// the cases hosted; tests/freestanding/web_match.cpp runs them in an image, 32-bit ones
// included. No handler is called and nothing allocates.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>
#include <vtr/web/detail/match.hpp>
#include <vtr/web/routes.hpp>

namespace vtr::web::testing {

using sv = std::string_view;
using u32 = std::uint32_t;
using i32 = std::int32_t;

template <class... A>
sv any(A...) {
  return "x";
}

// Which route took a request, or what no route's refusal said, and its captures in order.
struct outcome {
  int route = -1;
  u32 allow = 0;
  std::uint16_t miss = 0;
  bool escaped = false;
  std::array<sv, 4> captures{};
};

// The matcher's sink: notes the route that took the request, and its captures.
template <class Table>
struct recorder {
  outcome& out;
  template <std::size_t I>
  void take(const web::detail::match_state<Table>& found) {
    out.route = static_cast<int>(I);
    out.escaped = Table::infos[I].pat.captures != 0 && found.escaped;
    const auto& pat = Table::infos[I].pat;
    std::size_t n = 0;
    for (std::size_t d = 0; d < pat.count; ++d) {
      if (pat.segs[d].kind == web::detail::seg_kind::rest)
        out.captures[n++] = found.rest;
      else if (pat.segs[d].kind != web::detail::seg_kind::literal)
        out.captures[n++] = found.caps[d];
    }
  }
};

// What the table `Routes` does with a request; `path` starts with a '/'.
template <class Routes>
outcome match(sv method, sv path) {
  using table = web::detail::table<Routes>;
  using matcher = web::detail::matcher<table>;
  outcome out;
  typename matcher::state s;
  s.head = nullptr;
  s.method = method;
  recorder<table> sink{out};
  if (!matcher::match(s, sink, path)) {
    out.allow = s.allow;
    out.miss = s.miss;
  }
  return out;
}

using api = web::routes<web::get<"/", any<>>,                                // 0
                        web::get<"/now", any<>>,                             // 1, 2, 3: one length
                        web::get<"/ntp", any<>>,                             //
                        web::get<"/log", any<>>,                             //
                        web::get<"/log.js", any<>>,                          // 4
                        web::get<"/users/me", any<>>,                        // 5
                        web::get<"/users/{name}", any<sv>>,                  // 6
                        web::put<"/users/{name}", any<sv>>,                  // 7
                        web::get<"/users/{name}/posts", any<sv>>,            // 8
                        web::get<"/n/{id}", any<u32>>,                       // 9
                        web::get<"/n/{id}/x", any<u32>>,                     // 10
                        web::get<"/n/{name}/y", any<sv>>,                    // 11
                        web::get<"/s/{v}", any<i32>>,                        // 12
                        web::get<"/f/{on}/b", any<bool>>,                    // 13
                        web::get<"/f/{name}/c", any<sv>>,                    // 14
                        web::get<"/files/index", any<>>,                     // 15
                        web::get<"/files/{path...}", any<sv>>,               // 16
                        web::put<"/files/{path...}", any<sv>>,               // 17
                        web::get<"/a/{x}/b/{y}", any<sv, sv>>,               // 18
                        web::get<"/a/mm/b/c", any<>>,                        // 19
                        web::get<"/twenty-four-characters!", any<>>,         // 20
                        web::get<"/t/{id}/{name}/{on}", any<u32, sv, bool>>, // 21
                        web::get<"/raw/{path...}", any<sv>>>;                // 22

// A request to a table and the route that takes it (-1: none), with its captures: `cases`
// are of `api`, `capture_cases` of `captures_only`.
struct match_case {
  sv method, path;
  int route;
  std::array<sv, 4> captures{};
};

inline constexpr match_case cases[] = {
    {"GET", "/", 0},
    {"HEAD", "/", 0},
    {"GET", "/now", 1},
    {"GET", "/ntp", 2},
    {"GET", "/log", 3},
    {"GET", "/log.js", 4},
    {"GET", "/nop", -1}, // the byte of /now or /ntp that tells them apart, and no more
    {"GET", "/ltp", -1},
    {"GET", "/log.jx", -1},
    {"GET", "/twenty-four-characters!", 20},
    {"GET", "/twenty-four-characters?", -1},
    {"GET", "/twenty-four-characterz!", -1},
    {"GET", "//", -1},
    {"GET", "/now/", -1},
    // A text before a capture, which takes what the text's routes refuse.
    {"GET", "/users/me", 5},
    {"PUT", "/users/me", 7, {"me"}},
    {"GET", "/users/m", 6, {"m"}},
    {"GET", "/users/mee", 6, {"mee"}},
    {"GET", "/users/me/posts", 8, {"me"}},
    {"GET", "/users/", -1},
    {"GET", "/users//posts", -1},
    {"GET", "/users/a/post", -1},
    // One kind of capture after another: the first does not go on as the path does.
    {"GET", "/n/7", 9, {"7"}},
    {"GET", "/n/0123456789", 9, {"0123456789"}},
    {"GET", "/n/7a", -1},
    {"GET", "/n/", -1},
    {"GET", "/n/7/x", 10, {"7"}},
    {"GET", "/n/7/y", 11, {"7"}},
    {"GET", "/n/a/y", 11, {"a"}},
    {"GET", "/n/a/x", -1},
    {"GET", "/s/5", 12, {"5"}},
    {"GET", "/s/-5", 12, {"-5"}},
    {"GET", "/s/-", -1},
    {"GET", "/s/--5", -1},
    {"GET", "/f/true/b", 13, {"true"}},
    {"GET", "/f/false/b", 13, {"false"}},
    {"GET", "/f/True/b", -1},
    {"GET", "/f/true/c", 14, {"true"}},
    {"GET", "/f/x/c", 14, {"x"}},
    // Catch-alls: an empty rest, and what the text beside them refuses.
    {"GET", "/files/index", 15},
    {"PUT", "/files/index", 17, {"index"}},
    {"GET", "/files/", 16, {""}},
    {"GET", "/files", -1},
    {"GET", "/files/a/b", 16, {"a/b"}},
    // Two captures, and the texts of the longer way beside them.
    {"GET", "/a/mm/b/c", 19},
    {"GET", "/a/mm/b/d", 18, {"mm", "d"}},
    {"GET", "/a/x/b/c", 18, {"x", "c"}},
    {"GET", "/t/1/two/true", 21, {"1", "two", "true"}},
    {"GET", "/t/1/two/tru", -1},
    // Segments around the length of a word, and longer than the longest text.
    {"GET", "/users/1234567", 6, {"1234567"}},
    {"GET", "/users/12345678", 6, {"12345678"}},
    {"GET", "/users/123456789", 6, {"123456789"}},
    {"GET", "/users/1234567/posts", 8, {"1234567"}},
    {"GET", "/users/12345678/posts", 8, {"12345678"}},
    {"GET", "/users/123456789/posts", 8, {"123456789"}},
    {"GET", "/users/1234567890123456/posts", 8, {"1234567890123456"}},
    {"GET", "/users/12345678901234567/posts", 8, {"12345678901234567"}},
    {"GET",
     "/users/a-user-with-a-name-that-is-longer-than-the-table's-texts/posts",
     8,
     {"a-user-with-a-name-that-is-longer-than-the-table's-texts"}},
    {"GET", "/a/1234567/b/1234567", 18, {"1234567", "1234567"}},
    // A byte that differs from '/' or '%' in its lowest bit, beside one.
    {"GET", "/users/a./posts", 8, {"a."}},
    {"GET", "/users/.a", 6, {".a"}},
    {"GET", "/users/$a", 6, {"$a"}},
    // Escapes of unreserved characters match a text; captures stay as they were sent.
    {"GET", "/%6eow", 1},
    {"GET", "/%6Eow", 1},
    {"GET", "/%6e%6f%77", 1},
    {"GET", "/log%2ejs", 4},
    {"GET", "/twenty%2Dfour-characters!", 20},
    {"GET", "/twenty-four-characters%21", -1}, // '!' is reserved
    {"GET", "/%2Fnow", -1},
    {"GET", "/now%2F", -1},
    {"GET", "/%6now", -1},
    {"GET", "/no%7", -1},
    {"GET", "/no%", -1},
    {"GET", "/%6gow", -1},
    {"GET", "/%ceow", -1},
    {"GET", "/%75sers/ada", 6, {"ada"}},
    {"GET", "/%75sers/a%64a", 6, {"a%64a"}},
    {"GET", "/users/m%65", 5}, // a text before a capture, escaped too
    {"PUT", "/users/m%65", 7, {"m%65"}},
    {"GET", "/users/m%2F", 6, {"m%2F"}},
    {"GET", "/users/%zz", 6, {"%zz"}},
    {"GET", "/users/m%65/posts", 8, {"m%65"}},
    {"GET", "/users/12345678%39/posts", 8, {"12345678%39"}},
    {"GET",
     "/%75sers/a-user-with-a-name-that-is-longer-than-the-table's-t%65xts/posts",
     8,
     {"a-user-with-a-name-that-is-longer-than-the-table's-t%65xts"}},
    {"GET",
     "/%75sers/me-and-a-name-whose-start-is-a-text/posts",
     8,
     {"me-and-a-name-whose-start-is-a-text"}},
    {"GET", "/twenty%2Dfour-characters!-and-more", -1},
    // More and longer segments than the copy of a path keeps.
    {"GET",
     "/%6eow/twenty-four-characters!!/twenty-four-characters!!/twenty-four-characters!!/"
     "twenty-four-characters!!/twenty-four-characters!!/twenty-four-characters!!",
     -1},
    {"GET", "/%6e/7", 9, {"7"}},
    {"GET", "/n/%37", -1}, // an escaped digit is no digit
    {"GET", "/%6e/%37", -1},
    {"GET", "/%6e/%37/y", 11, {"%37"}},
    {"GET", "/n/%37/y", 11, {"%37"}},
    {"GET", "/%73/-5", 12, {"-5"}},
    {"GET", "/%73/%2D5", -1},
    {"GET", "/%66/true/b", 13, {"true"}},
    {"GET", "/%66/tru%65/b", -1},
    {"GET", "/%66/tru%65/c", 14, {"tru%65"}},
    {"GET", "/files/inde%78", 15},
    {"PUT", "/files/inde%78", 17, {"inde%78"}},
    {"GET", "/files/%69ndex/x", 16, {"%69ndex/x"}},
    {"GET",
     "/%66iles/a/b/c/d/e/f/g/h/i/j/k/l/m/n/o/p/q",
     16,
     {"a/b/c/d/e/f/g/h/i/j/k/l/m/n/o/p/q"}},
    {"GET", "/%66iles/%61", 16, {"%61"}},
    {"GET", "/%6e/7/x/a/b/c/d/e/f/g/h", -1},
    {"GET", "/raw/%61", 22, {"%61"}},
    {"GET", "/a/m%6D/b/%63", 19},
    {"GET", "/a/m%6D/b/d", 18, {"m%6D", "d"}},
    {"GET", "/a/x/b/%63", 18, {"x", "%63"}},
    // Paths that end where a text or a capture would go on.
    {"GET", "/a/x", -1},
    {"GET", "/a/x/", -1},
    {"GET", "/a/x/b", -1},
    {"GET", "/t/1", -1},
    {"GET", "/t/1/two", -1},
    // As many bytes as the copy of a path holds: every segment longer than the longest text.
    {"GET",
     "/%74wenty-four-characters!!/twenty-four-characters!!/twenty-four-characters!!/"
     "twenty-four-characters!!/twenty-four-characters!!/twenty-four-characters!!",
     -1},
};

// No route is a text alone, so that a capture's '%' is no reason to walk a path again.
using captures_only = web::routes<web::get<"/c/{v}", any<sv>>,             // 0
                                  web::get<"/dd/{path...}", any<sv>>,      // 1
                                  web::get<"/c/{v}/one/{w}", any<sv, sv>>, // 2
                                  web::get<"/c/{v}/two/{w}", any<sv, sv>>, // 3
                                  web::get<"/e/{on}/z", any<bool>>,        // 4
                                  web::put<"/e/{v}/z", any<sv>>>;          // 5

inline constexpr match_case capture_cases[] = {
    {"GET", "/", -1},
    {"GET", "/c/a", 0, {"a"}},
    {"GET", "/c/%61", 0, {"%61"}},
    {"GET", "/c/a%", 0, {"a%"}},
    {"GET", "/dd/a/b", 1, {"a/b"}},
    {"GET", "/dd/%61/b", 1, {"%61/b"}},
    {"GET", "/dd/a%", 1, {"a%"}},
    {"GET", "/dd", -1}, // a character short of the second text of the switch
    {"GET", "/c/a/one/b", 2, {"a", "b"}},
    {"GET", "/c/a/two/b", 3, {"a", "b"}},
    {"GET", "/c/%61/tw%6F/b", 3, {"%61", "b"}},
    {"GET", "/c/a/", -1}, // ends before the byte that tells the two apart
    {"GET", "/c/a/one/", -1},
    {"GET", "/e/true/z", 4, {"true"}},
    {"PUT", "/e/true/z", 5, {"true"}},
    {"PUT", "/e/tru%65/z", 5, {"tru%65"}},
    {"GET", "/e/tru%65/z", -1}, // decoded it is a boolean, as sent it is none
    {"GET", "/%65/true/z", 4, {"true"}},
    {"PUT", "/%65/tru%65/z", 5, {"tru%65"}},
    {"GET", "/%65/tru%65/z", -1},
};

// Tables without a route of texts alone in which a route that comes first matches a path only
// with an escape decoded, and a later one takes the path as it stands: a text behind an
// earlier capture. In `edit_or_file` a request that reaches the wrong one is a way round the
// access rules of the other.
using edit_or_file =
    web::routes<web::get<"/docs/{name}/edit", any<sv>>, web::get<"/docs/{path...}", any<sv>>>;
using edit_or_put =
    web::routes<web::get<"/docs/{name}/edit", any<sv>>, web::put<"/docs/{path...}", any<sv>>>;
using number_or_names =
    web::routes<web::get<"/n/{id}/x", any<u32>>, web::put<"/n/{name}/{w}", any<sv, sv>>>;
// The way tried first is two places above the capture that takes the escape.
using two_places_on = web::routes<web::get<"/n/{id}/{v}/x", any<u32, sv>>,
                                  web::put<"/n/{name}/{v}/{w}", any<sv, sv, sv>>>;
// As `number_or_names`, with a predicate each, which no request here meets, of a status of its own.
using refused_twice =
    web::routes<web::get<"/n/{id}/x", any<u32>, web::header<"x-never", "1", 412>>,
                web::get<"/n/{name}/{w}", any<sv, sv>, web::header<"x-never", "2", 428>>>;
using methods_apart =
    web::routes<web::head<"/{a}/a", any<sv>>, web::head<"/{a}", any<sv>>,
                web::get<"/{a}/{path...}", any<sv, sv>>,
                web::head<"/{a}/ab/{path...}", any<sv, sv>>, web::put<"/{path...}", any<sv>>>;

// Whether a path is answered as `plain` is, the same path without its escapes: by the same
// route, or refused with the same methods and the same status.
template <class Routes>
bool as_plain(sv method, sv path, sv plain) {
  const outcome got = match<Routes>(method, path), want = match<Routes>(method, plain);
  return got.route == want.route && got.allow == want.allow && got.miss == want.miss;
}
// The requests to the tables above, all of them.
inline bool escapes_change_nothing() {
  return as_plain<edit_or_file>("GET", "/docs/a/%65dit", "/docs/a/edit") &&
         as_plain<edit_or_put>("GET", "/docs/a/%65dit", "/docs/a/edit") &&
         as_plain<number_or_names>("GET", "/n/7/%78", "/n/7/x") &&
         as_plain<number_or_names>("DELETE", "/n/7/%78", "/n/7/x") &&
         as_plain<two_places_on>("GET", "/n/7/b/%78", "/n/7/b/x") &&
         as_plain<refused_twice>("GET", "/n/7/%78", "/n/7/x") &&
         as_plain<methods_apart>("DELETE", "/%2d/%61", "/-/a");
}

// Whether `got` is what the case says; its captures lie in `path`, which is what was sent.
inline bool agrees(const match_case& want, const outcome& got, sv path) {
  if (got.route != want.route)
    return false;
  bool escaped = false;
  for (std::size_t i = 0; i < want.captures.size(); ++i) {
    const sv capture = got.captures[i];
    if (capture != want.captures[i])
      return false;
    if (capture.data() != nullptr && (capture.data() < path.data() ||
                                      capture.data() + capture.size() > path.data() + path.size()))
      return false;
    escaped = escaped || capture.find('%') != sv::npos;
  }
  return !escaped || got.escaped;
}

// More routes than one switch has cases (match.hpp's switch_cases): `Count` texts, each a
// character longer than the one before, and as many of one length with another first byte.
inline constexpr std::size_t many = 70;
template <std::size_t Size, char C>
consteval web::fixed_string<Size + 2> repeated() {
  web::fixed_string<Size + 2> out{};
  out.text[0] = '/';
  for (std::size_t i = 0; i < Size; ++i)
    out.text[i + 1] = C;
  return out;
}
inline constexpr sv first_bytes =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_~!$&'()*+,;=:@";
template <std::size_t I>
consteval web::fixed_string<4> other_byte() {
  web::fixed_string<4> out{};
  out.text[0] = '/';
  out.text[1] = first_bytes[I];
  out.text[2] = '.';
  return out;
}
template <class>
struct make_many;
// The two tables, from the indices of their routes.
template <std::size_t... I>
struct make_many<std::index_sequence<I...>> {
  using lengths = web::routes<web::get<repeated<I + 1, 'a'>(), any<>>...>;
  using bytes = web::routes<web::get<other_byte<I>(), any<>>...>;
};
using many_lengths = make_many<std::make_index_sequence<many>>::lengths;
using many_bytes = make_many<std::make_index_sequence<many>>::bytes;

// More places that search for a segment's end than are copied (max_inline_scans).
template <std::size_t I>
consteval web::fixed_string<10> with_capture() {
  web::fixed_string<10> out{};
  const char text[] = "/a/{v}/zz";
  for (std::size_t i = 0; i < sizeof text; ++i)
    out.text[i] = text[i];
  out.text[1] = first_bytes[I];
  return out;
}
template <class>
struct make_captures;
// The table, from the indices of its routes.
template <std::size_t... I>
struct make_captures<std::index_sequence<I...>> {
  using type = web::routes<web::get<with_capture<I>(), any<sv>>...>;
};
using many_captures = make_captures<std::make_index_sequence<30>>::type;

} // namespace vtr::web::testing
