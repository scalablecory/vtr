// What a browser makes of a page's pieces, for web_page_browser.py: many pieces drawn at random,
// each as it is written with harmless values and with hostile ones. Whatever the values are, the
// browser must find the same tags, attributes and addresses.
//
//   web_page_browser SEED COUNT > pieces.json
//
// Writes [{"piece", "values", "calm", "wild"}]: COUNT pieces that are not refused, in base 16,
// since they hold anything. The pieces are read at run time by the reader that the compiler
// runs, and what stands at each place is written by a real piece with one name.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/random/entropy.hpp>
#include <vtr/random/generator.hpp>
#include <vtr/web/page.hpp>

namespace web = vtr::web;
namespace http = vtr::http;
using web::detail::page_place;

namespace {

constexpr std::size_t room = 400;
using piece = web::detail::page_piece<room>;

struct text {
  std::string_view it;
};

// What a page writes for `it` at a place: a piece with one name, without its own text.
std::string written(page_place place, std::string_view it) {
  static std::vector<std::byte> memory(vtr::buffer_pool::memory_required(4096, 1));
  static vtr::buffer_pool pool(memory, 4096, 1);
  vtr::lease buffer = pool.try_acquire(http::response::header_room);
  http::response answer(buffer);
  web::page out(answer);
  std::size_t before = 0, behind = 0;
  const auto cut = [&](std::string_view html) {
    before = html.find('{');
    behind = html.size() - html.find('}') - 1;
  };
  switch (place) {
  case page_place::text:
    out.add<"{it}">(text{it});
    break;
  case page_place::attribute:
  case page_place::truth:
    out.add<"<p title=\"{it}\">">(text{it});
    cut("<p title=\"{it}\">");
    break;
  case page_place::word:
    out.add<"<a href=\"?{it}\">">(text{it});
    cut("<a href=\"?{it}\">");
    break;
  case page_place::whole_segment:
    out.add<"<a href=\"/{it}\">">(text{it});
    cut("<a href=\"/{it}\">");
    break;
  case page_place::boolean:
    break;
  }
  out.finish();
  const auto bytes = buffer.bytes();
  std::string all(reinterpret_cast<const char*>(bytes.data()), bytes.size());
  return all.substr(before, all.size() - before - behind);
}

// The whole piece with `it` at each place; a boolean attribute is there.
std::string whole(const piece& read, std::string_view it) {
  std::string out;
  for (std::size_t i = 0; i < read.count; ++i) {
    const auto& part = read.parts[i];
    const std::size_t end =
        part.place == page_place::boolean ? read.parts[i + 1].from : part.from + part.size;
    out.append(read.text + part.from, end - part.from);
    // No text at all between tags is a page of its own to a browser: <title> behind it is still
    // in the head.
    if (part.place == page_place::text && it.empty())
      out += "zqz";
    else if (part.place != page_place::boolean)
      out += written(part.place, it);
  }
  const auto& last = read.parts[read.count];
  return out.append(read.text + last.from, last.size);
}

// What pieces are drawn from: whole constructs, so that many are not refused, and fragments.
constexpr std::string_view words[] = {"{v}",
                                      "{v}",
                                      "{v}",
                                      "x",
                                      " ",
                                      "\n",
                                      "<p>",
                                      "</p>",
                                      "<b ",
                                      "<a href=\"",
                                      "<a href='/",
                                      "<img src=\"/",
                                      "<input ",
                                      "<p title=\"",
                                      "title=\"{v}\" ",
                                      "href=\"/{v}/",
                                      "href='x/{v}?",
                                      "checked=\"{v}\"",
                                      "hidden='{v}' ",
                                      "data-v='{v}'",
                                      "alt=x ",
                                      "\"",
                                      "'",
                                      ">",
                                      "\">",
                                      "'>",
                                      "/>",
                                      "=",
                                      "/",
                                      "//",
                                      "?",
                                      "#",
                                      "&amp;",
                                      "&",
                                      ";",
                                      ":",
                                      "https:",
                                      "https://a.example/",
                                      "javascript:",
                                      "mailto:",
                                      ".",
                                      "%2e",
                                      "%",
                                      "\\",
                                      "<!-- ",
                                      " -->",
                                      "-->",
                                      "--!>",
                                      "<!-->",
                                      "<script>",
                                      "</script>",
                                      "<style>",
                                      "</style>",
                                      "<title>",
                                      "</title>",
                                      "<textarea>",
                                      "</textarea>",
                                      "<svg>",
                                      "</svg>",
                                      "<math>",
                                      "<table><tr><td>",
                                      "</table>",
                                      "<select><option value=\"{v}\">",
                                      "</select>",
                                      "<template>",
                                      "</template>",
                                      "<noscript>",
                                      "</noscript>",
                                      "<iframe>",
                                      "</iframe>",
                                      "<![CDATA[",
                                      "]]>",
                                      "<!doctype html>",
                                      "<",
                                      "</",
                                      "<x-y z ",
                                      "&lt;",
                                      "<pre>",
                                      "<foreignObject>",
                                      "<use xlink:href='#{v}'/>",
                                      "<form action=\"?q={v}\">",
                                      "<meta http-equiv=refresh content=\"",
                                      "<!--{",
                                      "{{",
                                      "}}"};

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
    "..",
    ".",
    "",
    "%2e%2e/%2f",
    "a b\tc\nd",
    "?q=1#x&lt;&#60;",
    "lt;",
    "#x3c;",
    "\n\nfirst",
    "=x y=z",
    "]]><b>",
};

void hex(std::string_view name, std::string_view bytes) {
  std::printf("\"%.*s\":\"", static_cast<int>(name.size()), name.data());
  for (const char c : bytes)
    std::printf("%02x", static_cast<unsigned>(static_cast<unsigned char>(c)));
  std::printf("\"");
}

} // namespace

int main(int argc, char** argv) {
  if (argc != 3)
    return 2;
  auto luck =
      vtr::random::generator::from(vtr::random::seeded_source(std::strtoull(argv[1], nullptr, 10)));
  const auto count = std::strtoul(argv[2], nullptr, 10);
  std::size_t values = 0;
  std::printf("[");
  for (unsigned long made = 0; made < count;) {
    std::string html;
    for (std::size_t i = luck.between(1, 14); i != 0; --i)
      html += words[luck.between(0, static_cast<std::int32_t>(std::size(words)) - 1)];
    if (html.size() >= room)
      continue;
    // Spaces fill the literal that the reader wants. They stand between tags, or it is refused.
    web::fixed_string<room> as_literal;
    for (std::size_t i = 0; i + 1 < room; ++i)
      as_literal.text[i] = i < html.size() ? html[i] : ' ';
    const piece read = web::detail::page_reader<room>::read(as_literal);
    if (read.fault != web::detail::page_fault::none || read.count == 0)
      continue;
    values += read.count;
    const std::string_view value =
        wild[luck.between(0, static_cast<std::int32_t>(std::size(wild)) - 1)];
    std::printf(made == 0 ? "\n{" : ",\n{");
    hex("piece", html);
    std::printf(",");
    hex("value", value);
    std::printf(",");
    hex("calm", whole(read, "zqz"));
    std::printf(",");
    hex("wild", whole(read, value));
    std::printf("}");
    ++made;
  }
  std::printf("]\n");
  std::fprintf(stderr, "%lu pieces with %zu values\n", count, values);
  return 0;
}
