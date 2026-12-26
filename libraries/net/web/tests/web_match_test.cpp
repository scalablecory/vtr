// The matcher (detail/match.hpp) over the tables of testing/match_cases.hpp, each path an
// allocation of its own size, and what it does to a path by words (detail/words.hpp) against a loop
// over its bytes.
#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vtr/random/entropy.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/web/testing/match_cases.hpp>

namespace web = vtr::web;
namespace detail = web::detail;
namespace match_cases = vtr::web::testing;
using match_cases::match;
using match_cases::sv;
using std::string_view_literals::operator""sv;

namespace {

// `text` alone in an allocation of its size, so that ASan sees a read past either end.
struct exact {
  std::unique_ptr<char[]> bytes;
  std::string_view view;
  explicit exact(std::string_view text)
      : bytes(new char[text.size()]), view(bytes.get(), text.size()) {
    std::copy(text.begin(), text.end(), bytes.get());
  }
};

// Two texts below one segment, and catch-alls above and beside them.
using under_catch_all =
    web::routes<web::get<"/a/b", match_cases::any<>>, web::get<"/a/c", match_cases::any<>>,
                web::get<"/a/c/d", match_cases::any<>>,
                web::put<"/{path...}", match_cases::any<sv>>, web::get<"/", match_cases::any<>>>;

// A table drawn at random: routes of up to three segments, few enough different ones
// that many overlap.
constexpr std::size_t random_routes = 8;
using random_table = detail::route_info[random_routes];

void draw_table(vtr::random::seeded_source& random, random_table& out) {
  constexpr sv texts[] = {"a", "ab", "5", "-3", "true", "b"};
  for (detail::route_info& r : out) {
    unsigned char draw[8];
    REQUIRE(random.fill(std::as_writable_bytes(std::span(draw))));
    r = detail::route_info{};
    r.method = draw[0] % 4 != 0 ? "GET" : "PUT";
    r.method_hash = detail::text_hash(r.method);
    r.pat.count = static_cast<std::uint8_t>(1 + draw[1] % 3);
    for (std::size_t i = 0; i < r.pat.count; ++i) {
      detail::segment& s = r.pat.segs[i];
      const unsigned kind = draw[2 + 2 * i], which = draw[3 + 2 * i];
      if (kind % 5 < 3) {
        s = {texts[which % std::size(texts)], detail::seg_kind::literal, 0};
      } else {
        s = {"x", static_cast<detail::seg_kind>(1 + which % 4), 0};
        if (i + 1 == r.pat.count && which % 16 < 4)
          s.kind = detail::seg_kind::rest, r.pat.rest = true;
        ++r.pat.captures;
      }
      s.hash = detail::text_hash(s.text);
    }
  }
}

// Whether some path matches both patterns, by their segments one after another.
bool share_a_path(const detail::pattern& a, const detail::pattern& b) {
  for (std::size_t d = 0;; ++d) {
    if ((d < a.count && a.segs[d].kind == detail::seg_kind::rest) ||
        (d < b.count && b.segs[d].kind == detail::seg_kind::rest))
      return true;
    if (d == a.count || d == b.count)
      return a.count == b.count;
    if (detail::compare_segments(a.segs[d], b.segs[d]) == detail::seg_order::disjoint)
      return false;
  }
}
bool one_pattern(const detail::pattern& a, const detail::pattern& b) {
  for (std::size_t d = 0; d < a.count && d < b.count; ++d)
    if (a.segs[d].kind != b.segs[d].kind || a.segs[d].text != b.segs[d].text)
      return false;
  return a.count == b.count;
}

} // namespace

TEST_CASE("web: a path that a text refuses is a catch-all's, however many texts are under it") {
  CHECK_EQ(match<under_catch_all>("GET", "/a/b").route, 0);
  CHECK_EQ(match<under_catch_all>("GET", "/a/c").route, 1);
  CHECK_EQ(match<under_catch_all>("GET", "/").route, 4);
  for (const sv path : {"/a/b"sv, "/a/c"sv, "/a/c/d"sv, "/a/d"sv, "/a"sv, "/x"sv, "/"sv}) {
    const auto got = match<under_catch_all>("PUT", path);
    CHECK_EQ(got.route, 3);
    CHECK_EQ(got.captures[0], path.substr(1));
  }
  // Both refuse, and both are heard: Allow has the methods of the two.
  const auto refused = match<under_catch_all>("DELETE", "/a/c");
  CHECK_EQ(refused.route, -1);
  CHECK_EQ(refused.allow, match<under_catch_all>("DELETE", "/x").allow |
                              match<match_cases::api>("DELETE", "/now").allow);
}

TEST_CASE("web: a table's overlaps are those of its routes two by two") {
  vtr::random::seeded_source random(0x7ab1e5);
  int conflicts = 0, shared = 0;
  for (int round = 0; round < 5000; ++round) {
    random_table infos;
    draw_table(random, infos);
    const auto tree = detail::build_tree<4 * random_routes, 40 * random_routes>(infos);
    const auto got = detail::overlaps_of(infos, tree);

    detail::conflict want{};
    for (std::size_t i = 0; i < random_routes; ++i)
      for (std::size_t j = i + 1; j < random_routes; ++j)
        if (const auto kind = detail::conflict_of(infos[i], infos[j]);
            kind != detail::conflict_kind::none && want.kind == detail::conflict_kind::none)
          want = {i, j, kind};
    CHECK(got.found.kind == want.kind);
    CHECK_EQ(got.found.first, want.first);
    CHECK_EQ(got.found.second, want.second);
    conflicts += want.kind != detail::conflict_kind::none ? 1 : 0;

    for (std::size_t leaf = 0; leaf < got.leaves; ++leaf) {
      const detail::pattern& mine = infos[tree.ids[got.first[leaf]]].pat;
      const bool shares = std::ranges::any_of(infos, [&](const detail::route_info& r) {
        return !one_pattern(mine, r.pat) && share_a_path(mine, r.pat);
      });
      CHECK_EQ(got.shared[got.first[leaf]], shares);
      shared += shares ? 1 : 0;
    }
  }
  CHECK(conflicts > 1000); // the tables do overlap
  CHECK(shared > 10000);
}

TEST_CASE("web: each path goes to its route with its captures, as it was sent") {
  const auto check = []<class Table>(std::span<const match_cases::match_case> cases) {
    for (const match_cases::match_case& c : cases) {
      const exact path(c.path);
      const auto got = match<Table>(c.method, path.view);
      CHECK_EQ(got.route, c.route);
      CHECK_EQ(agrees(c, got, path.view) ? ""sv : c.path, ""sv); // names a path that fails
    }
  };
  check.operator()<match_cases::api>(match_cases::cases);
  check.operator()<match_cases::captures_only>(match_cases::capture_cases);
}

TEST_CASE("web: what follows a path in its buffer does not take part in the match") {
  for (const match_cases::match_case& c : match_cases::cases) {
    for (const sv after : {"/x"sv, "w"sv, "%6e"sv, "e/posts"sv, "true/b"sv, "7"sv, "/b/c"sv}) {
      const std::string buffer = std::string(c.path) + std::string(after);
      const std::string_view path(buffer.data(), c.path.size());
      const auto got = match<match_cases::api>(c.method, path);
      CHECK(agrees(c, got, path));
    }
  }
}

TEST_CASE("web: a refusal tells the methods of the routes the path matched, escaped or not") {
  const auto plain = match<match_cases::api>("DELETE", "/users/ada");
  CHECK_EQ(plain.route, -1);
  CHECK(plain.allow != 0);
  for (const std::string_view path : {"/users/a%64a"sv, "/%75sers/ada"sv, "/%75sers/a%64a"sv}) {
    const auto escaped = match<match_cases::api>("DELETE", path);
    CHECK_EQ(escaped.route, -1);
    CHECK_EQ(escaped.allow, plain.allow);
  }
  CHECK_EQ(match<match_cases::api>("DELETE", "/nothing/%61").allow, 0u);
}

TEST_CASE("web: a text behind a capture, sent escaped, comes before a catch-all") {
  using table = match_cases::edit_or_file;
  const exact path("/docs/a/%65dit");
  const auto got = match<table>("GET", path.view);
  CHECK_EQ(got.route, 0);
  CHECK_EQ(got.captures[0], "a"sv);
  CHECK_EQ(match<table>("GET", "/docs/a/%65dix").route, 1);
  CHECK_EQ(match<table>("GET", "/docs/a/%65dix").captures[0], "a/%65dix"sv);
}

TEST_CASE("web: a text behind a capture, sent escaped, is found though a catch-all refuses") {
  using table = match_cases::edit_or_put;
  const exact path("/docs/a/%65dit");
  CHECK_EQ(match<table>("GET", path.view).route, 0);
  CHECK_EQ(match<table>("PUT", path.view).route, 1);
}

TEST_CASE("web: a text behind a number, sent escaped, comes before a capture behind a name") {
  using table = match_cases::number_or_names;
  const exact path("/n/7/%78");
  const auto got = match<table>("GET", path.view);
  CHECK_EQ(got.route, 0);
  CHECK_EQ(got.captures[0], "7"sv);
  CHECK_EQ(match<table>("PUT", path.view).route, 1);
  CHECK(match_cases::as_plain<table>("DELETE", path.view, "/n/7/x"));
}

TEST_CASE("web: a text sent escaped is found though the way to it parts two segments before") {
  using table = match_cases::two_places_on;
  const exact path("/n/7/b/%78");
  const auto got = match<table>("GET", path.view);
  CHECK_EQ(got.route, 0);
  CHECK_EQ(got.captures[1], "b"sv);
  CHECK_EQ(match<table>("PUT", path.view).route, 1);
}

TEST_CASE("web: of two predicates that refuse an escaped path the first route's gives the status") {
  using table = match_cases::refused_twice;
  const exact path("/n/7/%78");
  CHECK_EQ(match<table>("GET", path.view).miss, 412);
  CHECK_EQ(match<table>("GET", "/n/a/%78").miss, 428);
}

TEST_CASE("web: Allow has the methods of every route that an escaped path matches decoded") {
  using table = match_cases::methods_apart;
  const exact path("/%2d/%61");
  const auto got = match<table>("DELETE", path.view);
  CHECK_EQ(got.route, -1);
  CHECK_EQ(got.allow, match<table>("DELETE", "/-/a").allow);
  CHECK_EQ(std::popcount(got.allow), 3); // GET, HEAD and PUT
  CHECK(match_cases::escapes_change_nothing());
}

TEST_CASE("web: a table with more lengths, or first bytes, than one switch has cases") {
  static_assert(match_cases::many > 64);
  for (std::size_t i = 0; i < match_cases::many; ++i) {
    const auto of = static_cast<int>(i);
    const exact path("/" + std::string(i + 1, 'a'));
    CHECK_EQ(match<match_cases::many_lengths>("GET", path.view).route, of);
    const exact wrong("/" + std::string(i, 'a') + "b");
    CHECK_EQ(match<match_cases::many_lengths>("GET", wrong.view).route, -1);
    const exact byte("/" + std::string(1, match_cases::first_bytes[i]) + ".");
    CHECK_EQ(match<match_cases::many_bytes>("GET", byte.view).route, of);
  }
  CHECK_EQ(match<match_cases::many_lengths>("GET", "/" + std::string(71, 'a')).route, -1);
  CHECK_EQ(match<match_cases::many_lengths>("GET", "/").route, -1);
  CHECK_EQ(match<match_cases::many_bytes>("GET", "/?.").route, -1);
}

TEST_CASE("web: a table with many captures of text finds each segment's end") {
  for (std::size_t i = 0; i < 30; ++i) {
    for (const std::string_view name : {"b"sv, "1234567"sv, "12345678"sv, "123456789abcdefgh"sv}) {
      const exact path("/" + std::string(1, match_cases::first_bytes[i]) + "/" + std::string(name) +
                       "/zz");
      const auto got = match<match_cases::many_captures>("GET", path.view);
      CHECK_EQ(got.route, static_cast<int>(i));
      CHECK_EQ(got.captures[0], name);
    }
  }
}

TEST_CASE("web: a segment's end and its '%' are those a loop over the bytes finds") {
  vtr::random::seeded_source random(0x5eed);
  // Bytes that differ from '/' and '%' in their lowest bit, beside them.
  constexpr std::string_view bytes = "/%.$a7";
  for (int round = 0; round < 20000; ++round) {
    unsigned char draw[42];
    REQUIRE(random.fill(std::as_writable_bytes(std::span(draw))));
    const std::size_t size = 1 + draw[0] % 40;
    const int rare = draw[1] % 3; // how often a byte is one of `bytes`
    std::string text(size, 'b');
    for (std::size_t i = 0; i < size; ++i)
      if (draw[2 + i] % (1 + 8 * rare) == 0)
        text[i] = bytes[(draw[2 + i] / 32) % bytes.size()];
    const std::size_t slash = std::min(text.find('/'), size);
    const bool percent = text.find('%') < slash;

    const exact alone(text);
    bool saw = false;
    CHECK_EQ(detail::segment_end<false>(alone.view.data(), size, saw), slash);
    CHECK_EQ(saw, percent);
    CHECK_EQ(detail::holds_percent(alone.view.data(), size), text.find('%') != text.npos);

    const exact after("/%%/%%/" + text);
    saw = false;
    CHECK_EQ(detail::segment_end<true>(after.view.data() + 7, size, saw), slash);
    CHECK_EQ(saw, percent);
  }
}

TEST_CASE("web: only an escape of an unreserved character is decoded") {
  for (int octet = 0; octet < 256; ++octet) {
    const char* const upper = "0123456789ABCDEF";
    const char* const lower = "0123456789abcdef";
    const char c = static_cast<char>(octet);
    const bool unreserved = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                            (c >= '0' && c <= '9') || c == '-' || c == '.' || c == '_' || c == '~';
    for (const char* digits : {upper, lower}) {
      const char escape[] = {'%', digits[octet >> 4], digits[octet & 15]};
      CHECK_EQ(detail::unreserved_escape(escape, 3), unreserved ? c : '\0');
      CHECK_EQ(detail::unreserved_escape(escape, 2), '\0');
    }
  }
  CHECK_EQ(detail::unreserved_escape("%g1", 3), '\0');
  CHECK_EQ(detail::unreserved_escape("%6g", 3), '\0');
  CHECK_EQ(detail::unreserved_escape("%6/", 3), '\0');
}

TEST_CASE("web: the copy of a path is cut at the longest text and after the deepest pattern") {
  static constexpr std::size_t longest = 5, segments = 2;
  static constexpr std::size_t room = (segments + 1) * (longest + 2);
  const auto copy_of = [](std::string_view text) {
    const exact path(text);
    const std::unique_ptr<char[]> out(new char[room]);
    const char* const from = path.view.data();
    char* const end =
        detail::decode_unreserved(from, from + path.view.size(), out.get(), longest, segments);
    return std::string(out.get(), end);
  };
  CHECK_EQ(copy_of("/%61b/c%2Fd"), "/ab/c%2Fd"sv);
  CHECK_EQ(copy_of("/12345/123456/x"), "/12345/123456/x"sv);
  CHECK_EQ(copy_of("/1234567/x"), "/123456/x"sv);
  CHECK_EQ(copy_of("/1234567890/1234567890/1234567890/1234567890"), "/123456/123456/123456"sv);
  CHECK_EQ(copy_of("/a/b/c/d/e"), "/a/b/c"sv);
  CHECK_EQ(copy_of("/12345%61%62/x"), "/12345a/x"sv);
}
