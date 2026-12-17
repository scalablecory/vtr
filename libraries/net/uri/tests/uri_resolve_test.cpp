// Dot-segment removal, reference resolution and normalization (normalize.hpp), against
// RFC 3986's own examples (5.2.4, 5.4.1, 5.4.2, 6.2.2) and the resolution table of Go's
// net/url package (src/net/url/url_test.go, resolveReferenceTests, BSD-licensed; its
// entries are reproduced as test data: base, reference, expected).
#include <array>
#include <string>
#include <vtr/arena/arena.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/uri/normalize.hpp>
#include <vtr/uri/uri.hpp>

using namespace vtr;
using std::string_view_literals::operator""sv;

namespace {
struct example {
  std::string_view base, ref, expected;
};

// Room on the stack for an arena's header and `Bytes` bytes after it.
template <std::size_t Bytes>
struct room_for {
  alignas(
      alloc::arena::fast_align) std::array<std::byte, alloc::arena::header_bytes + Bytes> bytes{};
};

// Resolves `ref` against `base` into a fresh arena; "<error>" when it fails.
std::string resolved(std::string_view base, std::string_view ref) {
  room_for<512> room;
  alloc::arena arena(room.bytes);
  const auto r = uri::resolve(base, ref, arena);
  return r ? std::string(*r) : std::string("<error>");
}

std::string normalized(std::string_view text) {
  room_for<512> room;
  alloc::arena arena(room.bytes);
  const auto r = uri::normalize(text, arena);
  return r ? std::string(*r) : std::string("<error>");
}

std::string without_dots(std::string_view path) {
  std::string out(path.size(), '\0');
  out.resize(uri::remove_dot_segments(path, out));
  return out;
}

// Checks each example, printing the failing one.
void check_all(std::span<const example> examples) {
  for (const example& e : examples) {
    const std::string got = resolved(e.base, e.ref);
    if (got != e.expected) {
      vtr::testing::write("    base \"");
      vtr::testing::write(e.base);
      vtr::testing::write("\" ref \"");
      vtr::testing::write(e.ref);
      vtr::testing::write("\"\n");
    }
    CHECK_EQ(got, std::string(e.expected));
  }
}

constexpr std::string_view rfc_base = "http://a/b/c/d;p?q";
} // namespace

TEST_CASE("uri: every normal example of RFC 3986 5.4.1 resolves as the RFC says") {
  constexpr example normal[] = {
      {rfc_base, "g:h", "g:h"},
      {rfc_base, "g", "http://a/b/c/g"},
      {rfc_base, "./g", "http://a/b/c/g"},
      {rfc_base, "g/", "http://a/b/c/g/"},
      {rfc_base, "/g", "http://a/g"},
      {rfc_base, "//g", "http://g"},
      {rfc_base, "?y", "http://a/b/c/d;p?y"},
      {rfc_base, "g?y", "http://a/b/c/g?y"},
      {rfc_base, "#s", "http://a/b/c/d;p?q#s"},
      {rfc_base, "g#s", "http://a/b/c/g#s"},
      {rfc_base, "g?y#s", "http://a/b/c/g?y#s"},
      {rfc_base, ";x", "http://a/b/c/;x"},
      {rfc_base, "g;x", "http://a/b/c/g;x"},
      {rfc_base, "g;x?y#s", "http://a/b/c/g;x?y#s"},
      {rfc_base, "", "http://a/b/c/d;p?q"},
      {rfc_base, ".", "http://a/b/c/"},
      {rfc_base, "./", "http://a/b/c/"},
      {rfc_base, "..", "http://a/b/"},
      {rfc_base, "../", "http://a/b/"},
      {rfc_base, "../g", "http://a/b/g"},
      {rfc_base, "../..", "http://a/"},
      {rfc_base, "../../", "http://a/"},
      {rfc_base, "../../g", "http://a/g"},
  };
  static_assert(std::size(normal) == 23);
  check_all(normal);
}

TEST_CASE("uri: every abnormal example of RFC 3986 5.4.2 resolves as the RFC says (strict)") {
  constexpr example abnormal[] = {
      {rfc_base, "../../../g", "http://a/g"},
      {rfc_base, "../../../../g", "http://a/g"},
      {rfc_base, "/./g", "http://a/g"},
      {rfc_base, "/../g", "http://a/g"},
      {rfc_base, "g.", "http://a/b/c/g."},
      {rfc_base, ".g", "http://a/b/c/.g"},
      {rfc_base, "g..", "http://a/b/c/g.."},
      {rfc_base, "..g", "http://a/b/c/..g"},
      {rfc_base, "./../g", "http://a/b/g"},
      {rfc_base, "./g/.", "http://a/b/c/g/"},
      {rfc_base, "g/./h", "http://a/b/c/g/h"},
      {rfc_base, "g/../h", "http://a/b/c/h"},
      {rfc_base, "g;x=1/./y", "http://a/b/c/g;x=1/y"},
      {rfc_base, "g;x=1/../y", "http://a/b/c/y"},
      {rfc_base, "g?y/./x", "http://a/b/c/g?y/./x"},
      {rfc_base, "g?y/../x", "http://a/b/c/g?y/../x"},
      {rfc_base, "g#s/./x", "http://a/b/c/g#s/./x"},
      {rfc_base, "g#s/../x", "http://a/b/c/g#s/../x"},
      {rfc_base, "http:g", "http:g"}, // strict parsers
  };
  static_assert(std::size(abnormal) == 19);
  check_all(abnormal);
}

TEST_CASE("uri: resolution matches Go net/url's resolveReferenceTests beyond the RFC's") {
  // Go's table holds the RFC's examples too (above); these are the rest, every one.
  constexpr example go[] = {
      // Absolute URL references
      {"http://foo.com?a=b", "https://bar.com/", "https://bar.com/"},
      {"http://foo.com/", "https://bar.com/?a=b", "https://bar.com/?a=b"},
      {"http://foo.com/", "https://bar.com/?", "https://bar.com/?"},
      {"http://foo.com/bar", "mailto:foo@example.com", "mailto:foo@example.com"},
      // Path-absolute references
      {"http://foo.com/bar", "/baz", "http://foo.com/baz"},
      {"http://foo.com/bar?a=b#f", "/baz", "http://foo.com/baz"},
      {"http://foo.com/bar?a=b", "/baz?", "http://foo.com/baz?"},
      {"http://foo.com/bar?a=b", "/baz?c=d", "http://foo.com/baz?c=d"},
      // Multiple slashes
      {"http://foo.com/bar", "http://foo.com//baz", "http://foo.com//baz"},
      {"http://foo.com/bar", "http://foo.com///baz/quux", "http://foo.com///baz/quux"},
      // Scheme-relative
      {"https://foo.com/bar?a=b", "//bar.com/quux", "https://bar.com/quux"},
      // Path-relative: current directory, going down, going up
      {"http://foo.com", ".", "http://foo.com/"},
      {"http://foo.com/bar", ".", "http://foo.com/"},
      {"http://foo.com/bar/", ".", "http://foo.com/bar/"},
      {"http://foo.com", "bar", "http://foo.com/bar"},
      {"http://foo.com/", "bar", "http://foo.com/bar"},
      {"http://foo.com/bar/baz", "quux", "http://foo.com/bar/quux"},
      {"http://foo.com/bar/baz/", "quux", "http://foo.com/bar/baz/quux"},
      {"http://foo.com/bar/baz", "../quux", "http://foo.com/quux"},
      {"http://foo.com/bar/baz", "../../../../../quux", "http://foo.com/quux"},
      {"http://foo.com/bar", "..", "http://foo.com/"},
      {"http://foo.com/bar/baz", "./..", "http://foo.com/"},
      // ".." in the middle
      {"http://foo.com/bar/baz", "quux/dotdot/../tail", "http://foo.com/bar/quux/tail"},
      {"http://foo.com/bar/baz", "quux/./dotdot/../tail", "http://foo.com/bar/quux/tail"},
      {"http://foo.com/bar/baz", "quux/./dotdot/.././tail", "http://foo.com/bar/quux/tail"},
      {"http://foo.com/bar/baz", "quux/./dotdot/./../tail", "http://foo.com/bar/quux/tail"},
      {"http://foo.com/bar/baz", "quux/./dotdot/dotdot/././../../tail",
       "http://foo.com/bar/quux/tail"},
      {"http://foo.com/bar/baz", "quux/./dotdot/dotdot/./.././../tail",
       "http://foo.com/bar/quux/tail"},
      {"http://foo.com/bar/baz", "quux/./dotdot/dotdot/dotdot/./../../.././././tail",
       "http://foo.com/bar/quux/tail"},
      {"http://foo.com/bar/baz", "quux/./dotdot/../dotdot/../dot/./tail/..",
       "http://foo.com/bar/quux/dot/"},
      // Dot segments of the base are removed before the target is formed (5.2.4)
      {"http://foo.com/dot/./dotdot/../foo/bar", "../baz", "http://foo.com/dot/baz"},
      // Triple dot is not special
      {"http://foo.com/bar", "...", "http://foo.com/..."},
      // Fragment
      {"http://foo.com/bar", ".#frag", "http://foo.com/#frag"},
      {"http://example.org/", "#!$&%27()*+,;=", "http://example.org/#!$&%27()*+,;="},
      // Paths with escaping: an encoded '/' or '.' is not a delimiter
      {"http://foo.com/foo%2fbar/", "../baz", "http://foo.com/baz"},
      {"http://foo.com/1/2%2f/3%2f4/5", "../../a/b/c", "http://foo.com/1/a/b/c"},
      {"http://foo.com/1/2/3", "./a%2f../../b/..%2fc", "http://foo.com/1/2/b/..%2fc"},
      {"http://foo.com/1/2%2f/3%2f4/5", "./a%2f../b/../c", "http://foo.com/1/2%2f/3%2f4/a%2f../c"},
      {"http://foo.com/foo%20bar/", "../baz", "http://foo.com/baz"},
      {"http://foo.com/foo", "../bar%2fbaz", "http://foo.com/bar%2fbaz"},
      {"http://foo.com/foo%2dbar/", "./baz-quux", "http://foo.com/foo%2dbar/baz-quux"},
      // Extras
      {"https://a/b/c/d;p?q", "//g?q", "https://g?q"},
      {"https://a/b/c/d;p?q", "//g#s", "https://g#s"},
      {"https://a/b/c/d;p?q", "//g/d/e/f?y#s", "https://g/d/e/f?y#s"},
      {"https://a/b/c/d;p#s", "?y", "https://a/b/c/d;p?y"},
      {"https://a/b/c/d;p?q#s", "?y", "https://a/b/c/d;p?y"},
      // An empty query is kept
      {"https://a/b/c/d;p?q#s", "?", "https://a/b/c/d;p?"},
      // Opaque URLs
      {"https://foo.com/bar?a=b", "http:opaque", "http:opaque"},
      {"http:opaque?x=y#zzz", "https:/foo?a=b#frag", "https:/foo?a=b#frag"},
      {"http:opaque?x=y#zzz", "https:foo:bar", "https:foo:bar"},
      {"http:opaque?x=y#zzz", "https:bar/baz?a=b#frag", "https:bar/baz?a=b#frag"},
      {"http:opaque?x=y#zzz", "https://user@host:1234?a=b#frag", "https://user@host:1234?a=b#frag"},
      {"http:opaque?x=y#zzz", "?a=b#frag", "http:opaque?a=b#frag"},
  };
  static_assert(std::size(go) == 53);
  check_all(go);
}

TEST_CASE("uri: resolution refuses a base without a scheme and malformed references") {
  CHECK_EQ(resolved("/a/b", "c"), std::string("<error>"));
  CHECK_EQ(resolved("http://a/b", "c d"), std::string("<error>"));
  CHECK_EQ(resolved("http://a/%zz", "c"), std::string("<error>"));
  // A path that would begin with "//" under no authority keeps "/." in front.
  CHECK_EQ(resolved("a:/b", "/..//c"), std::string("a:/.//c"));
  CHECK_EQ(resolved("a:/b/c", ".//d"), std::string("a:/b//d"));
}

TEST_CASE("uri: resolution into a full arena is no_room, never a partial URI") {
  room_for<16> room; // rfc_base and "g" take up to 25 bytes
  alloc::arena arena(room.bytes);
  const auto r = uri::resolve(rfc_base, "g", arena);
  REQUIRE(!r.has_value());
  CHECK(r.error() == uri::outcome::no_room);
  CHECK_EQ(arena.used(), 0u);
}

TEST_CASE("uri: dot segments are removed as RFC 3986 5.2.4's examples show") {
  CHECK_EQ(without_dots("/a/b/c/./../../g"), std::string("/a/g"));
  CHECK_EQ(without_dots("mid/content=5/../6"), std::string("mid/6"));
  CHECK_EQ(without_dots("/../a"), std::string("/a"));
  CHECK_EQ(without_dots("/a/.."), std::string("/"));
  CHECK_EQ(without_dots("/a/."), std::string("/a/"));
  CHECK_EQ(without_dots("."), std::string(""));
  CHECK_EQ(without_dots(".."), std::string(""));
  CHECK_EQ(without_dots("../a"), std::string("a"));
  CHECK_EQ(without_dots("./a"), std::string("a"));
  CHECK_EQ(without_dots("/.a/..b/..."), std::string("/.a/..b/..."));
  CHECK_EQ(without_dots(""), std::string(""));
  CHECK_EQ(without_dots("a/b/../../.."), std::string("/"));
}

TEST_CASE("uri: normalization makes RFC 3986 6.2.2's equivalent URIs equal") {
  // 6.2.2: these two are equivalent.
  CHECK_EQ(normalized("eXAMPLE://a/./b/../b/%63/%7bfoo%7d"),
           std::string("example://a/b/c/%7Bfoo%7D"));
  CHECK_EQ(normalized("example://a/b/c/%7Bfoo%7D"), std::string("example://a/b/c/%7Bfoo%7D"));
  // 6.2.2.1: the host in lowercase, a decoded unreserved letter too; userinfo, path and
  // query keep their case.
  CHECK_EQ(normalized("HTTP://User@Www.Example.COM/A?B#C"),
           std::string("http://User@www.example.com/A?B#C"));
  CHECK_EQ(normalized("http://%41.com/%7e%2f?%5a=%e9"), std::string("http://a.com/~%2F?Z=%E9"));
  CHECK_EQ(normalized("http://[2001:DB8::A]/"), std::string("http://[2001:db8::a]/"));
}

TEST_CASE("uri: http and https normalize their empty path and default port (RFC 3986 6.2.3)") {
  CHECK_EQ(normalized("http://example.com"), std::string("http://example.com/"));
  CHECK_EQ(normalized("http://example.com:/"), std::string("http://example.com/"));
  CHECK_EQ(normalized("http://example.com:80/"), std::string("http://example.com/"));
  CHECK_EQ(normalized("https://example.com:443"), std::string("https://example.com/"));
  CHECK_EQ(normalized("HTTPS://example.com:0443/"), std::string("https://example.com/"));
  CHECK_EQ(normalized("http://example.com:8080"), std::string("http://example.com:8080/"));
  CHECK_EQ(normalized("https://example.com:80/"), std::string("https://example.com:80/"));
  // Another scheme keeps both (6.2.3 licenses only what the scheme defines).
  CHECK_EQ(normalized("ftp://example.com:"), std::string("ftp://example.com:"));
  CHECK_EQ(normalized("ftp://example.com"), std::string("ftp://example.com"));
}

TEST_CASE("uri: normalization keeps a relative path's dot segments and refuses what does not "
          "parse") {
  CHECK_EQ(normalized("../a/./b"), std::string("../a/./b"));
  CHECK_EQ(normalized("/a/./b/../c"), std::string("/a/c"));
  CHECK_EQ(normalized("/a/%2E%2E/b"), std::string("/b"));  // %2E is '.' (6.2.2.2 first)
  CHECK_EQ(normalized("a:/.//b"), std::string("a:/.//b")); // stays unambiguous
  CHECK_EQ(normalized("http://a/ b"), std::string("<error>"));
  alloc::arena arena(std::span<std::byte>{}); // no room, no memory
  const auto r = uri::normalize("http://a/", arena);
  REQUIRE(!r.has_value());
  CHECK(r.error() == uri::outcome::no_room);
}
