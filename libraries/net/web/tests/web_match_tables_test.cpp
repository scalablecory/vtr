// The matcher (detail/match.hpp) over many tables drawn at random (match_tables.py writes them
// at build time) against a reference that does it the slow way: every pattern is held to the
// path segment by segment, and the routes that take it are asked in the order of decision 0101.
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/random/entropy.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/web/testing/match_cases.hpp>

#include "match_tables.hpp"

namespace web = vtr::web;
namespace detail = web::detail;
namespace drawn = vtr::web::testing;
using drawn::sv;
using std::string_view_literals::operator""sv;

namespace {

int hex(char c) {
  constexpr sv digits = "0123456789abcdef";
  const char lower = c >= 'A' && c <= 'F' ? static_cast<char>(c + 32) : c;
  const std::size_t at = digits.find(lower);
  return at == sv::npos ? -1 : static_cast<int>(at);
}
bool unreserved(int c) {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' ||
         c == '.' || c == '_' || c == '~';
}
// `text` with its escapes of unreserved characters decoded.
std::string decoded(sv text) {
  std::string out;
  for (std::size_t i = 0; i < text.size(); ++i) {
    if (text[i] == '%' && i + 2 < text.size() && hex(text[i + 1]) >= 0 && hex(text[i + 2]) >= 0)
      if (const int c = hex(text[i + 1]) * 16 + hex(text[i + 2]); unreserved(c)) {
        out += static_cast<char>(c);
        i += 2;
        continue;
      }
    out += text[i];
  }
  return out;
}

// A route that takes a path: its captures, and whether a text of it matched only decoded.
struct candidate {
  std::size_t route = 0;
  std::array<sv, 4> captures{};
  bool by_escape = false;
};
bool takes(const detail::pattern& pattern, sv path, candidate& out) {
  if (pattern.count == 0)
    return path == "/";
  std::size_t at = 0, captures = 0;
  for (std::size_t d = 0; d < pattern.count; ++d) {
    if (at == path.size())
      return false;
    ++at; // the '/'
    const detail::segment& want = pattern.segs[d];
    if (want.kind == detail::seg_kind::rest) {
      out.captures[captures] = path.substr(at);
      return true;
    }
    const std::size_t end = std::min(path.find('/', at), path.size());
    const sv segment = path.substr(at, end - at);
    at = end;
    if (want.kind == detail::seg_kind::literal) {
      if (decoded(segment) != want.text)
        return false;
      out.by_escape |= segment != want.text;
    } else {
      if (!detail::syntax_ok(want.kind, segment))
        return false;
      out.captures[captures++] = segment;
    }
  }
  return at == path.size();
}
// The order in which two patterns are asked: by the first segment whose kinds differ.
bool before(const detail::pattern& a, const detail::pattern& b) {
  for (std::size_t d = 0; d < a.count && d < b.count; ++d)
    if (a.segs[d].kind != b.segs[d].kind)
      return a.segs[d].kind < b.segs[d].kind;
  return false;
}

struct answer {
  drawn::outcome want;
  bool escape_decides = false; // a text matched only decoded, beside a pattern that has none
};

template <class Table>
answer reference(sv method, sv path) {
  std::vector<candidate> all;
  for (std::size_t i = 0; i < Table::count; ++i)
    if (candidate c{.route = i}; takes(Table::infos[i].pat, path, c))
      all.push_back(c);
  const auto pattern = [](const candidate& c) -> const detail::pattern& {
    return Table::infos[c.route].pat;
  };
  std::stable_sort(all.begin(), all.end(), [&](const candidate& a, const candidate& b) {
    return before(pattern(a), pattern(b));
  });
  answer out;
  out.escape_decides = std::ranges::any_of(all, &candidate::by_escape) &&
                       !std::ranges::all_of(all, &candidate::by_escape);
  for (const candidate& c : all) {
    const detail::route_info& route = Table::infos[c.route];
    const bool head_beside = std::ranges::any_of(all, [&](const candidate& other) {
      return Table::infos[other.route].method == "HEAD" && !before(pattern(c), pattern(other)) &&
             !before(pattern(other), pattern(c));
    });
    if (route.method != method && !(route.method == "GET" && method == "HEAD" && !head_beside)) {
      out.want.allow |= 1u << Table::methods.find(route.method);
      if (route.method == "GET")
        out.want.allow |= 1u << Table::head_id;
    } else if (route.npreds != 0) { // no request here has the field it wants
      if (out.want.miss == 0)
        out.want.miss = route.preds[0].fail;
    } else {
      out.want = {.route = static_cast<int>(c.route), .captures = c.captures};
      return out;
    }
  }
  return out;
}

// Numbers below a limit, from a seed.
struct dice {
  vtr::random::seeded_source source;
  std::size_t below(std::size_t limit) {
    unsigned char bytes[4];
    REQUIRE(source.fill(std::as_writable_bytes(std::span(bytes))));
    return (std::size_t{bytes[0]} | std::size_t{bytes[1]} << 8 | std::size_t{bytes[2]} << 16) %
           limit;
  }
};

// A path near the table's patterns: one of them with its captures filled in, or any
// segments, some characters escaped, and now and then cut short.
template <class Table>
std::string draw_path(dice& random) {
  constexpr sv segments[] = {
      "a",  "ab",    "5",  "-3",  "true", "abcdefghij",  "false",      "7",
      "-",  "x",     "",   "%",   "%2",   "%2F",         "%zz",        "tru",
      "ac", "\xff*", "%2", "a%2", "b",    "abcdefghijk", "abcdefghik", "12345678901234567890"};
  const auto any_segment = [&] { return segments[random.below(std::size(segments))]; };
  std::string path;
  if (random.below(4) != 0) {
    const detail::pattern& pattern = Table::infos[random.below(Table::count)].pat;
    for (std::size_t d = 0; d < pattern.count; ++d) {
      const detail::segment& s = pattern.segs[d];
      const bool keep = s.kind == detail::seg_kind::literal && random.below(8) != 0;
      path += "/" + std::string(keep ? s.text : any_segment());
    }
  } else {
    for (std::size_t d = random.below(5); d != 0; --d)
      path += "/" + std::string(any_segment());
  }
  if (path.empty())
    path = "/";
  if (random.below(4) != 0) {
    const std::size_t one_in = 1 + random.below(6);
    const sv digits = random.below(2) != 0 ? "0123456789ABCDEF" : "0123456789abcdef";
    std::string escaped;
    for (const char c : path) {
      const auto octet = static_cast<unsigned char>(c);
      if (c != '/' && c != '%' && random.below(one_in) == 0)
        escaped += {'%', digits[octet >> 4], digits[octet & 15]};
      else
        escaped += c;
    }
    path = escaped;
  }
  if (random.below(10) == 0)
    path.resize(1 + random.below(path.size()));
  return path;
}

struct tally {
  int taken = 0, refused = 0, escape_decides = 0;
};

template <class Routes>
void check_table(sv name, tally& seen) {
  using table = detail::table<Routes>;
  dice random{vtr::random::seeded_source(0x5eed)};
  for (int round = 0; round < 3000; ++round) {
    const std::string text = draw_path<table>(random);
    const std::unique_ptr<char[]> alone(new char[text.size()]);
    std::copy(text.begin(), text.end(), alone.get());
    const sv path(alone.get(), text.size());
    constexpr sv methods[] = {"GET", "PUT", "HEAD", "POST", "DELETE"};
    const sv method = methods[random.below(std::size(methods))];

    const answer expected = reference<table>(method, path);
    const drawn::outcome got = drawn::match<Routes>(method, path);
    const drawn::outcome& want = expected.want;
    bool escaped = false;
    for (const sv capture : want.captures)
      escaped |= capture.find('%') != sv::npos;
    const bool same = got.route == want.route && got.captures == want.captures &&
                      got.allow == want.allow && got.miss == want.miss && (!escaped || got.escaped);
    const std::string request = std::string(name) + " " + std::string(method) + " " + text;
    CHECK_EQ(same ? ""sv : sv(request), ""sv); // names a request that fails
    seen.taken += want.route >= 0 ? 1 : 0;
    seen.refused += want.allow != 0 || want.miss != 0 ? 1 : 0;
    seen.escape_decides += expected.escape_decides ? 1 : 0;
  }
}

} // namespace

TEST_CASE("web: tables drawn at random answer as a pattern by pattern reference does") {
  tally seen;
#define VTR_CHECK_TABLE(name) check_table<drawn::name>(#name, seen);
  VTR_TABLES(VTR_CHECK_TABLE)
#undef VTR_CHECK_TABLE
  // The requests do reach what the test is for: a pattern that takes the path as it stands,
  // beside one that takes it only with an escape decoded.
  CHECK(seen.taken > 10000);
  CHECK(seen.refused > 10000);
  CHECK(seen.escape_decides > 2000);
}
