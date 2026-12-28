// Addresses put together from any text (encode.hpp, text.hpp) and what is wrong with one
// (mistake.hpp).
#include <array>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/arena/arena.hpp>
#include <vtr/arena/testing/room.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/uri/text.hpp>

using namespace vtr;
using vtr::alloc::testing::room_for;
using std::string_view_literals::operator""sv;

namespace {

std::string every_byte() {
  std::string out;
  for (int c = 0; c < 256; ++c)
    out += static_cast<char>(c);
  return out;
}

// The code that `call` throws as malformed_data, or false when it does not.
template <class Call>
bool refuses(Call call) {
  try {
    call();
  } catch (const vtr::malformed_data& e) {
    return e.is(vtr::errc::malformed);
  }
  return false;
}

std::string (*volatile set_query)(std::string_view,
                                  std::initializer_list<uri::parameter>) = uri::with_query;
std::string (*volatile add_path)(std::string_view,
                                 std::initializer_list<std::string_view>) = uri::with_path;
std::string (*volatile set_host)(std::string_view, std::string_view) = uri::with_host;
uri::site (*volatile make_site)(std::string_view) = [](std::string_view address) {
  return uri::site(address);
};

} // namespace

TEST_CASE("uri-text: encoding leaves the unreserved characters alone") {
  const std::string all = every_byte();
  const std::string out = uri::encode(all);
  CHECK_EQ(out.size(), 66u + 3u * (256 - 66));
  CHECK(out.starts_with("%00%01"));
  CHECK(out.ends_with("%FE%FF"));
  for (const std::string_view kept :
       {"-.", "0123456789", "ABCDEFGHIJKLMNOPQRSTUVWXYZ", "_", "abcdefghijklmnopqrstuvwxyz", "~"})
    CHECK(out.find(kept) != std::string::npos);
  CHECK(uri::decode(out) == all);
  CHECK(uri::decode(out, uri::plus::space) == all); // so it is right for both readers
  CHECK_EQ(uri::encode("J\xc3\xbcrgen M/2"), "J%C3%BCrgen%20M%2F2"sv);
}

TEST_CASE("uri-text: a form's encoding is a browser's") {
  // The application/x-www-form-urlencoded percent-encode set, WHATWG URL standard 1.3.
  CHECK_EQ(uri::encode("a b*-._~+&=\xe2\x82\xac", uri::plus::space),
           "a+b*-._%7E%2B%26%3D%E2%82%AC"sv);
  const std::string all = every_byte();
  const std::string out = uri::encode(all, uri::plus::space);
  CHECK_EQ(out.size(), 67u + 3u * (256 - 67)); // the letters, the digits, "*-._" and the space
  CHECK(uri::decode(out, uri::plus::space) == all);
}

TEST_CASE("uri-text: encoding into an arena copies only what needs it") {
  room_for<16> room;
  alloc::arena arena(room.bytes);
  const std::string_view plain = "plain-text";
  const auto same = uri::encode(plain, arena);
  REQUIRE(same.has_value());
  CHECK(same->data() == plain.data());
  CHECK_EQ(arena.used(), 0u);
  const auto spaced = uri::encode("a b", arena, uri::plus::space);
  REQUIRE(spaced.has_value());
  CHECK_EQ(*spaced, "a+b"sv);
  const auto full = uri::encode("\x01\x02\x03\x04\x05\x06", arena);
  REQUIRE(!full.has_value());
  CHECK(full.error() == uri::outcome::no_room);
  std::array<char, 5> exact{};
  CHECK_EQ(uri::encoded_size("a/b"), 5u);
  CHECK_EQ(uri::encode_into("a/b", exact), 5u);
  CHECK_EQ(std::string_view(exact.data(), 5), "a%2Fb"sv);
}

TEST_CASE("uri-text: with_query sets parameters and leaves the rest") {
  CHECK_EQ(uri::with_query("https://a/login", {{"next", "/find?q=fish&x=1"}}),
           "https://a/login?next=%2Ffind%3Fq%3Dfish%26x%3D1"sv);
  CHECK_EQ(uri::with_query("/a?x=1&page=2&y=%7e&flag#top", {{"page", "3"}}),
           "/a?x=1&y=%7e&flag&page=3#top"sv);
  CHECK_EQ(uri::with_query("/a?p%61ge=2&page&page=", {{"page", "3"}}), "/a?page=3"sv);
  CHECK_EQ(uri::with_query("/a?a+b=1&a%2Bb=2", {{"a b", ""}}), "/a?a%2Bb=2&a%20b="sv);
  CHECK_EQ(uri::with_query("/a", {{"t", "x"}, {"t", "y"}}), "/a?t=x&t=y"sv);
  CHECK_EQ(uri::with_query("/a?x=1", {}), "/a?x=1"sv);
  CHECK_EQ(uri::with_query("/a?", {}), "/a"sv);
  CHECK_EQ(uri::with_query("//h", {{"a", "1"}}), "//h?a=1"sv);
  CHECK_EQ(uri::with_query("", {{"a", "1"}}), "?a=1"sv);
  CHECK(refuses([] { (void)set_query("/a b", {{"a", "1"}}); }));
}

TEST_CASE("uri-text: with_path keeps one name one step") {
  CHECK_EQ(uri::with_path("https://a/files", {"J\xc3\xbcrgen", "50% off.pdf"}),
           "https://a/files/J%C3%BCrgen/50%25%20off.pdf"sv);
  CHECK_EQ(uri::with_path("https://a", {"../b"}), "https://a/..%2Fb"sv);
  CHECK_EQ(uri::with_path("https://a/", {"b"}), "https://a/b"sv);
  CHECK_EQ(uri::with_path("https://a/x?q#p", {"b"}), "https://a/x/b?q#p"sv);
  CHECK_EQ(uri::with_path("", {"a:b"}), "a%3Ab"sv); // no scheme by accident
  CHECK_EQ(uri::with_path("/a", {"..."}), "/a/..."sv);
  for (const std::string_view name : {"", ".", ".."}) {
    bool refused = false; // as another kind than an address that is none
    try {
      (void)add_path("https://a/", {name});
    } catch (const vtr::invalid_argument& e) {
      refused = e.is(vtr::errc::invalid_argument);
    }
    CHECK(refused);
  }
  CHECK(refuses([] { (void)add_path("https://a b/", {"c"}); }));
}

TEST_CASE("uri-text: a site is refused at once where no link could stay on it") {
  using enum uri::site_error;
  struct wanted {
    std::string_view address;
    uri::site_error why;
  };
  for (const wanted& w : {wanted{"https://shop example/", malformed},
                          {"https://shop.example/\n", malformed},
                          {"", no_scheme},
                          {"shop.example", no_scheme},
                          {"//shop.example/", no_scheme},
                          {"htps://shop.example/", no_scheme},
                          {"localhost:8080/", no_scheme},
                          {"mailto:ann@shop.example", no_scheme},
                          {"https:/shop.example/", no_server},
                          {"https:shop.example/", no_server},
                          {"https:///shop.example/", no_server},
                          {"https://:443/", no_server},
                          {"https://ann:pw@shop.example/", has_name},
                          {"https://@shop.example/", has_name},
                          {"https://shop.example:65536/", bad_port}}) {
    bool right = false;
    try {
      (void)make_site(w.address);
    } catch (const vtr::invalid_argument& e) {
      right = e.is(w.why) && std::string_view(e.what()).starts_with("the site's address");
    }
    CHECK(right);
    CHECK(!uri::resolve_same_origin(w.address, "/")); // the refusal that said nothing
  }
}

TEST_CASE("uri-text: a site keeps the links that stay on it") {
  const uri::site home("HTTPS://Shop.example:443/a/b?x#place");
  CHECK_EQ(home.address(), "https://shop.example/a/b?x"sv);
  CHECK(home.within("/cart?y") == "https://shop.example/cart?y");
  CHECK(home.within("c#d") == "https://shop.example/a/c#d");
  CHECK(home.within("") == "https://shop.example/a/b?x");
  for (const std::string_view link : {"//evil.example", "http://shop.example/", "/\\evil.example",
                                      "https:evil.example", "//ann@shop.example/", "a b"})
    CHECK(!home.within(link));
  CHECK_EQ(uri::site("http://[::1]:65535").address(), "http://[::1]:65535/"sv);
}

TEST_CASE("uri-text: with_host leaves the old server's port, name and password behind") {
  CHECK_EQ(uri::with_host("https://ann:pw@shop.example:8443/a%2fb.png?v=3#x", "cdn.example"),
           "https://cdn.example/a%2fb.png?v=3#x"sv);
  CHECK_EQ(uri::with_host("//shop.example", "[::1]:8080"), "//[::1]:8080"sv);
  // Nothing there to exchange, so the result would be another kind of address.
  for (const std::string_view address : {"/logo.png", "logo.png", "mailto:a@b.example", "",
                                         "https:/a.example/", "file:///etc", "https://a b/"}) {
    bool refused = false;
    try {
      (void)set_host(address, "cdn.example");
    } catch (const vtr::malformed_data& e) {
      refused = e.is(vtr::errc::malformed);
    }
    CHECK(refused);
  }
  for (const std::string_view host :
       {"", ":80", "ann@cdn.example", "cdn.example/", "cdn.example?x", "cdn.example#x", "::1",
        "cdn example", "cdn.example:65536", "cdn.example:8x", "https://cdn.example"}) {
    bool refused = false;
    try {
      (void)set_host("https://shop.example/", host);
    } catch (const vtr::invalid_argument& e) {
      refused = e.is(vtr::errc::invalid_argument);
    }
    CHECK(refused);
  }
}

TEST_CASE("uri-text: without_fragment looks at any text") {
  const std::string_view link = "/a?b#c#d";
  CHECK_EQ(uri::without_fragment(link), "/a?b"sv);
  CHECK(uri::without_fragment(link).data() == link.data());
  CHECK_EQ(uri::without_fragment("#top"), ""sv);
  CHECK_EQ(uri::without_fragment("/a?b"), "/a?b"sv);
  CHECK_EQ(uri::without_fragment(""), ""sv);
}

TEST_CASE("uri-text: parameters and names that only the running program knows") {
  std::vector<uri::parameter> ticked;
  CHECK_EQ(uri::with_query("/find?tag=old&x=1", ticked), "/find?tag=old&x=1"sv);
  for (const std::string_view tag : {"red", "a&b"})
    ticked.push_back({"tag", tag});
  CHECK_EQ(uri::with_query("/find?tag=old&x=1", ticked), "/find?x=1&tag=red&tag=a%26b"sv);
  const std::vector<std::string_view> steps = {"a", "b/c"};
  CHECK_EQ(uri::with_path("/x", steps), "/x/a/b%2Fc"sv);
}

TEST_CASE("uri-text: the string forms agree with the arena's") {
  CHECK(uri::normalize("HTTP://A:80/b/../%7e") == "http://a/~");
  CHECK(!uri::normalize("a b"));
  CHECK(uri::resolve("http://a/b/c", "../d?x") == "http://a/d?x");
  CHECK(!uri::resolve("/b", "c"));
  CHECK(!uri::resolve("http://a", "c d"));
  CHECK(uri::normalize(".//b") == ".//b");
  CHECK(uri::normalize("x:/.//b") == "x:/.//b"); // longer while it is made
  CHECK(uri::resolve_same_origin("https://a.example/x/", "../b?c") == "https://a.example/b?c");
  CHECK(!uri::resolve_same_origin("https://a.example/", "//b.example/"));
  CHECK(!uri::resolve_same_origin("https://a.example/", "https://ann@a.example/"));
  CHECK(!uri::resolve_same_origin("https://a.example/", "a b"));
}

TEST_CASE("uri-text: a form's values") {
  const uri::form sent("user=J%C3%BCrgen+M&empty=&flag&bad=%4&user=second");
  CHECK(sent.text("user") == "J\xc3\xbcrgen M");
  CHECK(sent.text("empty") == "");
  CHECK(sent.text("flag") == "");
  CHECK(!sent.text("bad"));
  CHECK(!sent.text("none"));
  CHECK(sent.find("bad").has_value()); // there, but no text
}

TEST_CASE("uri-text: the place of a mistake") {
  struct wanted {
    std::string_view text;
    uri::fault what;
    std::size_t offset;
  };
  using enum uri::fault;
  for (const wanted& w : {
           wanted{"a b", character, 1},
           {"/%4g", escape, 1},
           {"/%4", escape, 1},
           {"/%", escape, 1},
           {"/a#b#c", character, 4},
           {"/a?b c", character, 4},
           {"/a#b c", character, 4},
           {":a", scheme, 0},
           {"1a:b", scheme, 0},
           {"a_b:c", scheme, 1},
           {"http://a:8x/", port, 10},
           {"http://a:80:1", port, 11},
           {"http://a\\b", character, 8},
           {"http://a b@c", character, 8},
           {"http://a@b@c", character, 10},
           {"http://[::1", ip, 7},
           {"http://[::g]/", ip, 7},
           {"http://u@[1]:80", ip, 9},
           {"http://[::1]x", character, 12},
           {"http://a%4/", escape, 8},
           {"http://a%/bc", escape, 8}, // the authority ends before the digits
           {"/\xc3\xbc", character, 1},
       }) {
    CHECK(!uri::parse(w.text));
    const auto got = uri::find_mistake(w.text);
    REQUIRE(got.has_value());
    CHECK(*got == uri::mistake{w.what, w.offset});
  }
  for (const std::string_view good : {"", "http://u:p@[::1]:80/a?b?c#d/?", "a/b:c", "//h", "x:"})
    CHECK(!uri::find_mistake(good));
  for (const auto what : {character, escape, scheme, ip, port})
    CHECK(std::string_view(uri::describe(what)).size() > 10);
}

TEST_CASE("uri-text: explain says what a person can look for") {
  CHECK_EQ(uri::explain("https://example.com/my report.pdf"),
           "a space after https://example.com/my"sv);
  CHECK_EQ(uri::explain(" /a"), "a space at the start"sv);
  CHECK_EQ(uri::explain("/a\tb"), "a tab after /a"sv);
  CHECK_EQ(uri::explain("/a\n"), "a line break after /a"sv);
  CHECK_EQ(uri::explain("/a\x1b[2J"), "a control character after /a"sv);
  CHECK_EQ(uri::explain("/caf\xc3\xa9"), "a letter outside ASCII after /caf"sv);
  CHECK_EQ(uri::explain("/a\\b"), "a \\ after /a"sv);
  CHECK_EQ(uri::explain("http://a:8x"), "a port that is no number after http://a:8"sv);
  CHECK_EQ(uri::explain("/a"), "nothing"sv);
  const std::string text = uri::explain("/" + std::string(100, 'x') + " ");
  CHECK_EQ(text, "a space after ..." + std::string(40, 'x'));
}

TEST_CASE("uri-text: explain repeats no name and no password") {
  // The mistake behind them, inside them, and passwords that no parser finds the end of.
  for (const std::string_view link : {"https://ann:s3cret@example.com/a b",
                                      "https://ann:s3cret@exa mple.com/",
                                      "https://ann:s3cret@example.com:8x/",
                                      "https://ann:s3cret@[::g]/",
                                      "https://ann:s3cret@example.com/%zz",
                                      "https://ann:s3cret here@example.com/",
                                      "https://ann :s3cret@example.com/",
                                      "https://ann:s3cret%@example.com/",
                                      "https://ann:s3cret/x@example.com/",
                                      "https://ann:s3cret?x@example.com/ y",
                                      "https://ann:s3cret#x@example.com/ #y",
                                      "https://ann:s3cret@x@example.com/",
                                      "//ann:s3cret@example.com/a b",
                                      "ann:s3cret@example.com/a b",
                                      "ann :s3cret@example.com",
                                      "1https://ann:s3cret@example.com/",
                                      "https:// ann:s3cret@example.com/",
                                      "https://ann:p@s3cret@example.com/",
                                      "https:/ann:s3cret@example.com/a b",
                                      "s3cret//ann@example.com/ y", // "//" starts nothing here
                                      "https://ann:s3cret@example.com/a@b c"}) {
    CHECK(!uri::parse(link));
    const std::string text = uri::explain(link);
    CHECK(text != "nothing");
    CHECK(text.find("ann") == std::string::npos);
    CHECK(text.find("s3") == std::string::npos);
    CHECK(text.find("cret") == std::string::npos);
  }
  CHECK_EQ(uri::explain("https://ann:pw@example.com/a b"),
           "a space after https://***@example.com/a"sv);
  CHECK_EQ(uri::explain("https://ann:p w@example.com/"),
           "a character that no address has there after https://***"sv);
}
