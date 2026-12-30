// web::page (page.hpp): what is written for a value at each place, and the page as a handler's
// result: its type, a page that is given up, one that finds no buffer, and its misuse.
#include <cstdint>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vtr/charconv/floating.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/web/page.hpp>
#include <vtr/web/router.hpp>

#include "web_fixture.hpp"

namespace web = vtr::web;
namespace http = vtr::http;
using web_test::fixture;

namespace {

// What `make(page&)` writes.
template <class Make>
std::string html_of(Make make) {
  fixture f;
  vtr::lease buffer = f.pool.try_acquire(http::response::header_room);
  http::response answer(buffer);
  web::page out(answer);
  make(out);
  out.finish();
  const auto bytes = buffer.bytes();
  return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}
struct text {
  std::string_view it;
};
struct flag {
  bool it;
};
template <web::fixed_string Html, class T>
std::string html(const T& values) {
  return html_of([&](web::page& out) { out.add<Html>(values); });
}

} // namespace

TEST_CASE("web: a text in a page is escaped between tags and in quotes") {
  constexpr std::string_view hostile = "<script>alert(\"it's\" && 1)</script>";
  constexpr std::string_view safe =
      "&lt;script&gt;alert(&quot;it&#39;s&quot; &amp;&amp; 1)&lt;/script&gt;";
  CHECK_EQ(html<"<p>{it}</p>">(text{hostile}), "<p>" + std::string(safe) + "</p>");
  CHECK_EQ(html<"<p title=\"{it}\">">(text{hostile}), "<p title=\"" + std::string(safe) + "\">");
  CHECK_EQ(html<"<p data-x='{it}'>">(text{hostile}), "<p data-x='" + std::string(safe) + "'>");
  CHECK_EQ(html<"{it}">(text{""}), "");
  CHECK_EQ(html<"{it}">(text{"&"}), "&amp;");
  CHECK_EQ(html<"{it}">(text{"a&"}), "a&amp;");
  CHECK_EQ(html<"{it}">(text{"&lt;"}), "&amp;lt;");
  // Beyond ASCII, and what is 64 more than an escaped character, stay as they are.
  CHECK_EQ(html<"{it}">(text{"フレームワーク \xa6\xe6|~}fgb"}), "フレームワーク \xa6\xe6|~}fgb");
}

TEST_CASE("web: each of the 256 characters is escaped or not, wherever it stands in a text") {
  const auto one_by_one = [](std::string_view in) {
    std::string out;
    for (const char c : in)
      out += c == '&'    ? "&amp;"
             : c == '<'  ? "&lt;"
             : c == '>'  ? "&gt;"
             : c == '"'  ? "&quot;"
             : c == '\'' ? "&#39;"
             : c == '\r' ? "&#13;"
                         : std::string(1, c);
    return out;
  };
  // Texts are looked at in eights, so more than two of them, with and without a rest.
  for (const char around : {'a', '\0', '\xff', '#'})
    for (std::size_t size = 1; size <= 19; size += 3)
      for (std::size_t at = 0; at < size; ++at)
        for (int byte = 0; byte < 256; ++byte) {
          std::string it(size, around);
          it[at] = static_cast<char>(byte);
          REQUIRE(html<"{it}">(text{it}) == one_by_one(it));
        }
  const std::string many = "<<<<<<<<&&&&&&&&>\"'>\"'>\"'plain, plain & plain>";
  CHECK_EQ(html<"{it}">(text{many}), one_by_one(many));
}

TEST_CASE("web: a text in an address is one word of it") {
  CHECK_EQ(html<"<a href=\"/items/{it}/x\">">(text{"a/b?c=d&e#f"}),
           "<a href=\"/items/a%2Fb%3Fc%3Dd%26e%23f/x\">");
  CHECK_EQ(html<"<a href=\"?q={it}\">">(text{"50% & \"more\" + 'x'"}),
           "<a href=\"?q=50%25%20%26%20%22more%22%20%2B%20%27x%27\">");
  CHECK_EQ(html<"<a href=\"#{it}\">">(text{"\xc3\xa4<>\\\n"}), "<a href=\"#%C3%A4%3C%3E%5C%0A\">");
  CHECK_EQ(html<"<a href=\"?q={it}\">">(text{"azAZ09-._~"}), "<a href=\"?q=azAZ09-._~\">");
  CHECK_EQ(html<"<a href=\"?q={it}\">">(text{"@[`{/:"}), "<a href=\"?q=%40%5B%60%7B%2F%3A\">");
}

TEST_CASE("web: a word that would lead to another folder or site is the folder itself") {
  for (const std::string_view it : {"", ".", ".."}) {
    CHECK_EQ(html<"<a href=\"/items/{it}\">">(text{it}), "<a href=\"/items/.\">");
    CHECK_EQ(html<"<a href=\"/{it}/evil.example\">">(text{it}), "<a href=\"/./evil.example\">");
  }
  CHECK_EQ(html<"<a href=\"/items/{it}\">">(text{"..."}), "<a href=\"/items/...\">");
  CHECK_EQ(html<"<a href=\"/items/{it}\">">(text{"%2e%2e"}), "<a href=\"/items/%252e%252e\">");
  // In a query it is a word like any other.
  CHECK_EQ(html<"<a href=\"?q={it}\">">(text{".."}), "<a href=\"?q=..\">");
  CHECK_EQ(html<"<a href=\"?q={it}\">">(text{""}), "<a href=\"?q=\">");
}

TEST_CASE("web: a letter goes to one mailbox, and a call to one number") {
  constexpr auto mail = [](std::string_view it) {
    return html<"<a href=\"mailto:{it}?subject=a\">">(text{it});
  };
  CHECK_EQ(mail("ann@shop.example"), "<a href=\"mailto:ann@shop.example?subject=a\">");
  CHECK_EQ(mail("a+b%\"'@x.example"), "<a href=\"mailto:a%2Bb%25%22%27@x.example?subject=a\">");
  CHECK_EQ(html<"<a href=\"mailto:{it}@shop.example\">">(text{"ann"}),
           "<a href=\"mailto:ann@shop.example\">");
  // Where the program has written the '@', a value has none.
  CHECK_EQ(html<"<a href=\"mailto:{it}@shop.example\">">(text{"ann@evil.example"}),
           "<a href=\"mailto:@shop.example\">");
  CHECK_EQ(html<"<a href=\"mailto:ann@{it}?subject={it}\">">(text{"x@y"}),
           "<a href=\"mailto:ann@?subject=x%40y\">");
  CHECK_EQ(html<"<a href=\"mailto:bob@shop.example,{it}\">">(text{"ann@x.example"}),
           "<a href=\"mailto:bob@shop.example,ann@x.example\">");
  for (const std::string_view it : {"", "a@b,c@d", "a@b;c", "a,b", "a?bcc=c@d", "a@b&cc=c", "a@b@c",
                                    "A <a@b>", "a>", "a\nb@c", "a\rb@c"})
    CHECK_EQ(mail(it), "<a href=\"mailto:?subject=a\">");
  constexpr auto call = [](std::string_view it) { return html<"<a href=\"tel:{it}\">">(text{it}); };
  CHECK_EQ(call("+49 (30) 123-45.6 "), "<a href=\"tel:+49(30)123-45.6\">");
  for (const std::string_view it :
       {"", "*#06#", "1#", "1*", "1;ext=2", "12 ext 3", "1%2A", "1\n", "a"})
    CHECK_EQ(call(it), "<a href=\"tel:\">");
  struct numbered {
    std::uint64_t it;
  };
  CHECK_EQ(html<"<a href=\"tel:{it}\">">(numbered{112}), "<a href=\"tel:112\">");
}

TEST_CASE("web: a color of a drawing asks for no address") {
  constexpr auto fill = [](std::string_view it) { return html<"<rect fill=\"{it}\"/>">(text{it}); };
  for (const std::string_view it :
       {"", "red", "#ff0000", "currentColor", "rgb(1, 2, 3)", "RGBA(1 2 3 / 50%)",
        "a rgb(1) hsl(2)", "hsla(1)", "hwb(1)", "lab(1)", "lch(1)", "oklab(1)", "oklch(1)",
        "color(srgb 1 0 0)"})
    CHECK_EQ(fill(it), "<rect fill=\"" + std::string(it) + "\"/>");
  for (const std::string_view it :
       {"url(http://evil.example/x#a)", "URL(#a)", "red url(//a#b)", "rgb(1) url(x)", "u\\72l(x)",
        "image-set('x')", "rgb(url(x))", "(x)", "rgb (1)", "argb(1)", "rgb(1)url(x)", "src(\"x\")",
        "/**/rgb(1)", "\turl(x)"})
    CHECK_EQ(fill(it), "<rect fill=\"none\"/>");
  CHECK_EQ(html<"<rect mask='url(#{it})'/>">(text{"m\"1"}), "<rect mask='url(#m&quot;1)'/>");
  CHECK_EQ(html<"<rect mask='url(#{it})'/>">(text{"a) url(//x#b"}), "<rect mask='url(#none)'/>");
}

TEST_CASE("web: a whole number is its digits at every place") {
  struct numbers {
    std::int64_t low = std::numeric_limits<std::int64_t>::min();
    std::uint64_t high = std::numeric_limits<std::uint64_t>::max();
    std::int8_t small = -128;
    std::uint8_t byte = 200;
    std::int32_t none = 0;
  };
  CHECK_EQ(html<"{low} {high} {small} {byte} {none}">(numbers{}),
           "-9223372036854775808 18446744073709551615 -128 200 0");
  CHECK_EQ(html<"<a href=\"/{small}/x{byte}?{none}\" id=\"i{none}\">">(numbers{}),
           "<a href=\"/-128/x200?0\" id=\"i0\">");
}

TEST_CASE("web: a page shows what becomes a text, a character among them") {
  struct mixed {
    std::string owned = "a<b";
    const char* literal = "c>d";
    char one = '&';
    vtr::charconv::text<vtr::charconv::max_fixed_text> price = vtr::charconv::fixed(4.5, 2);
  };
  CHECK_EQ(html<"{owned} {literal} {one} {price}">(mixed{}), "a&lt;b c&gt;d &amp; 4.50");
  CHECK_EQ(html<"<a href=\"/{one}\">">(mixed{}), "<a href=\"/%26\">");
}

TEST_CASE("web: a bool puts an attribute there or leaves it out") {
  constexpr auto row = [](bool it) {
    return html<"<input type=\"checkbox\" checked=\"{it}\" name=\"a\">">(flag{it});
  };
  CHECK_EQ(row(true), "<input type=\"checkbox\" checked=\"\" name=\"a\">");
  CHECK_EQ(row(false), "<input type=\"checkbox\"  name=\"a\">");
  // The end of the tag does not become a part of what is before one that is not there.
  CHECK_EQ(html<"<input value=x checked=\"{it}\"/>">(flag{false}), "<input value=x />");
  struct two {
    bool on, off;
  };
  CHECK_EQ(html<"<input disabled='{off}' required='{on}'>">(two{true, false}),
           "<input  required=\"\">");
  CHECK_EQ(html<"<input disabled='{on}' required='{off}'>">(two{true, false}),
           "<input disabled=\"\" >");
  CHECK_EQ(html<"<b aria-hidden=\"{on}\" data-x='is {off}'>">(two{true, false}),
           "<b aria-hidden=\"true\" data-x='is false'>");
}

TEST_CASE("web: a name may stand more than once, in any order, and not all of a struct") {
  struct row {
    int id;
    std::string_view name;
    void* unseen;
  };
  CHECK_EQ(html<"<li id=\"r{id}\">{name}, {id}, {name}</li>">(row{7, "x", nullptr}),
           "<li id=\"r7\">x, 7, x</li>");
}

TEST_CASE("web: a page is made from pieces, loops and a layout") {
  constexpr auto layout = [](web::page& out, std::string_view title, auto inside) {
    out.add<"<title>{it}</title><body>">(text{title});
    inside(out);
    out.add<"</body>">();
  };
  CHECK_EQ(html_of([&](web::page& out) {
             layout(out, "A & B", [](web::page& in) {
               for (int i = 1; i != 4; ++i) {
                 struct row {
                   int i;
                 };
                 in.add<"<i>{i}</i>">(row{i});
               }
             });
           }),
           "<title>A &amp; B</title><body><i>1</i><i>2</i><i>3</i></body>");
}

namespace {

web::page greets(std::string_view name, http::response& answer) {
  web::page out(answer);
  out.add<"<p>Hello, {it}</p>">(text{name});
  return out;
}
web::page not_there(http::response& answer) {
  answer.status = 404;
  web::page out(answer);
  out.add<"<p>There is no such page.</p>">();
  return out;
}
web::result<web::page, web::not_found_t> begins(std::uint32_t id, http::response& answer) {
  web::page out(answer);
  out.add<"<p>Item</p>">();
  if (id == 0)
    return web::not_found();
  return out;
}
web::created_with<web::page> makes(http::response& answer) {
  web::page out(answer);
  out.add<"<p>Made</p>">();
  return web::created(std::move(out), "/items/7");
}
// More than the one buffer of the fixture's response holds, then a little that would fit.
web::page fills(std::uint32_t rows, http::response& answer) {
  web::page out(answer);
  for (std::uint32_t i = 0; i < rows; ++i)
    out.add<"<p>0123456789012345678901234567890123456789012345678901234567890123456789</p>">();
  out.add<"!">();
  return out;
}

// An error page while another has begun: as every author writes it, before or behind a piece.
web::page looks_up(std::uint32_t id, http::response& answer) {
  web::page out(answer);
  if (id == 0)
    return not_there(answer);
  out.add<"<p>There is no such page.</p>">(); // as many characters as the other has
  if (id == 1)
    return not_there(answer);
  if (id == 2) {
    web::page other = not_there(answer);
    out.add<"<p>more</p>">();
    return other;
  }
  { // one that is made and not used takes the first one with it
    const web::page other = not_there(answer);
  }
  return out;
}
// A body by hand while a page has begun that has written nothing.
void by_hand(http::response& answer) {
  web::page out(answer);
  (void)answer.write("by hand");
}

using api = web::routes<web::get<"/hello/{name}", greets>, web::get<"/none", not_there>,
                        web::get<"/items/{id}", begins>, web::post<"/items", makes>,
                        web::get<"/rows/{rows}", fills>, web::get<"/found/{id}", looks_up>,
                        web::get<"/hand", by_hand>>;

} // namespace

TEST_CASE("web: a page is a handler's result, as HTML in UTF-8") {
  fixture f;
  web::router<api> r;
  const auto a = f.send(r, "GET", "/hello/a%3Cb");
  CHECK_EQ(a.status, 200);
  CHECK_EQ(a.content_type, "text/html; charset=utf-8");
  CHECK_EQ(a.body, "<p>Hello, a&lt;b</p>");
  const auto none = f.send(r, "GET", "/none");
  CHECK_EQ(none.status, 404);
  CHECK_EQ(none.content_type, "text/html; charset=utf-8");
  CHECK_EQ(none.body, "<p>There is no such page.</p>");
  const auto made = f.send(r, "POST", "/items");
  CHECK_EQ(made.status, 201);
  CHECK_EQ(made.location, "/items/7");
  CHECK_EQ(made.content_type, "text/html; charset=utf-8");
  CHECK_EQ(made.body, "<p>Made</p>");
}

TEST_CASE("web: a page that is begun and not returned is not in the answer") {
  fixture f;
  web::router<api> r;
  CHECK_EQ(f.send(r, "GET", "/items/7").body, "<p>Item</p>");
  const auto a = f.send(r, "GET", "/items/0");
  CHECK_EQ(a.status, 404);
  CHECK_EQ(a.content_type, http::default_content_type());
  CHECK_EQ(a.body, "Not Found\n");
}

TEST_CASE("web: the page that begins last has the answer, and one before it writes nothing") {
  fixture f;
  web::router<api> r;
  for (const std::string_view path : {"/found/0", "/found/1", "/found/2"}) {
    const auto a = f.send(r, "GET", path);
    CHECK_EQ(a.status, 404);
    CHECK_EQ(a.content_type, "text/html; charset=utf-8");
    CHECK_EQ(a.body, "<p>There is no such page.</p>");
  }
  const auto lost = f.send(r, "GET", "/found/3");
  CHECK_EQ(lost.status, 500);
  CHECK(!lost.body.contains("<p>"));
  CHECK_EQ(f.send(r, "GET", "/hand").body, "by hand");
}

TEST_CASE("web: a page that finds no buffer is a 500 and not cut off") {
  fixture f;
  web::router<api> r;
  const auto fits = f.send(r, "GET", "/rows/19");
  CHECK_EQ(fits.status, 200);
  CHECK_EQ(fits.body.size(), 19u * 77 + 1);
  const auto a = f.send(r, "GET", "/rows/20");
  CHECK_EQ(a.status, 500);
  CHECK(!a.body.contains("0123") && !a.body.contains("!"));
}

TEST_CASE("web: an ended page takes no piece") {
  const auto during = [](auto act) {
    return vtr::testing::panics_with([act] {
      fixture f;
      vtr::lease buffer = f.pool.try_acquire(http::response::header_room);
      http::response answer(buffer);
      act(answer);
    });
  };
  constexpr std::string_view ended = "web::page: this page was moved away or is finished";
  const auto [moved, moved_why] = during([](http::response& answer) {
    web::page one(answer);
    const web::page two = std::move(one);
    one.add<"x">(); // NOLINT(bugprone-use-after-move)
  });
  CHECK(moved);
  CHECK(moved_why.contains(ended));
  const auto [twice, twice_why] = during([](http::response& answer) {
    const web::page one(answer);
    one.finish();
    one.finish();
  });
  CHECK(twice);
  CHECK(twice_why.contains(ended));
}
