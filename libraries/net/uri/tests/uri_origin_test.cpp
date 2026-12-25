// Origins, and the link that may not leave its site (origin.hpp). The links are those of
// browser/links.inc, which uri_browser_test reads in a real browser: what is kept here has to
// lead there where the browser says that the stranger's link leads.
#include <string>
#include <string_view>
#include <vector>
#include <vtr/arena/arena.hpp>
#include <vtr/arena/testing/room.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/uri/text.hpp>

using namespace vtr;
using vtr::alloc::testing::room_for;

namespace {

constexpr std::string_view home = "https://shop.example/";

constexpr std::string_view links_file =
#include "browser/links.inc"
    ;

struct row {
  std::string link;             // as a stranger wrote it
  std::string_view goes, stays; // for a browser, and for resolve_same_origin
};

std::vector<row> rows() {
  std::vector<row> out;
  std::string_view rest = links_file.substr(1);
  while (!rest.empty()) {
    const std::string_view line = rest.substr(0, rest.find('\n'));
    rest.remove_prefix(line.size() + 1);
    const std::size_t second = line.rfind(" | ");
    const std::size_t first = line.rfind(" | ", second - 1);
    row r;
    for (std::size_t i = 1; i < first - 1; ++i) { // between the quotes
      char c = line[i];
      if (c == '\\') {
        c = line[++i];
        c = c == 't' ? '\t' : c == 'n' ? '\n' : c;
      }
      r.link += c;
    }
    r.goes = line.substr(first + 3, second - first - 3);
    r.stays = line.substr(second + 3);
    out.push_back(r);
  }
  return out;
}

} // namespace

TEST_CASE("uri-origin: a link stays on its site or is refused, as the table says") {
  const auto table = rows();
  CHECK(table.size() > 30);
  std::size_t kept = 0;
  for (const row& r : table) {
    const auto whole = uri::resolve_same_origin(home, r.link);
    CHECK_EQ(std::string_view(whole ? *whole : "-"), r.stays);
    if (whole) {
      ++kept;
      CHECK_EQ(std::string_view(*whole), r.goes); // and it is what the browser makes of it
      CHECK(uri::same_origin(home, *whole));
    }
    room_for<256> room;
    alloc::arena arena(room.bytes);
    const auto in_arena = uri::resolve_same_origin(home, r.link, arena);
    CHECK_EQ(in_arena.has_value(), whole.has_value());
    if (in_arena)
      CHECK_EQ(*in_arena, r.stays);
    else
      CHECK(in_arena.error() == uri::outcome::malformed);
    CHECK(arena.used() <= 2 * (home.size() + r.link.size()) + 9);
  }
  CHECK(kept > 10);
}

TEST_CASE("uri-origin: letters that are not ASCII are no address") {
  CHECK(!uri::resolve_same_origin(home, "//sh\xc3\xb6p.example/"));
  CHECK(!uri::resolve_same_origin(home, "/caf\xc3\xa9"));
}

TEST_CASE("uri-origin: a home without an origin keeps nothing") {
  for (const std::string_view bad :
       {"", "/", "file:///a", "data:x", "https:///", "https://a:70000"})
    CHECK(!uri::resolve_same_origin(bad, "/cart"));
}

TEST_CASE("uri-origin: a full arena is no refusal of the link") {
  room_for<40> room; // for the address put together, not for its normal form
  alloc::arena arena(room.bytes);
  const auto got = uri::resolve_same_origin(home, "/cart", arena);
  REQUIRE(!got.has_value());
  CHECK(got.error() == uri::outcome::no_room);
}

TEST_CASE("uri-origin: scheme, host and port decide") {
  CHECK(uri::same_origin("http://a.example", "HTTP://A.EXAMPLE:80/x?y#z"));
  CHECK(uri::same_origin("http://a.example:8080/", "http://a.example:08080/b"));
  CHECK(uri::same_origin("https://a/", "https://%61:443"));
  CHECK(uri::same_origin("https://a%2Fb/", "https://a%2fb/"));
  CHECK(uri::same_origin("ws://a", "ws://a:80"));
  CHECK(uri::same_origin("wss://a", "wss://a:443"));
  CHECK(uri::same_origin("ftp://a", "ftp://a:21"));
  CHECK(uri::same_origin("https://[::1]/", "https://[::1]:443/"));
  CHECK(uri::same_origin("https://ann:pw@a/", "https://a/")); // no part of an origin
  CHECK(!uri::same_origin("http://a", "https://a"));
  CHECK(!uri::same_origin("http://a:443", "https://a:443"));
  CHECK(!uri::same_origin("http://a", "http://b"));
  CHECK(!uri::same_origin("http://a", "http://ab"));
  CHECK(!uri::same_origin("http://ab", "http://a"));
  CHECK(!uri::same_origin("http://a%2F", "http://a%3F"));
  CHECK(!uri::same_origin("http://a%2E", "http://a%21"));
  CHECK(!uri::same_origin("http://a%24", "http://a$")); // RFC 3986 2.2: not the same
  CHECK(!uri::same_origin("http://a", "http://a:81"));
  CHECK(!uri::same_origin("http://a", "ws://a"));
}

TEST_CASE("uri-origin: what has no origin is not even its own") {
  for (const std::string_view none :
       {"", "/a", "//a/", "file:///a", "file://a/b", "data:text/html,x", "urn:x", "http:a",
        "http://", "http:///a", "http://:80/", "http://a:65536/", "http://a b/", "gopher://a/"})
    CHECK(!uri::same_origin(none, none));
}

TEST_CASE("uri-origin: the parts of an address, and its usual port") {
  const auto parts = uri::parse("https://ann:pw@shop.example:8443/x");
  REQUIRE(parts.has_value());
  CHECK_EQ(parts->host(), std::string_view("shop.example"));
  CHECK_EQ(parts->userinfo(), std::string_view("ann:pw"));
  CHECK(parts->port() == 8443);
  CHECK(uri::parse("HTTPS://a")->port() == 443);
  CHECK(uri::parse("https://a:")->port() == 443);
  CHECK(uri::parse("ftp://a")->port() == 21);
  CHECK(!uri::parse("gopher://a")->port());
  CHECK(uri::parse("gopher://a:70")->port() == 70);
  CHECK(!uri::parse("http://a:65536")->port()); // written, and none that there is
  CHECK(uri::parse("/a")->host().empty());
  CHECK(uri::parse("/a")->userinfo().empty());
  CHECK(!uri::parse("/a")->port());
  CHECK(uri::usual_port("wss") == 443);
  CHECK(uri::usual_port("Ws") == 80);
  CHECK(!uri::usual_port("file"));
}
