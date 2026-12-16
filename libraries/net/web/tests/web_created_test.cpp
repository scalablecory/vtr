// web::created (results.hpp): 201 Created with its value as the body and a Location field
// (RFC 9110 15.3.2, 10.2.2) a handler gives at run time, after the prepared 201 head; a
// location holding a byte no URI-reference holds, or no room for the field, is a 500. Over
// HTTP/2: web_h2_test.
#include <cstdint>
#include <string_view>
#include <vtr/http/prepared.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/web/router.hpp>

#include "web_fixture.hpp"

namespace web = vtr::web;
namespace http = vtr::http;
using std::string_view_literals::operator""sv;
using web_test::fixture;

namespace {

// A body type with its own content type (results.hpp's body_writer).
struct csv {
  std::string_view text;
};

} // namespace

template <>
struct vtr::web::body_writer<csv> {
  static constexpr bool enabled = true;
  static void write(http::response& rs, const csv& value) noexcept {
    rs.content_type = "text/csv";
    (void)rs.write(value.text);
  }
};

namespace {

// The location by index: valid ones, then each kind of byte a URI-reference refuses.
constexpr std::string_view locations[] = {"/items/7",
                                          "https://example.com/items/7?x=1#top",
                                          "items/7",
                                          "/a%20b",
                                          "/p-._~!$&'()*+,;=:@?q=/#[f]",
                                          "/items/7\r\nX-A: b",
                                          "/items/7\n",
                                          "/a b",
                                          "/a\x01",
                                          "/caf\xc3\xa9",
                                          "/a%2",
                                          "/a%2g",
                                          "/a%g2",
                                          "/a\"b",
                                          "/a<b>",
                                          "/a\\b"};
constexpr std::size_t valid_locations = 5;

web::created_with<std::string_view> make(std::uint32_t i) {
  return web::created("made"sv, i < std::size(locations) ? locations[i] : ""sv);
}
web::created_with<csv> make_csv(std::uint32_t i) { return web::created(csv{"a,b"}, locations[i]); }
// Adds the response's last free field slots, leaving none for Location.
web::created_with<std::string_view> full(http::response& rs) {
  while (rs.add_field("X-Fill", "1")) {
  }
  return web::created("made"sv, "/items/7"sv);
}
web::created_with<std::string_view> bare() { return web::created("made"sv); }

using api = web::routes<web::post<"/make/{i}", make>, web::post<"/csv/{i}", make_csv>,
                        web::post<"/full", full>, web::post<"/bare", bare>>;

template <std::uint16_t Code>
const char* image_of() {
  return http::prepared_head<web::detail::text_head<Code>>.bytes.data();
}

std::string target(std::string_view base, std::size_t i) {
  return std::string(base) + std::to_string(i);
}

} // namespace

TEST_CASE("web created: a URI-reference location answers 201 with Location and the body") {
  fixture f;
  web::router<api> r;
  for (std::size_t i = 0; i < valid_locations; ++i) {
    const auto a = f.send(r, "POST", target("/make/", i));
    CHECK_EQ(a.status, 201);
    CHECK_EQ(a.body, "made"sv);
    CHECK(a.has_location);
    CHECK_EQ(a.location, locations[i]);
    CHECK(a.head == image_of<201>()); // the status line and Content-Type prepared
  }
}

TEST_CASE("web created: an empty location answers 201 without Location") {
  fixture f;
  web::router<api> r;
  const auto a = f.send(r, "POST", "/bare");
  CHECK_EQ(a.status, 201);
  CHECK_EQ(a.body, "made"sv);
  CHECK(!a.has_location);
}

// RFC 9110 10.2.2: Location = URI-reference. A CR or LF would split the response.
TEST_CASE("web created: a location with a byte no URI holds is a 500 without Location") {
  fixture f;
  web::router<api> r;
  for (std::size_t i = valid_locations; i < std::size(locations); ++i) {
    const auto a = f.send(r, "POST", target("/make/", i));
    CHECK_EQ(a.status, 500);
    CHECK_EQ(a.body, "Internal Server Error\n"sv);
    CHECK(!a.has_location);
    CHECK(a.head == image_of<500>());
  }
}

TEST_CASE("web created: a body type's 500 drops its body and its content type") {
  fixture f;
  web::router<api> r;
  const auto ok = f.send(r, "POST", "/csv/0");
  CHECK_EQ(ok.status, 201);
  CHECK_EQ(ok.content_type, "text/csv"sv);
  CHECK_EQ(ok.location, "/items/7"sv);
  const auto bad = f.send(r, "POST", target("/csv/", valid_locations));
  CHECK_EQ(bad.status, 500);
  CHECK_EQ(bad.body, "Internal Server Error\n"sv);
  CHECK_EQ(bad.content_type, http::default_content_type());
  CHECK(bad.head == image_of<500>());
}

TEST_CASE("web created: no room for Location is a 500, not a 201 without it") {
  fixture f;
  web::router<api> r;
  const auto a = f.send(r, "POST", "/full");
  CHECK_EQ(a.status, 500);
  CHECK(!a.has_location);
}
