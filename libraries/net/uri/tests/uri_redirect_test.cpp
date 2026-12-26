// Where a client goes after a redirect (redirect.hpp), and where it does not.
#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <vtr/arena/arena.hpp>
#include <vtr/arena/testing/memory.hpp>
#include <vtr/arena/testing/room.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/uri/redirect.hpp>

using namespace vtr;
using uri::redirect_refusal;

namespace {

// The address, with " (elsewhere)" behind one of another origin, or the refusal's name.
std::string next(std::string_view from, std::string_view location) {
  alloc::testing::test_memory memory; // every allocation a heap run of its exact size
  alloc::arena arena(memory);
  const auto found = uri::follow_redirect(from, location, arena);
  CHECK(arena.used() <= 2 * (from.size() + location.size()) + 6);
  if (found)
    return std::string(found->address) + (found->same_origin ? "" : " (elsewhere)");
  switch (found.error()) {
  case redirect_refusal::malformed:
    return "malformed";
  case redirect_refusal::other_scheme:
    return "other_scheme";
  case redirect_refusal::insecure:
    return "insecure";
  case redirect_refusal::no_room:
    break;
  }
  return "no_room";
}

constexpr std::string_view page = "https://shop.example/a/b?c=1";

} // namespace

TEST_CASE("redirect: a path, a query and a whole address on the same origin") {
  CHECK_EQ(next(page, "/login"), "https://shop.example/login");
  CHECK_EQ(next(page, "d/../e"), "https://shop.example/a/e");
  CHECK_EQ(next(page, "?c=2"), "https://shop.example/a/b?c=2");
  CHECK_EQ(next(page, ""), "https://shop.example/a/b?c=1");
  CHECK_EQ(next(page, "https://SHOP.example:443/x"), "https://SHOP.example:443/x");
  CHECK_EQ(next("http://shop.example", "http://shop.example/"), "http://shop.example/");
}

TEST_CASE("redirect: another host, port or scheme is another origin") {
  CHECK_EQ(next(page, "https://www.shop.example/a"), "https://www.shop.example/a (elsewhere)");
  CHECK_EQ(next(page, "//cdn.example/a"), "https://cdn.example/a (elsewhere)");
  CHECK_EQ(next(page, "https://shop.example:8443/a"), "https://shop.example:8443/a (elsewhere)");
  CHECK_EQ(next("http://shop.example/a", "https://shop.example/a"),
           "https://shop.example/a (elsewhere)");
}

TEST_CASE("redirect: never from https to http") {
  CHECK_EQ(next(page, "http://shop.example/a"), "insecure");
  CHECK_EQ(next("HTTPS://shop.example/", "HTTP://other.example/"), "insecure");
  CHECK_EQ(next("http://shop.example/", "http://other.example/"),
           "http://other.example/ (elsewhere)");
}

TEST_CASE("redirect: a scheme that is not the web's is not followed") {
  for (const char* location : {"file:///etc/passwd", "ftp://a.example/", "javascript:alert(1)",
                               "data:text/plain,x", "wss://a.example/", "httpss://a.example/"})
    CHECK_EQ(next(page, location), "other_scheme");
}

TEST_CASE("redirect: what is no address, or has nobody to ask, is malformed") {
  for (const char* location :
       {"/a b", "/a\r\nX: y", "/%zz", "https:///a", "https:/a", "https:a", "//", "https://:443/",
        "https://a.example:99999/", "https://a.example:0/", "https://[::1/", "https://a\\b/"})
    CHECK_EQ(next(page, location), "malformed");
  CHECK_EQ(next("/a", "https://a.example/"), "malformed");
  CHECK_EQ(next("ftp://a.example/", "https://a.example/"), "malformed");
  CHECK_EQ(next("https://:1/", "https://a.example/"), "malformed");
}

TEST_CASE("redirect: a name and password are dropped, the server's and the old address's") {
  CHECK_EQ(next(page, "https://ann:secret@shop.example/x"), "https://shop.example/x");
  CHECK_EQ(next("https://ann:secret@shop.example/a", "/x"), "https://shop.example/x");
  CHECK_EQ(next(page, "https://shop.example@evil.example/x"), "https://evil.example/x (elsewhere)");
  CHECK_EQ(next(page, "https://@shop.example/x@y"), "https://shop.example/x@y");
}

TEST_CASE("redirect: the fragment is the new one, else the old one") {
  CHECK_EQ(next("https://a.example/x#top", "/y"), "https://a.example/y#top");
  CHECK_EQ(next("https://a.example/x#top", "/y#end"), "https://a.example/y#end");
  CHECK_EQ(next("https://a.example/x#top", "/y#"), "https://a.example/y#");
}

TEST_CASE("redirect: escapes stay as they are, for an address may be signed") {
  CHECK_EQ(next(page, "/%7euser/%2f?sig=%41%2B+"), "https://shop.example/%7euser/%2f?sig=%41%2B+");
}

TEST_CASE("redirect: a full arena is no_room, at each of its two pieces") {
  bool at_the_first = false, at_the_second = false, fits = false;
  for (std::size_t bytes = 0; bytes <= 128; ++bytes) {
    alloc::testing::room_for<128> room;
    alloc::arena arena(std::span(room.bytes).first(alloc::arena::header_bytes + bytes));
    const auto found = uri::follow_redirect(page, "/x", arena);
    if (found) {
      fits = true;
      CHECK_EQ(found->address, "https://shop.example/x");
      continue;
    }
    CHECK(found.error() == redirect_refusal::no_room && !fits);
    (arena.used() == 0 ? at_the_first : at_the_second) = true;
  }
  CHECK(at_the_first && at_the_second && fits);
}
