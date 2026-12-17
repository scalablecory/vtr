// RFC 3986 parsing (uri.hpp), HTTP's request-target forms, and percent-decoding, path
// segments and query parameters (percent.hpp).
#include <array>
#include <string>
#include <utility>
#include <vector>
#include <vtr/arena/arena.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/uri/percent.hpp>
#include <vtr/uri/uri.hpp>

using namespace vtr;
using std::string_view_literals::operator""sv;

namespace {
// Room on the stack for an arena's header and `Bytes` bytes after it.
template <std::size_t Bytes>
struct room_for {
  alignas(
      alloc::arena::fast_align) std::array<std::byte, alloc::arena::header_bytes + Bytes> bytes{};
};

// The recomposition of what parse() returned, which must be the text parsed.
std::string recompose(const uri::reference& r) {
  std::string s(r.size(), '\0');
  s.resize(r.write(s));
  return s;
}
} // namespace

TEST_CASE("uri: a URI splits into its five components and recomposes to the same text") {
  const auto r = uri::parse("foo://example.com:8042/over/there?name=ferret#nose"); // 3
  REQUIRE(r.has_value());
  CHECK_EQ(r->scheme, "foo"sv);
  CHECK_EQ(r->authority, "example.com:8042"sv);
  CHECK_EQ(r->path, "/over/there"sv);
  CHECK_EQ(r->query, "name=ferret"sv);
  CHECK_EQ(r->fragment, "nose"sv);
  CHECK(r->is_uri());
  CHECK(!r->is_absolute()); // a fragment
  CHECK_EQ(recompose(*r), "foo://example.com:8042/over/there?name=ferret#nose"sv);
  const auto urn = uri::parse("urn:example:animal:ferret:nose"); // 3, no authority
  REQUIRE(urn.has_value());
  CHECK(!urn->has_authority);
  CHECK_EQ(urn->path, "example:animal:ferret:nose"sv);
  CHECK(urn->is_absolute());
}

TEST_CASE("uri: an absent component differs from an empty one") {
  const auto a = uri::parse("a:");
  const auto b = uri::parse("a://?#");
  REQUIRE(a.has_value());
  REQUIRE(b.has_value());
  CHECK(!a->has_authority);
  CHECK(!a->has_query);
  CHECK(!a->has_fragment);
  CHECK(b->has_authority);
  CHECK(b->authority.empty());
  CHECK(b->has_query);
  CHECK(b->has_fragment);
  CHECK_EQ(recompose(*b), "a://?#"sv);
  const auto empty = uri::parse("");
  REQUIRE(empty.has_value()); // the empty relative reference (4.4: same-document)
  CHECK(!empty->has_scheme);
  CHECK(empty->path.empty());
}

TEST_CASE("uri: every example URI of RFC 3986 parses and recomposes unchanged") {
  // 1.1.2's examples, 3's, and the base URI of 5.4.
  for (const std::string_view s :
       {"ftp://ftp.is.co.za/rfc/rfc1808.txt"sv, "http://www.ietf.org/rfc/rfc2396.txt"sv,
        "ldap://[2001:db8::7]/c=GB?objectClass?one"sv, "mailto:John.Doe@example.com"sv,
        "news:comp.infosystems.www.servers.unix"sv, "tel:+1-816-555-1212"sv,
        "telnet://192.0.2.16:80/"sv, "urn:oasis:names:specification:docbook:dtd:xml:4.1.2"sv,
        "http://a/b/c/d;p?q"sv, "file:///etc/hosts"sv}) {
    const auto r = uri::parse(s);
    REQUIRE(r.has_value());
    CHECK(r->is_uri());
    CHECK_EQ(recompose(*r), s);
  }
}

TEST_CASE("uri: relative references parse, and a colon in a first segment is a scheme or an "
          "error") {
  const auto net = uri::parse("//g/x?y#z");
  REQUIRE(net.has_value());
  CHECK(!net->has_scheme);
  CHECK_EQ(net->authority, "g"sv);
  CHECK_EQ(net->path, "/x"sv);
  for (const std::string_view s : {"g"sv, "./g"sv, "g/"sv, "/g"sv, "?y"sv, "#s"sv, ";x"sv,
                                   "g;x?y#s"sv, ".."sv, "../g"sv, "./this:that"sv}) {
    const auto r = uri::parse(s);
    REQUIRE(r.has_value());
    CHECK(!r->has_scheme);
    CHECK_EQ(recompose(*r), s);
  }
  // 4.2: "this:that" is a URI with scheme "this"; a first segment with a ':' that is not a
  // scheme is refused.
  CHECK(uri::parse("this:that")->has_scheme);
  CHECK(!uri::parse(":g").has_value());
  CHECK(!uri::parse("1a:g").has_value());
  CHECK(!uri::parse("a_b:g").has_value());
}

TEST_CASE("uri: characters outside the grammar and malformed escapes are refused") {
  for (const std::string_view s :
       {"http://a/b c"sv, "http://a/<"sv, "http://a/\"x\""sv, "http://a/x#y#z"sv, "http://a/%"sv,
        "http://a/%4"sv, "http://a/%4g"sv, "http://a/%g4"sv, "http://a?%zz"sv, "http://a#%"sv,
        "http://a/\x7f"sv, "http://a/\x80"sv, "http://a/{x}"sv, "http://a/x\\y"sv, "http://a/^"sv,
        "http://a/`"sv, "http://a/|"sv, "http://a/[x]"sv, "a:\0b"sv}) {
    CHECK(!uri::parse(s).has_value());
  }
  // Each class at its edges: unreserved, sub-delims and pchar's ':' '@'; '/' and '?' in a
  // query and fragment.
  CHECK(uri::parse("http://a/AZaz09-._~!$&'()*+,;=:@%41?/?:@#/?:@").has_value());
  // Without an authority a path may not begin with "//".
  CHECK(uri::parse("a:/b").has_value());
  CHECK(!uri::parse("a:").value_or(uri::reference{}).has_authority);
}

TEST_CASE("uri: an authority splits into userinfo, host and port") {
  const auto a = uri::parse_authority("user:pw@example.com:8080");
  REQUIRE(a.has_value());
  CHECK(a->has_userinfo);
  CHECK_EQ(a->userinfo, "user:pw"sv);
  CHECK_EQ(a->host, "example.com"sv);
  CHECK_EQ(a->port, "8080"sv);
  CHECK(a->kind == uri::host_kind::reg_name);
  CHECK_EQ(a->port_number().value_or(0), 8080);
  const auto b = uri::parse_authority("example.com:");
  REQUIRE(b.has_value());
  CHECK(b->has_port);
  CHECK(!b->port_number().has_value()); // empty
  CHECK(!uri::parse_authority("a:65536")->port_number().has_value());
  CHECK_EQ(uri::parse_authority("a:65535")->port_number().value_or(0), 65535);
  CHECK_EQ(uri::parse_authority("a:00080")->port_number().value_or(0), 80);
  CHECK(!uri::parse_authority("a")->port_number().has_value());
  const auto empty = uri::parse_authority("");
  REQUIRE(empty.has_value()); // file:///: an empty reg-name
  CHECK(empty->host.empty());
  for (const std::string_view s : {"a:b:c"sv, "a:8x"sv, "a@b@c"sv, "[::1"sv, "[::1]x"sv,
                                   "[::1]:x"sv, "a b"sv, "a%2"sv, "u%@a"sv})
    CHECK(!uri::parse_authority(s).has_value());
}

TEST_CASE("uri: hosts are IPv4 addresses, IP literals or registered names") {
  CHECK(uri::parse_authority("192.0.2.16")->kind == uri::host_kind::ipv4);
  // 3.2.2: a host that looks like an address but is not one is a registered name.
  CHECK(uri::parse_authority("192.0.2.256")->kind == uri::host_kind::reg_name);
  CHECK(uri::parse_authority("192.0.2")->kind == uri::host_kind::reg_name);
  CHECK(uri::parse_authority("192.0.2.016")->kind == uri::host_kind::reg_name);
  const auto v6 = uri::parse_authority("[2001:db8::7]:443");
  REQUIRE(v6.has_value());
  CHECK(v6->kind == uri::host_kind::ipv6);
  CHECK_EQ(v6->host, "[2001:db8::7]"sv);
  CHECK_EQ(v6->port, "443"sv);
  CHECK(uri::parse_authority("[v7.fe80::a+en1]")->kind == uri::host_kind::ipv_future);
  CHECK(uri::parse_authority("[V1A.x]")->kind == uri::host_kind::ipv_future);
  for (const std::string_view s : {"[v.x]"sv, "[v.xy]"sv, "[v1.]"sv, "[v1x]"sv, "[vg.x]"sv,
                                   "[v1.x/y]"sv, "[]"sv, "[1.2.3.4]"sv, "[fe80::1%25en0]"sv})
    CHECK(!uri::parse_authority(s).has_value());
}

TEST_CASE("uri: IPv4 addresses follow dec-octet exactly") {
  for (const std::string_view s :
       {"0.0.0.0"sv, "255.255.255.255"sv, "1.22.199.249"sv, "10.0.250.9"sv})
    CHECK(uri::is_ipv4(s));
  for (const std::string_view s :
       {"256.0.0.0"sv, "1.2.3"sv, "1.2.3.4.5"sv, "01.2.3.4"sv, "1.2.3.04"sv, "1..3.4"sv,
        "1.2.3.4."sv, ".1.2.3.4"sv, "1.2.3.x"sv, "1000.2.3.4"sv, ""sv, "1.2.3.260"sv})
    CHECK(!uri::is_ipv4(s));
}

TEST_CASE("uri: IPv6 addresses follow every alternative of RFC 3986's ABNF") {
  for (const std::string_view s :
       {"1:2:3:4:5:6:7:8"sv, "::"sv, "::1"sv, "1::"sv, "1::8"sv, "1:2:3:4:5:6:7::"sv,
        "::2:3:4:5:6:7:8"sv, "1:2:3:4:5:6:1.2.3.4"sv, "::1.2.3.4"sv, "::ffff:1.2.3.4"sv,
        "1::1.2.3.4"sv, "1:2:3:4:5::1.2.3.4"sv, "abcd:EF01::"sv, "0000:0:00:000::"sv})
    CHECK(uri::is_ipv6(s));
  for (const std::string_view s :
       {"1:2:3:4:5:6:7"sv, "1:2:3:4:5:6:7:8:9"sv, "1:2:3:4:5:6:7::8"sv, ":::"sv, "1:::2"sv,
        "1::2::3"sv, ":1::"sv, "::1:"sv, "1:"sv, ":1"sv, "12345::"sv, "g::"sv, "1.2.3.4::"sv,
        "1:2:3:4:5:6:7:1.2.3.4"sv, "1:2:3:4:5:1.2.3.4"sv, "::1.2.3"sv, "::1.2.3.4:5"sv, ""sv,
        "1:2:3:4:5:6::1.2.3.4"sv})
    CHECK(!uri::is_ipv6(s));
}

TEST_CASE("uri: request targets take the form their method allows (RFC 9112 3.2)") {
  const auto origin = uri::parse_target("/where?q=now", "GET");
  REQUIRE(origin.has_value());
  CHECK(origin->form == uri::target_form::origin);
  CHECK_EQ(origin->ref.path, "/where"sv);
  CHECK_EQ(origin->ref.query, "q=now"sv);
  // "//a" in origin-form is a path, not an authority.
  const auto slashes = uri::parse_target("//a/b", "GET");
  REQUIRE(slashes.has_value());
  CHECK(!slashes->ref.has_authority);
  CHECK_EQ(slashes->ref.path, "//a/b"sv);
  const auto absolute = uri::parse_target("http://www.example.org/pub/WWW/TheProject.html", "GET");
  REQUIRE(absolute.has_value());
  CHECK(absolute->form == uri::target_form::absolute);
  CHECK_EQ(absolute->ref.authority, "www.example.org"sv);
  const auto connect = uri::parse_target("www.example.com:80", "CONNECT");
  REQUIRE(connect.has_value());
  CHECK(connect->form == uri::target_form::authority);
  CHECK_EQ(connect->ref.authority, "www.example.com:80"sv);
  const auto star = uri::parse_target("*", "OPTIONS");
  REQUIRE(star.has_value());
  CHECK(star->form == uri::target_form::asterisk);
  // Each form refused where it does not belong, and malformed targets.
  CHECK(!uri::parse_target("*", "GET").has_value());
  CHECK(!uri::parse_target("/x", "CONNECT").has_value());
  CHECK(!uri::parse_target("www.example.com", "CONNECT").has_value()); // no port
  CHECK(!uri::parse_target("u@www.example.com:80", "CONNECT").has_value());
  CHECK(!uri::parse_target("http://a/#frag", "GET").has_value());
  CHECK(!uri::parse_target("/a#frag", "GET").has_value());
  CHECK(!uri::parse_target("/a b", "GET").has_value());
  CHECK(!uri::parse_target("/a?%x", "GET").has_value());
  CHECK(!uri::parse_target("a/b", "GET").has_value());
  CHECK(!uri::parse_target("", "GET").has_value());
}

TEST_CASE("uri: decoding borrows text without escapes and decodes the rest into the arena") {
  room_for<64> room;
  alloc::arena arena(room.bytes);
  const std::string_view plain = "hello";
  const auto same = uri::decode(plain, arena);
  REQUIRE(same.has_value());
  CHECK(same->data() == plain.data()); // borrowed
  CHECK_EQ(arena.used(), 0u);
  const auto cafe = uri::decode("caf%C3%a9%2Fx", arena);
  REQUIRE(cafe.has_value());
  CHECK_EQ(*cafe, "caf\xc3\xa9/x"sv);
  CHECK_EQ(arena.used(), 7u);                                // exactly the decoded size
  CHECK_EQ(uri::decode("a+b", arena).value_or(""), "a+b"sv); // '+' is itself in a path
  CHECK_EQ(uri::decode("a+b%2B", arena, uri::plus::space).value_or(""), "a b+"sv);
  CHECK_EQ(uri::decode("%00", arena).value_or("x").size(), 1u);
}

TEST_CASE("uri: an invalid escape is refused, never passed through, and allocates nothing") {
  room_for<64> room;
  alloc::arena arena(room.bytes);
  for (const std::string_view s : {"%"sv, "%4"sv, "%4g"sv, "%g4"sv, "a%"sv, "%%41"sv, "%-1"sv}) {
    const auto r = uri::decode(s, arena);
    REQUIRE(!r.has_value());
    CHECK(r.error() == uri::outcome::invalid_escape);
    CHECK(!uri::decoded_size(s).has_value());
    CHECK(!uri::decodes_to(s, "A"));
    std::array<char, 8> out{};
    CHECK(!uri::decode_into(s, out).has_value());
  }
  CHECK_EQ(arena.used(), 0u);
  // An invalid escape never compares as a byte, not even the one it would read as.
  CHECK(!uri::decodes_to("%zz", "\xff"));
}

TEST_CASE("uri: decoding into a full arena is no_room, not truncated") {
  // A room of 16 bytes (an arena's rooms come in steps of alloc::arena::fast_align) and no
  // memory after it.
  room_for<16> room;
  alloc::arena arena(room.bytes);
  const auto r = uri::decode("%41%42%43%44%45%46%47%48%49%4A%4B%4C%4D%4E%4F%50%51", arena);
  REQUIRE(!r.has_value());
  CHECK(r.error() == uri::outcome::no_room);
  CHECK_EQ(arena.used(), 0u);
  const auto fits = uri::decode("%41%42%43%44%45%46%47%48%49%4A%4B%4C%4D%4E%4F%50", arena);
  CHECK_EQ(fits.value_or(""), "ABCDEFGHIJKLMNOP"sv); // exactly fits
  alloc::arena no_memory(std::span<std::byte>{});
  const auto none = uri::decode("%41", no_memory);
  CHECK(!none.has_value());
}

TEST_CASE("uri: decoded_size and decode_into agree, in place too") {
  CHECK_EQ(uri::decoded_size("a%20b%2f").value_or(0), 4u);
  CHECK_EQ(uri::decoded_size("").value_or(1), 0u);
  std::string text = "x%41%42y";
  const auto n = uri::decode_into(text, text);
  REQUIRE(n.has_value());
  text.resize(*n);
  CHECK_EQ(text, std::string("xABy"));
}

TEST_CASE("uri: decodes_to compares as it decodes") {
  CHECK(uri::decodes_to("caf%C3%A9", "caf\xc3\xa9"));
  CHECK(uri::decodes_to("", ""));
  CHECK(!uri::decodes_to("abc", "ab"));
  CHECK(!uri::decodes_to("ab", "abc"));
  CHECK(!uri::decodes_to("a%42", "aC"));
  CHECK(uri::decodes_to("a+b", "a+b"));
  CHECK(!uri::decodes_to("a+b", "a b"));
  CHECK(uri::decodes_to("a+b", "a b", uri::plus::space));
  // escapes::unreserved: an escape of a reserved character is not that character (RFC 3986
  // 2.2, 6.2.2.2); one of an unreserved character is.
  constexpr auto only = uri::escapes::unreserved;
  CHECK(uri::decodes_to("v%3B1", "v;1"));
  CHECK(!uri::decodes_to("v%3B1", "v;1", uri::plus::literal, only));
  CHECK(!uri::decodes_to("a%3Ab", "a:b", uri::plus::literal, only));
  CHECK(!uri::decodes_to("a%20b", "a b", uri::plus::literal, only));
  CHECK(uri::decodes_to("%7Euser%2D1", "~user-1", uri::plus::literal, only));
  CHECK(uri::decodes_to("v;1", "v;1", uri::plus::literal, only));
}

TEST_CASE("uri: a path's segments are split on the raw '/', before decoding") {
  const auto all = [](std::string_view p) {
    std::vector<std::string> out;
    for (const std::string_view s : uri::path_segments(p))
      out.emplace_back(s);
    return out;
  };
  CHECK(all("/a/b/") == std::vector<std::string>{"a", "b", ""});
  CHECK(all("/") == std::vector<std::string>{""});
  CHECK(all("").empty());
  CHECK(all("a/b") == std::vector<std::string>{"a", "b"});
  CHECK(all("//") == std::vector<std::string>{"", ""});
  CHECK(all("/a%2Fb/c") == std::vector<std::string>{"a%2Fb", "c"}); // %2F is data
  // Each segment points into the path.
  const std::string_view path = "/x/yz";
  auto it = uri::path_segments(path).begin();
  CHECK((*it).data() == path.data() + 1);
  ++it;
  CHECK((*it).data() == path.data() + 3);
  CHECK(it++ != uri::path_segments(path).end());
  CHECK(it == uri::path_segments(path).end());
}

TEST_CASE("uri: a query's parameters split on '&' and the first '='") {
  std::vector<std::string> seen;
  for (const uri::query_param q : uri::query_params("a=1&&flag&b=x=y&=v&c%26=%3D&"))
    seen.push_back(std::string(q.name) + (q.has_value ? "=" : "") + std::string(q.value));
  CHECK(seen == std::vector<std::string>{"a=1", "flag", "b=x=y", "=v", "c%26=%3D"});
  CHECK(uri::query_params("").begin() == uri::query_params("").end());
  CHECK(uri::query_params("&&").begin() == uri::query_params("&&").end());
  const uri::query_params q("first+name=Ada&x=1&first%20name=Grace");
  const auto found = q.find("first name");
  REQUIRE(found.has_value());
  CHECK_EQ(found->value, "Ada"sv); // the first occurrence
  CHECK(!q.find("missing").has_value());
  CHECK(!q.find("x=1").has_value());
}

// RFC 9110 9.3.6: CONNECT names the host and the port; there is no default port.
TEST_CASE("uri: CONNECT's authority-form needs a host and a port") {
  CHECK(!uri::parse_target("example.com:", "CONNECT").has_value()); // empty port
  CHECK(!uri::parse_target(":443", "CONNECT").has_value());         // empty host
  CHECK(uri::parse_target("example.com:443", "CONNECT").has_value());
}

// RFC 9110 4.2.1, 4.2.2: a recipient rejects an http or https URI with an empty host; the
// scheme compares without case, and other schemes keep RFC 3986's empty reg-name.
TEST_CASE("uri: an http target with an empty host is refused") {
  CHECK(!uri::parse_target("http:///x", "GET").has_value());
  CHECK(!uri::parse_target("http://:80/", "GET").has_value());
  CHECK(!uri::parse_target("HTTPS://@:1/", "GET").has_value());
  CHECK(!uri::parse_target("http:/x", "GET").has_value()); // no authority at all
  CHECK(uri::parse_target("HTTP://a/", "GET").has_value());
  CHECK(uri::parse_target("file:///etc", "GET").has_value());
}

TEST_CASE("uri: split_absolute_target gives the path and query parse_target gives") {
  for (const std::string_view target :
       {"http://example.com"sv, "http://example.com/"sv, "http://a/b/c?x=1&y"sv, "HTTP://a?"sv,
        "https://u:p@h:8080/p%20q"sv, "foo://h/p"sv, "foo:///p"sv, "http://[::1]:80/x"sv,
        "http://[v1.a:b]/"sv, "http://1.2.3.4:/x?q/?"sv, "http://h/a:b@c!$&'()*+,;=~"sv}) {
    const auto full = uri::parse_target(target, "GET");
    const auto light = uri::split_absolute_target(target);
    REQUIRE(full.has_value());
    REQUIRE(light.has_value());
    CHECK_EQ(light->path, full->ref.path);
    CHECK_EQ(light->query, full->ref.query);
    CHECK_EQ(light->has_query, full->ref.has_query);
  }
}

TEST_CASE("uri: split_absolute_target refuses what parse_target refuses") {
  for (const std::string_view target : {""sv,
                                        "/a"sv,
                                        "*"sv,
                                        "example.com:80"sv,
                                        "urn:isbn:1"sv,
                                        "http:/x"sv,
                                        "http:x"sv,
                                        "1http://h/"sv,
                                        "ht~tp://h/"sv,
                                        "http://h/#f"sv,
                                        "http://h#"sv,
                                        "http:///x"sv,
                                        "http://:80/"sv,
                                        "HTTPS://@:1/"sv,
                                        "http://h:8x/"sv,
                                        "http://h:80:80/"sv,
                                        "http://u^@h/"sv,
                                        "http://a@b@c/"sv,
                                        "http://h^/"sv,
                                        "http://h%2/"sv,
                                        "http://[::1/"sv,
                                        "http://[::1]x/"sv,
                                        "http://h/a b"sv,
                                        "http://h/a^"sv,
                                        "http://h/?a^"sv,
                                        "http://h/?%zz"sv}) {
    CHECK(!uri::parse_target(target, "GET").has_value() ||
          !uri::parse_target(target, "GET")->ref.has_authority);
    CHECK(!uri::split_absolute_target(target).has_value());
  }
}

// An IP literal is checked against its grammar, as parse_target checks it.
TEST_CASE("uri: split_absolute_target checks an IP literal's grammar") {
  for (const std::string_view target :
       {"http://[1::2::3]/"sv, "http://[1:2:3:4:5:6:7]/"sv, "http://[1:2:3:4:5:6:7:8:9]/"sv,
        "http://[1::2:3:4:5:6:7:8]/"sv, "http://[1::3:4:5:6:7:1.2.3.4]/"sv, "http://[1:]/"sv,
        "http://[1:2:3:4:5:6:1.2.3.4::]/"sv, "http://[12345::]/"sv, "http://[::1.2.3]/"sv,
        "http://[]/"sv, "http://[v1]/"sv, "http://[fe80::1%25eth0]/"sv, "http://[::1/]/"sv,
        "http://[a@b]/"sv}) {
    CHECK(!uri::parse_target(target, "GET").has_value());
    CHECK(!uri::split_absolute_target(target).has_value());
  }
  for (const std::string_view target :
       {"http://[1:2:3:4:5:6:7:8]/"sv, "http://[::]/"sv, "http://[1::]/"sv,
        "http://[::ffff:1.2.3.4]/"sv, "http://[1:2:3:4:5:6:1.2.3.4]/"sv, "http://[V7.x:y]/"sv}) {
    CHECK(uri::parse_target(target, "GET").has_value());
    CHECK(uri::split_absolute_target(target).has_value());
  }
}

// request_target's own write: authority-form's `ref` would recompose as "//host:port".
TEST_CASE("uri: an authority-form target recomposes to the target") {
  for (const auto& [target, method] :
       {std::pair{"example.com:443"sv, "CONNECT"sv}, std::pair{"*"sv, "OPTIONS"sv},
        std::pair{"/a?b"sv, "GET"sv}, std::pair{"http://h/p?q"sv, "GET"sv}}) {
    const auto t = uri::parse_target(target, method);
    REQUIRE(t.has_value());
    std::string s(t->size(), '\0');
    s.resize(t->write(s));
    CHECK_EQ(s, target);
  }
}
