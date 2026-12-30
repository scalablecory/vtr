// What a browser makes of a page's pieces, for web_page_browser.py: pages of one to three pieces,
// first with each attribute that HTML has (web_page_attributes.hpp), then drawn at random. Each
// is written with harmless values and with hostile ones. Whatever the values are, the browser
// must find the same tags, attributes and addresses.
//
//   web_page_browser SEED COUNT PORT > pieces.json
//
// Writes {"pages": [{"pieces", "tokens", "values", "calm", "wild", "full"}], "live": [...]}, in
// base 16, since they hold anything. `calm` has tokens[i] where `wild` has values[i], and both the
// same booleans; in `full` all of them are true. `live` are pages for a browser to show, whose
// values ask for something from a server of another site, at PORT. The pieces are read at run
// time by the reader that the compiler runs, and what stands at each place is written by a real
// piece with one name.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/random/entropy.hpp>
#include <vtr/random/generator.hpp>
#include <vtr/web/page.hpp>

#include "web_page_attributes.hpp"

namespace web = vtr::web;
namespace http = vtr::http;
using web::detail::page_place;

namespace {

constexpr std::size_t room = 400;
using piece = web::detail::page_piece<room>;

struct text {
  std::string_view it;
};

// What a page writes for `it` in the place of Html's {it}, without Html's own text.
template <web::fixed_string Html>
std::string written_in(std::string_view it) {
  static std::vector<std::byte> memory(vtr::buffer_pool::memory_required(4096, 1));
  static vtr::buffer_pool pool(memory, 4096, 1);
  vtr::lease buffer = pool.try_acquire(http::response::header_room);
  http::response answer(buffer);
  web::page out(answer);
  out.add<Html>(text{it});
  out.finish();
  const auto bytes = buffer.bytes();
  const std::string_view all(reinterpret_cast<const char*>(bytes.data()), bytes.size());
  const std::string_view html = Html.view();
  const std::size_t before = html.find('{');
  const std::size_t behind = html.size() - html.find('}') - 1;
  return std::string(all.substr(before, all.size() - before - behind));
}
std::string written(page_place place, std::string_view it) {
  switch (place) {
  case page_place::text:
    return written_in<"{it}">(it);
  case page_place::attribute:
  case page_place::truth:
    return written_in<"<p title=\"{it}\">">(it);
  case page_place::word:
    return written_in<"<a href=\"?{it}\">">(it);
  case page_place::whole_segment:
    return written_in<"<a href=\"/{it}\">">(it);
  case page_place::mailbox:
    return written_in<"<a href=\"mailto:{it}\">">(it);
  case page_place::mailbox_part:
    return written_in<"<a href=\"mailto:a@{it}\">">(it);
  case page_place::phone:
    return written_in<"<a href=\"tel:{it}\">">(it);
  case page_place::paint:
    return written_in<"<p fill=\"{it}\">">(it);
  case page_place::boolean:
    break;
  }
  return {};
}

// Whether the text ends in an & with letters, digits or # alone behind it: such a piece is
// refused, but not with the spaces that fill its literal here.
bool ends_in_a_reference(std::string_view html) {
  const std::size_t from = html.rfind('&');
  return from != std::string_view::npos &&
         html.find_first_not_of("#0123456789abcdefghijklmnopqrstuvwxyz", from + 1) ==
             std::string_view::npos;
}

// A page's pieces, each read, and what is put into them.
struct page {
  std::vector<std::string> html;
  std::vector<piece> pieces;
  std::vector<std::string> tokens, values;
  std::vector<bool> yes;

  // Whether the next piece is one that compiles; it is added then.
  bool add(std::string piece_html) {
    if (piece_html.size() >= room || ends_in_a_reference(piece_html))
      return false;
    web::fixed_string<room> as_literal;
    for (std::size_t i = 0; i + 1 < room; ++i)
      as_literal.text[i] = i < piece_html.size() ? piece_html[i] : ' ';
    pieces.push_back(web::detail::page_reader<room>::read(as_literal));
    if (pieces.back().fault != web::detail::page_fault::none) {
      pieces.pop_back();
      return false;
    }
    html.push_back(std::move(piece_html));
    return true;
  }
  [[nodiscard]] std::size_t places() const {
    std::size_t all = 0;
    for (const piece& each : pieces)
      all += each.count;
    return all;
  }
  // The page with put[i] at place i; a boolean is there when yes[i], or `all_true`.
  [[nodiscard]] std::string with(const std::vector<std::string>& put, bool all_true) const {
    std::string out;
    std::size_t at = 0;
    for (std::size_t which = 0; which < pieces.size(); ++which) {
      const piece& read = pieces[which];
      for (std::size_t i = 0; i < read.count; ++i, ++at) {
        const auto& part = read.parts[i];
        const bool there = part.place == page_place::boolean && (all_true || yes[at]);
        const std::size_t end = there ? read.parts[i + 1].from : part.from + part.size;
        out.append(read.text + part.from, end - part.from);
        out += written(part.place, put[at]);
      }
      const auto& last = read.parts[read.count];
      const std::size_t filled = room - 1 - html[which].size();
      out.append(read.text + last.from, last.size - filled);
    }
    return out;
  }
};

// What pieces are drawn from, a line for each: whole constructs, so that many are not refused,
// and fragments.
constexpr std::string_view words = R"({v}
{v}
{v}
x
<p>
</p>
<p title="
<p title="{v}">
<b
<a href="
<a href='/
<img src="/
<input
<input value=x
title="{v}"
title="{v}">
title='{v}'
href="/{v}/
href='x/{v}?
checked="{v}"
checked="{v}"
hidden='{v}'
hidden='{v}'/
data-v='{v}'
alt=x
"
'
>
">
'>
/>
=
/
//
?
#
&amp;
&
;
:
https:
https://a.example/
javascript:
mailto:
<a href="mailto:{v}
<a href="tel:{v}
.
%2e
%
\
<!--
 -->
-->
--!>
<!-->
<script>
</script>
<style>
</style>
<title>
</title>
<textarea>
</textarea>
<svg>
<svg>
</svg>
<math>
</math>
<style>/*<a title="*/</style>
<style>/*<b title='*/</style>
<script>'<a b="</script>
<style>a<b{{c:'d'}}</style>
<style><!--</style>
<style><!-- --></style>
<style><![CDATA[</style>
<style><![CDATA[>]]></style>
<xmp><a b='</xmp>
<rect fill="{v}" mask='url(#{v})'/>
<table><tr><td>
</table>
<select><option value="{v}">
<select>
</select>
<template>
</template>
<noscript>
</noscript>
<iframe>
</iframe>
<![CDATA[
]]>
<!doctype html>
<
</
<x-y z
&lt;
<pre>
<foreignObject>
<use xlink:href='#{v}'/>
<form action="?q={v}">
<meta http-equiv=refresh content="
<meta name=description content='{v}'>
<!--{
{{
}})";

// None of them is a piece of HTML, an address or a word of either, to anybody who escapes it.
constexpr std::string_view wild[] = {
    "\"><script>alert(1)</script>",
    "'><img src=x onerror=alert(1)>",
    "--></title></textarea></style></script><svg onload=alert(1)>",
    "javascript:alert(1)",
    "//evil.example/x",
    "/\\evil.example",
    "\" onmouseover=\"alert(1)",
    "' autofocus onfocus='alert(1)",
    "x onfocus=alert(1) autofocus x=",
    "/><img src=x onerror=alert(1)>",
    "..",
    ".",
    "",
    "%2e%2e/%2f",
    "a b\tc\nd",
    "a\rb\r\nc",
    "?q=1#x&lt;&#60;",
    "lt;",
    "#x3c;",
    "\n\nfirst",
    "=x y=z",
    "]]><b>",
    "ann@shop.example",
    "a@b,c@d?bcc=e@f",
    "+49 (30) 12-3",
    "*#06#",
    "rgb(1, 2, 3)",
    "url(//evil.example/x#a)",
};

void hex(std::string_view bytes) {
  std::printf("\"");
  for (const char c : bytes)
    std::printf("%02x", static_cast<unsigned>(static_cast<unsigned char>(c)));
  std::printf("\"");
}
void hex(std::string_view name, const std::vector<std::string>& all) {
  std::printf("\"%.*s\":[", static_cast<int>(name.size()), name.data());
  for (std::size_t i = 0; i < all.size(); ++i) {
    std::printf(i == 0 ? "" : ",");
    hex(all[i]);
  }
  std::printf("],");
}
void print(const page& it) {
  static bool first = true;
  std::printf(first ? "\n{" : ",\n{");
  first = false;
  hex("pieces", it.html);
  hex("tokens", it.tokens);
  hex("values", it.values);
  std::printf("\"calm\":");
  hex(it.with(it.tokens, false));
  std::printf(",\"wild\":");
  hex(it.with(it.values, false));
  std::printf(",\"full\":");
  hex(it.with(it.tokens, true));
  std::printf("}");
}
// Gives the next place a value, a token to know it by, and a boolean.
void put(page& it, page_place place, std::string_view value, bool yes) {
  const std::string number = std::to_string(10 + it.tokens.size());
  it.tokens.push_back(place == page_place::phone ? "77" + number + "77" : "zqz" + number + "q");
  // No text at all between tags is a page of its own to a browser: <title> behind it is still
  // in the head.
  it.values.emplace_back(place == page_place::text && value.empty() ? it.tokens.back()
                                                                    : std::string(value));
  it.yes.push_back(yes);
}
// `name` with a value in each way in which one may take it.
void each_form(std::string_view name, auto use) {
  for (const std::string_view value : {"{v}", "/x/{v}", "?{v}", "url(#{v})", "{v} url(#{v})"})
    use(std::string(name) + "=\"" + std::string(value) + "\"");
}

} // namespace

int main(int argc, char** argv) {
  if (argc != 4)
    return 2;
  auto luck =
      vtr::random::generator::from(vtr::random::seeded_source(std::strtoull(argv[1], nullptr, 10)));
  const auto below = [&luck](std::size_t end) {
    return static_cast<std::size_t>(luck.between(0, static_cast<std::int32_t>(end) - 1));
  };
  std::vector<std::string_view> drawn{" ", "\n"};
  for (std::string_view left = words;;) {
    const std::size_t end = left.find('\n');
    drawn.push_back(left.substr(0, end));
    if (end == std::string_view::npos)
      break;
    left.remove_prefix(end + 1);
  }
  const auto count = std::strtoul(argv[2], nullptr, 10);
  std::size_t of_attributes = 0;
  std::printf("{\"pages\":[");
  web_test::each_attribute([&](web::detail::page_attribute, std::string_view name) {
    each_form(name, [&](const std::string& attribute) {
      // With neighbors on both sides, which a boolean that is not there must leave as they are;
      // without a space between them it is refused, or right as well.
      for (const std::string space : {" ", ""}) {
        page empty;
        if (!empty.add("<svg><rect id='x'" + space + attribute + space +
                       "lang='{v}'/></svg><input value=x " + attribute + "/>"))
          continue;
        for (const std::string_view value : wild) {
          page it = empty;
          for (std::size_t i = 0; i < it.pieces[0].count; ++i)
            put(it, it.pieces[0].parts[i].place, value, it.tokens.size() % 4 == 3);
          print(it);
          ++of_attributes;
        }
      }
    });
  });
  std::size_t values = 0;
  for (unsigned long made = 0; made < count;) {
    page it;
    const std::size_t pieces = 1 + below(3);
    for (int tries = 0; it.pieces.size() < pieces && tries < 200; ++tries) {
      std::string html;
      for (std::size_t i = 1 + below(pieces == 1 ? 14 : 6); i != 0; --i)
        html += drawn[below(drawn.size())];
      (void)it.add(html);
    }
    if (it.places() == 0)
      continue;
    for (const piece& read : it.pieces)
      for (std::size_t i = 0; i < read.count; ++i)
        put(it, read.parts[i].place, wild[below(std::size(wild))], below(2) == 0);
    values += it.tokens.size();
    print(it);
    ++made;
  }
  std::printf("],\n\"live\":[");
  std::size_t shown = 0;
  web_test::each_attribute([&](web::detail::page_attribute, std::string_view name) {
    each_form(name, [&](const std::string& attribute) {
      const std::string site = "localhost:" + std::string(argv[3]) + "/" + std::string(name);
      page empty;
      if (!empty.add("<svg width=9 height=9><path d='M0 0L9 9V0z' stroke-width=1 " + attribute +
                     "/></svg><img " + attribute + "><video " + attribute + "></video><p " +
                     attribute + ">x</p>"))
        return;
      for (const std::string& value :
           {"url(http://" + site + "#a)", "http://" + site, "//" + site, "/" + site, "/\\" + site,
            "x) url(//" + site + "#a", "u\\72l(//" + site + "#a)"}) {
        page it = empty;
        for (std::size_t i = 0; i < it.pieces[0].count; ++i)
          put(it, it.pieces[0].parts[i].place, value, true);
        std::printf(shown++ == 0 ? "\n" : ",\n");
        hex(it.with(it.values, false));
      }
    });
  });
  std::printf("]}\n");
  std::fprintf(stderr, "%zu pages of attributes, %lu at random with %zu values, %zu to show\n",
               of_attributes, count, values, shown);
  return 0;
}
