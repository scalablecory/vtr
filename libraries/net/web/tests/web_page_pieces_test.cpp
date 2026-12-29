// How a piece of HTML is read while a program is compiled (detail/page_piece.hpp): the place of
// each {name}, what is refused, and what the compiler says about it. web_page_refused.cpp shows
// that the compiler does say it, and web_page_browser that a browser finds the same places.
#include <cstdint>
#include <string>
#include <string_view>
#include <vtr/testing/testing.hpp>
#include <vtr/web/detail/page_values.hpp>

#include "web_page_attributes.hpp"

namespace web = vtr::web;
using web::detail::page_fault;
using web::detail::page_place;
using web::detail::page_read;

namespace {

// The place of each {name}, a letter for each; or the number of the fault.
template <web::fixed_string Html>
std::string places() {
  constexpr const auto& piece = page_read<Html>;
  if (piece.fault != page_fault::none)
    return "fault " + std::to_string(static_cast<int>(piece.fault));
  std::string out;
  for (std::size_t i = 0; i < piece.count; ++i)
    switch (piece.parts[i].place) {
    case page_place::text:
      out += 't';
      break;
    case page_place::attribute:
      out += 'a';
      break;
    case page_place::truth:
      out += 'd'; // data-... and aria-...
      break;
    case page_place::boolean:
      out += 'b';
      break;
    case page_place::word:
      out += 'w';
      break;
    case page_place::whole_segment:
      out += 's';
      break;
    case page_place::mailbox:
      out += 'm';
      break;
    case page_place::mailbox_part:
      out += 'M';
      break;
    case page_place::phone:
      out += 'n';
      break;
    case page_place::paint:
      out += 'p';
      break;
    }
  return out;
}
template <web::fixed_string Html>
page_fault fault() {
  return page_read<Html>.fault;
}
template <web::fixed_string Html>
std::string_view written() {
  constexpr const auto& piece = page_read<Html>;
  return {piece.text, piece.size};
}
// What is at fault, as the program wrote it.
template <web::fixed_string Html>
std::string_view at_fault() {
  return Html.view().substr(page_read<Html>.fault_at, page_read<Html>.fault_size);
}

} // namespace

TEST_CASE("web: a name between tags, in a title and in a textarea is a text") {
  CHECK_EQ(places<"{a}">(), "t");
  CHECK_EQ(places<"<p>{a}, {b}</p>{c}">(), "ttt");
  CHECK_EQ(places<"<title>{a}</title><textarea>x {b}</textarea>{c}">(), "ttt");
  CHECK_EQ(places<"<TITLE>{a}</Title ><b>{b}</b>">(), "tt");
  CHECK_EQ(places<"<!DOCTYPE html><!-- it's \"so\" --><p>{a}</p>">(), "t");
  CHECK_EQ(places<"<!----><!---x--->{a}">(), "t");
  CHECK_EQ(places<"a > b \" ' = {a}">(), "t");
  CHECK_EQ(places<"<svg:p/><x-y z>{a}</x-y>">(), "t");
}

TEST_CASE("web: a name in the quotes of an attribute is found, whatever stands around it") {
  CHECK_EQ(places<"<p title=\"{a}\" class='x {b} y'>{c}</p>">(), "aat");
  CHECK_EQ(places<"<p title = \n\"{a}\"\tid\n=\n'{b}'>">(), "aa");
  CHECK_EQ(places<"<p title=\"a>b<c '{a}\">{b}">(), "at");
  CHECK_EQ(places<"<input value=x/y title='{a}'/>{b}">(), "at");
  CHECK_EQ(places<"<input disabled title=\"{a}\" class='{b}'/title='{c}'>">(), "aaa");
  CHECK_EQ(places<"<script src=\"/a/{a}\" data-of=\"{b}\">if (a < b) go();</script>{c}">(), "sdt");
  CHECK_EQ(places<"<style media=\"{a}\">p {{ color: red }}</style>{b}">(), "at");
}

TEST_CASE("web: a name in an address stands behind its path's '/', its '?' or its '#'") {
  CHECK_EQ(places<"<a href=\"/{a}\">">(), "s");
  CHECK_EQ(places<"<a href='/x/{a}/y/{b}?p={c}&amp;q={d}#{e}'>">(), "sswww");
  CHECK_EQ(places<"<a href=\"items/{a}\"><a href=\"./{b}\"><a href=\"../{c}?{d}\">">(), "sssw");
  CHECK_EQ(places<"<a href=\"?q={a}\"><a href=\"#{b}\"><a href=\"x?y:{c}\">">(), "www");
  CHECK_EQ(places<"<a href=\"https://a.example:81/{a}\"><a href='HTTP://a?{b}'>">(), "sw");
  CHECK_EQ(places<"<a href=\"//a.example/{a}\"><a href=\"//a#{b}\">">(), "sw");
  CHECK_EQ(places<"<a href=\"mailto:a@b.example?subject={a}\">">(), "w");
  CHECK_EQ(places<"<a href=\"/x{a}\"><a href=\"/{b}.html\"><a href=\"/{c}-{d}\">">(), "wwww");
  CHECK_EQ(places<"<IMG SRC=\"/{a}\"><form ACTION='/{b}'><button formaction='/{c}'>">(), "sss");
  CHECK_EQ(places<"<object data='/{a}'></object><q cite='/{b}'><use xlink:href='#{c}'>">(), "ssw");
}

TEST_CASE("web: a mailbox stands behind mailto:, and a number to call behind tel:") {
  CHECK_EQ(places<"<a href=\"mailto:{a}?subject={b}\"><a href='MailTo:{c}@shop.example'>">(),
           "mwM");
  CHECK_EQ(places<"<a href=\"mailto:{a}@{b},{c},d@{d}?cc=@{e}\"><a href=\"/@{f}\">">(), "MMmMww");
  CHECK(fault<"<a href=\"mailto:{a}%40x\">">() == page_fault::address_text);
  CHECK(fault<"<a href=\"tel:%2A{a}\">">() == page_fault::address_text);
  CHECK_EQ(places<"<a href=\"tel:{a}\"><a href='tel:+49-{b}'>">(), "nn");
  // An empty value would leave tel://, behind which a browser reads a site.
  CHECK(fault<"<a href=\"tel:{a}//\">">() == page_fault::address_text);
  CHECK(fault<"<a href=\"mailto:{a}//x\">">() == page_fault::address_text);
  CHECK(fault<"<a href=\"mailto:{a}#x\">">() == page_fault::address_text);
  CHECK(fault<"<a href=\"tel:{a}#x\">">() == page_fault::address_text);
  CHECK(fault<"<a href=\"tel:{a}?x\">">() == page_fault::address_text);
  CHECK(fault<"<a href=\"mailto:{a}?body=/x#\">">() == page_fault::none);
  CHECK(fault<"<a href=\"mailto:{a}&subject=x\">">() == page_fault::address_text);
  CHECK(fault<"<a href=\"mailto:%{a}\">">() == page_fault::address_text);
  CHECK(fault<"<a href=\"sms:{a}\">">() == page_fault::address);
  CHECK(fault<"<a href=\"/tel:{a}\">">() == page_fault::none);
}

TEST_CASE("web: a value cannot be the whole address, nor choose its scheme or its site") {
  CHECK(fault<"<a href=\"{a}\">">() == page_fault::address);
  CHECK(fault<"<a href=\"x{a}\">">() == page_fault::address);
  CHECK(fault<"<a href=\"/{{a}}{b}\">">() == page_fault::none);
  CHECK(fault<"<a href=\"//{a}\">">() == page_fault::address);
  CHECK(fault<"<a href=\"///{a}\">">() == page_fault::address);
  CHECK(fault<"<a href=\"//a.{a}/\">">() == page_fault::address);
  CHECK(fault<"<a href=\"https:{a}\">">() == page_fault::address);
  CHECK(fault<"<a href=\"https:/{a}\">">() == page_fault::address);
  CHECK(fault<"<a href=\"https://{a}/\">">() == page_fault::address);
  CHECK(fault<"<a href=\"https:///{a}\">">() == page_fault::address);
  CHECK(fault<"<a href=\"https://a.example:{a}/\">">() == page_fault::address);
  CHECK(fault<"<a href=\"javascript:f('/{a}')\">">() == page_fault::address);
  CHECK(fault<"<a href=\"JavaScript:f(1)?{a}\">">() == page_fault::address);
  CHECK(fault<"<a href=\"data:text/html,{a}\">">() == page_fault::address);
  CHECK(fault<"<a href=\"httpss://a/{a}\">">() == page_fault::address);
  CHECK(fault<"<a href=\"averylongscheme:/{a}\">">() == page_fault::address);
  CHECK_EQ(at_fault<"<a href=\"{url}\">x</a>">(), "{url}");
}

TEST_CASE("web: an address that a browser would read otherwise takes no value") {
  CHECK(fault<"<a href=\" /{a}\">">() == page_fault::address_text);
  CHECK(fault<"<a href=\"/a b/{a}\">">() == page_fault::address_text);
  CHECK(fault<"<a href=\"/{a}\n/b\">">() == page_fault::address_text);
  CHECK(fault<"<a href=\"/{a}\\b\">">() == page_fault::address_text);
  CHECK(fault<"<a href=\"/a&#47;{a}\">">() == page_fault::address_text);
  CHECK(fault<"<a href=\"/%{a}\">">() == page_fault::address_text);
  CHECK(fault<"<a href=\"/%2{a}\">">() == page_fault::address_text);
  CHECK(fault<"<a href=\"?a=%2{a}\">">() == page_fault::address_text);
  CHECK(fault<"<a href=\"/%20{a}\">">() == page_fault::none);
  // Without a value it is the program's own.
  CHECK(fault<"<a href=\" a b\\ \"><a href=\"javascript:void(0)\">">() == page_fault::none);
}

TEST_CASE("web: what stands between two '/' cannot become the folder above") {
  CHECK(fault<"<a href=\"/{a}{b}\">">() == page_fault::dots);
  CHECK(fault<"<a href=\"/.{a}\">">() == page_fault::dots);
  CHECK(fault<"<a href=\"/{a}./x\">">() == page_fault::dots);
  CHECK(fault<"<a href=\"/%2e{a}\">">() == page_fault::dots);
  CHECK(fault<"<a href=\"/{a}%2E?x\">">() == page_fault::dots);
  CHECK(fault<"<a href=\"/{a}.{b}#x\">">() == page_fault::dots);
  CHECK_EQ(places<"<a href=\"/{a}%2f\"><a href=\"/%41{b}\"><a href=\"/e{c}\">">(), "www");
  CHECK_EQ(places<"<a href=\"?{a}{b}\"><a href=\"#..{c}\">">(), "www");
  CHECK_EQ(at_fault<"<a href=\"/x/{a}{b}\">">(), "{b}");
}

TEST_CASE("web: an attribute that is there or is not has one value, and it goes with it") {
  CHECK_EQ(places<"<input checked=\"{a}\"><option SELECTED='{b}'>{c}">(), "bbt");
  CHECK_EQ(written<"<input  checked=\"{a}\" id=x>">(), "<input  checked=\"\" id=x>");
  CHECK_EQ(written<"<input id=x/ HIDDEN = '{a}'/>">(), "<input id=x/ HIDDEN=\"\"/>");
  CHECK_EQ(written<"<input id=a&b hidden=\"{a}\">">(), "<input id=a&b hidden=\"\">");
  constexpr const auto& two = page_read<"<input checked=\"{a}\"\n disabled='{b}'>">;
  // The space before one stays when it is not there, or its neighbors would grow together.
  CHECK_EQ(std::string_view(two.text + two.parts[0].from, two.parts[0].size), "<input ");
  CHECK_EQ(std::string_view(two.text + two.parts[1].from, two.parts[1].size), "\n ");
  CHECK_EQ(std::string_view(two.text + two.parts[2].from, two.parts[2].size), ">");
  CHECK(fault<"<input checked=\"x{a}\">">() == page_fault::boolean_part);
  CHECK(fault<"<input checked=\"{a}x\">">() == page_fault::boolean_part);
  CHECK(fault<"<input checked=\"{a}{b}\">">() == page_fault::boolean_part);
  CHECK_EQ(places<"<p data-on=\"{a}\" aria-hidden='{b}' data-x='a {c}'>">(), "ddd");
}

TEST_CASE("web: a space stands behind the quote that ends a value") {
  CHECK(fault<"<input checked=\"{a}\"title=\"{b}\">">() == page_fault::no_space);
  CHECK(fault<"<input title=\"{a}\"checked=\"{b}\">">() == page_fault::no_space);
  CHECK(fault<"<a href='/{a}'id=x>">() == page_fault::no_space);
  CHECK(fault<"<a href='/{a}''>">() == page_fault::no_space);
  CHECK_EQ(at_fault<"<img alt='{name}'s photo' src=\"/p\">">(), "s");
  CHECK_EQ(at_fault<"<b id='x'data-x='{a}'>">(), "data-x");
  CHECK_EQ(places<"<b id='{a}'\n><b id='{b}'><b id='{c}'/title='{d}'/>">(), "aaaa");
}

TEST_CASE("web: each attribute of the HTML standard is one of a known kind") {
  std::size_t names = 0;
  web_test::each_attribute([&](web::detail::page_attribute is, std::string_view name) {
    ++names;
    const std::string_view of_another_kind =
        web::detail::attribute_of(name) == is ? std::string_view() : name;
    CHECK_EQ(of_another_kind, "");
    std::string loud(name);
    for (char& c : loud)
      if (c >= 'a' && c <= 'z')
        c = static_cast<char>(c - ('a' - 'A'));
    CHECK(web::detail::attribute_of(loud) == is);
  });
  // The index has 146; xlink:href, attributionsrc, two events and the 13 of drawings are added.
  CHECK_EQ(names, std::size_t{146 + 17});
  CHECK(web::detail::attribute_of("data-x") == web::detail::page_attribute::truth);
  CHECK(web::detail::attribute_of("aria-label") == web::detail::page_attribute::truth);
  CHECK(web::detail::attribute_of("y2") == web::detail::page_attribute::words);
}

TEST_CASE("web: an attribute that is not the standard's takes no value") {
  for (const std::string_view name :
       {"x-text", "v-html", "hx-on", "hx-vals", "data-hx-on", "DATA-HX-vals", "@click", ":class",
        "data-", "aria-", "titles", "a-name-of-a-program's-own-that-is-long"})
    CHECK(web::detail::attribute_of(name) == web::detail::page_attribute::unknown);
  CHECK(fault<"<p x-text=\"{a}\">">() == page_fault::unknown_attribute);
  CHECK(fault<"<p @click='go({a})'>">() == page_fault::unknown_attribute);
  CHECK(fault<"<p data-hx-vals=\"{a}\">">() == page_fault::unknown_attribute);
  CHECK_EQ(written<"<p x-data=\"{{ open: false }}\">">(), "<p x-data=\"{ open: false }\">");
}

TEST_CASE("web: a word that a browser obeys is the program's own") {
  CHECK(fault<"<a target=\"{a}\" href=\"/x\">">() == page_fault::order);
  CHECK(fault<"<a rel='x {a}' href=\"/x\">">() == page_fault::order);
  CHECK(fault<"<iframe sandbox=\"allow-{a}\"></iframe>">() == page_fault::order);
  CHECK(fault<"<script nonce=\"{a}\"></script>">() == page_fault::order);
  CHECK(fault<"<input TYPE=\"{a}\">">() == page_fault::order);
  CHECK(fault<"<meta http-equiv=\"{a}\">">() == page_fault::order);
  CHECK_EQ(written<"<a rel=\"a {{b}}\">">(), "<a rel=\"a {b}\">");
}

TEST_CASE("web: a meta takes a value when others read it, and none that a browser obeys") {
  CHECK_EQ(places<"<meta name=\"description\" content=\"{a}\">">(), "a");
  CHECK_EQ(places<"<meta content='{a}' NAME=Theme-Color><meta name=og:title content='{b}'>">(),
           "aa");
  CHECK_EQ(places<"<meta property=\"og:url\" content=\"{a}\">">(), "a");
  CHECK_EQ(places<"<meta itemprop=\"price\" content=\"{a}\">">(), "a");
  CHECK_EQ(places<"<meta name=viewport content='width=device-width'>{a}">(), "t");
  CHECK(fault<"<meta name=\"referrer\" content=\"{a}\">">() == page_fault::meta);
  CHECK(fault<"<meta content=\"{a}\" name=\"Referrer\">">() == page_fault::meta);
  CHECK(fault<"<meta name=referrer name=description content=\"{a}\">">() == page_fault::meta);
  CHECK(fault<"<meta name content=\"{a}\">">() == page_fault::meta);
  CHECK(fault<"<meta name=\"{a}\" content=\"no-referrer\">">() == page_fault::meta);
  CHECK(fault<"<meta name=\"viewport\" content=\"{a}\">">() == page_fault::meta);
  CHECK(fault<"<meta name=\"descriptions\" content=\"{a}\">">() == page_fault::meta);
}

TEST_CASE("web: in a drawing's attributes a value is a color, or a name on the page") {
  CHECK_EQ(places<"<rect fill=\"{a}\" stroke='#{b}'/><stop STOP-COLOR=\"rgb({c}, 0, {d})\"/>">(),
           "pppp");
  CHECK_EQ(places<"<rect fill=\"url(#{a})\" mask=\"url( '#x{b}')\" fill='url(#a) {c}'/>">(), "ppp");
  CHECK(fault<"<rect mask=\"{a}\"/>">() == page_fault::drawing);
  CHECK(fault<"<rect marker-end=\"url({a})\"/>">() == page_fault::drawing);
  CHECK(fault<"<rect mask=\"url(#a) {a}\"/>">() == page_fault::drawing);
  CHECK(fault<"<rect fill=\"url({a})\"/>">() == page_fault::drawing);
  CHECK(fault<"<rect fill=\"url(/x#{a})\"/>">() == page_fault::drawing);
  CHECK(fault<"<rect fill=\"url&#40;{a})\"/>">() == page_fault::drawing);
  CHECK(fault<"<rect fill=\"{a}({b})\"/>">() == page_fault::drawing);
  CHECK(fault<"<rect fill=\"myrgb({a})\"/>">() == page_fault::drawing);
  CHECK(fault<"<rect mask=\"{a b}\"/>">() == page_fault::name);
}

TEST_CASE("web: a name where no text is safe is refused, with what it stands in") {
  CHECK(fault<"<{a}>">() == page_fault::in_tag);
  CHECK(fault<"</{a}>">() == page_fault::in_tag);
  CHECK(fault<"<h{a}>">() == page_fault::in_tag);
  CHECK(fault<"</p {a}>">() == page_fault::in_tag);
  CHECK(fault<"<p {a}>">() == page_fault::in_tag);
  CHECK(fault<"<p {a}=\"x\">">() == page_fault::in_tag);
  CHECK(fault<"<p x{a}=\"x\">">() == page_fault::in_tag);
  CHECK(fault<"<!doctype {a}>">() == page_fault::in_tag);
  CHECK(fault<"<p title={a}>">() == page_fault::no_quotes);
  CHECK(fault<"<p title=x{a}>">() == page_fault::no_quotes);
  CHECK(fault<"<a href=/{a}>">() == page_fault::no_quotes);
  CHECK(fault<"<!-- {a} -->">() == page_fault::comment);
  CHECK(fault<"<script>let a = {a};</script>">() == page_fault::script);
  CHECK(fault<"<script>let a = '{a}';</script>">() == page_fault::script);
  CHECK(fault<"<STYLE>p {{ color: {a} }}</STYLE>">() == page_fault::script);
  CHECK(fault<"<iframe>{a}</iframe>">() == page_fault::script);
  CHECK(fault<"<xmp>{a}</xmp>">() == page_fault::script);
  CHECK(fault<"<p onclick=\"buy({a})\">">() == page_fault::script_attribute);
  CHECK(fault<"<p ONX='{a}'>">() == page_fault::script_attribute);
  CHECK(fault<"<p style=\"color: {a}\">">() == page_fault::script_attribute);
  CHECK(fault<"<img srcset=\"/{a} 2x\">">() == page_fault::script_attribute);
  CHECK(fault<"<iframe srcdoc=\"{a}\"></iframe>">() == page_fault::script_attribute);
}

TEST_CASE("web: a tag whose attributes a browser obeys takes no value") {
  CHECK(fault<"<meta http-equiv=\"refresh\" content=\"0;url={a}\">">() == page_fault::commands);
  CHECK(fault<"<meta content=\"0;url={a}\" HTTP-EQUIV=refresh>">() == page_fault::commands);
  CHECK(fault<"<set attributeName=\"href\" to=\"{a}\">">() == page_fault::unknown_attribute);
  CHECK(fault<"<Animate attributeName=\"href\" id=\"{a}\">">() == page_fault::commands);
  CHECK_EQ(places<"<p>{a}</p><meta http-equiv=\"refresh\" content=\"5\">{b}">(), "tt");
}

TEST_CASE("web: a brace is written twice, and what else stands in braces is a member's name") {
  CHECK_EQ(written<"{{a}} {{ }} <p title=\"{{x}}\">">(), "{a} { } <p title=\"{x}\">");
  CHECK_EQ(written<"<style>p {{ a: b }}</style><a href=\"/{{x}}\">">(),
           "<style>p { a: b }</style><a href=\"/{x}\">");
  CHECK_EQ(places<"{{{a}}}">(), "t");
  CHECK_EQ(places<"{_a1}{b_C}{gr\xc3\xb6\xc3\x9f"
                  "e}">(),
           "ttt");
  CHECK(fault<"a } b">() == page_fault::brace);
  CHECK(fault<"<p title=\"}\">">() == page_fault::brace);
  CHECK(fault<"<style>p {{ a: b }</style>">() == page_fault::brace);
  CHECK(fault<"{}">() == page_fault::name);
  CHECK(fault<"{ a }">() == page_fault::name);
  CHECK(fault<"{a.b}">() == page_fault::name);
  CHECK(fault<"{1a}">() == page_fault::name);
  CHECK(fault<"{a">() == page_fault::name);
  CHECK(fault<"<style>p {color: red}</style>">() == page_fault::name);
  CHECK(fault<"<a href=\"{color: red}\">">() == page_fault::name);
}

TEST_CASE("web: an & that the first letters of a value would go on with is refused") {
  CHECK(fault<"a &{a}">() == page_fault::half_reference);
  CHECK(fault<"a &#x2{a}">() == page_fault::half_reference);
  CHECK(fault<"<p title=\"AT&T{a}\">">() == page_fault::half_reference);
  CHECK(fault<"<a href=\"?a=b&{a}=c\">">() == page_fault::half_reference);
  CHECK_EQ(places<"a &amp;{a} & {b} {c}<a href=\"?a=b&c={d}&amp;{e}\">">(), "tttww");
  // The next piece would go on with it as well.
  CHECK(fault<"<p>Fish &">() == page_fault::open_reference);
  CHECK(fault<"{a} &amp">() == page_fault::open_reference);
  CHECK_EQ(at_fault<"{{a}} b &#38">(), "&#38");
  CHECK(fault<"<p>Fish & ">() == page_fault::none);
  CHECK(fault<"<p title='&'>">() == page_fault::none);
}

TEST_CASE("web: HTML that a browser would mend is refused") {
  CHECK(fault<"1 < 2">() == page_fault::less_than);
  CHECK(fault<"a <">() == page_fault::less_than);
  CHECK(fault<"</>">() == page_fault::less_than);
  CHECK(fault<"<?php ?>">() == page_fault::less_than);
  CHECK(fault<"<![CDATA[x]]>">() == page_fault::less_than);
  CHECK(fault<"<a href=\"/x>text</a><b title=\"y\">">() == page_fault::no_space);
  CHECK(fault<"<p<b>">() == page_fault::tag);
  CHECK(fault<"<p ='x'>">() == page_fault::tag);
  CHECK(fault<"<p title=>">() == page_fault::tag);
  CHECK(fault<"<p title='x' y'>">() == page_fault::tag);
  CHECK(fault<"</p x>">() == page_fault::tag);
  CHECK(fault<"<plaintext>x">() == page_fault::tag);
  CHECK(fault<"<!-->x-->">() == page_fault::comment_end);
  CHECK(fault<"<!--->x-->">() == page_fault::comment_end);
  CHECK(fault<"<!-- x --!> y -->">() == page_fault::comment_end);
  CHECK(fault<"<title><b>x</b></title>">() == page_fault::tag_in_text);
  CHECK(fault<"<textarea></title></textarea>">() == page_fault::tag_in_text);
}

TEST_CASE("web: in a script or a style nothing begins a tag but its own end") {
  constexpr auto tag = page_fault::tag_in_script;
  CHECK(fault<"<style>/*<a title=\"*/</style><p title=\"{t}\">z</p>">() == tag);
  CHECK(fault<"<svg><style>a<p><script>/*</style><b>{v}</b><script src=\"/x\"></script></svg>">() ==
        tag);
  CHECK(fault<"<script>'</a>'</script>">() == tag);
  CHECK(fault<"<script>'</ '</script>">() == tag);
  CHECK(fault<"<script>let a = \"<!--<script>\";</script>">() == tag);
  CHECK(fault<"<style><![CDATA[ ]]></style>">() == tag);
  CHECK(fault<"<style><?x</style>">() == tag);
  CHECK(fault<"<iframe><b></b></iframe>">() == tag);
  CHECK(fault<"<script>if (i <Z) x();</script>">() == tag);
  CHECK(fault<"<script>x</scripts>">() == tag);
  CHECK_EQ(at_fault<"<script>i<n</script>">(), "<n");
  CHECK_EQ(places<"<script>i < n; j <= 3; k <3; '<'</script><STYLE>\"'<</style >{a}">(), "t");
}

TEST_CASE("web: a noscript ends at the same place with scripts and without them") {
  CHECK_EQ(places<"<noscript>{a}<img src=\"/{b}\"></NoScript>{c}">(), "tst");
  CHECK(fault<"<noscript><p title=\"</noscript>{a}\"></noscript>">() == page_fault::tag);
  CHECK(fault<"<noscript><!-- </noscript> --></noscript>{a}">() == page_fault::tag);
  CHECK(fault<"<noscript><noscript></noscript></noscript>{a}">() == page_fault::tag);
  CHECK(fault<"<noscript>{a}">() == page_fault::ends_inside);
  CHECK(fault<"<noscript><style></noscript>">() == page_fault::tag_in_script);
  CHECK_EQ(at_fault<"<p><noscript><noscript></noscript></noscript>">(), "<noscript>");
}

namespace {
// Of `Size` spaces, read as the compiler reads one.
template <std::size_t Size>
page_fault fault_of_spaces() {
  web::fixed_string<Size + 1> html;
  for (std::size_t i = 0; i < Size; ++i)
    html.text[i] = ' ';
  return web::detail::page_reader<Size + 1>::read(html).fault;
}
} // namespace
TEST_CASE("web: a piece of more than 8 KB is refused") {
  CHECK(fault_of_spaces<8192>() == page_fault::none);
  CHECK(fault_of_spaces<8193>() == page_fault::too_long);
}

namespace {
// Full of short tags with attributes, which are the most work for each byte.
consteval web::fixed_string<8193> full_of_tags() {
  constexpr std::string_view one = "<p class=\"a\" id=\"b\">text</p>";
  web::fixed_string<8193> html;
  for (std::size_t i = 0; i < 8192; ++i)
    html.text[i] = i < 8192 / one.size() * one.size() ? one[i % one.size()] : ' ';
  return html;
}
} // namespace
TEST_CASE("web: a compiler has steps enough for 8 KB of tags") {
  CHECK(page_read<full_of_tags()>.fault == page_fault::none);
}

TEST_CASE("web: a piece ends between tags") {
  CHECK(fault<"">() == page_fault::none);
  CHECK(fault<"<p">() == page_fault::ends_inside);
  CHECK(fault<"<p ">() == page_fault::ends_inside);
  CHECK(fault<"<p title">() == page_fault::ends_inside);
  CHECK(fault<"<p title=">() == page_fault::tag);
  CHECK(fault<"<p title=\"x">() == page_fault::ends_inside);
  CHECK(fault<"<a href=\"/x">() == page_fault::ends_inside);
  CHECK(fault<"<p title=\"x\"">() == page_fault::ends_inside);
  CHECK(fault<"</p">() == page_fault::ends_inside);
  CHECK(fault<"<!-- x">() == page_fault::ends_inside);
  CHECK(fault<"<!--">() == page_fault::ends_inside);
  CHECK(fault<"<!doctype html">() == page_fault::ends_inside);
  CHECK(fault<"<script>x">() == page_fault::ends_inside);
  CHECK(fault<"<script>x</script ">() == page_fault::ends_inside);
  CHECK(fault<"<title>x">() == page_fault::ends_inside);
  CHECK(fault<"<textarea>">() == page_fault::ends_inside);
}

TEST_CASE("web: a line end that a browser drops stands before a value's own") {
  CHECK_EQ(written<"<textarea>{a}</textarea><pre class=x>{b}</pre>">(),
           "<textarea>\n</textarea><pre class=x>\n</pre>");
  CHECK_EQ(written<"<pre>x{a}</pre><textarea>{{</textarea><p>{b}">(),
           "<pre>x</pre><textarea>{</textarea><p>");
}

TEST_CASE("web: what the compiler says names the place, and shows what stands around it") {
  constexpr std::string_view html = "<div class=\"row\"><p>of the shop</p><a href=\"{url}\">x</a>";
  constexpr auto said = web::detail::message_of(page_fault::address, html, html.find('{'), 5, "");
  CHECK_EQ(std::string_view(said.data(), said.size()),
           "web::page: `{url}` could choose the site, or be a script. What is put into an address "
           "stands behind a / of its path, its ? or its #, as in href=\"/items/{url}\", or behind "
           "mailto: or tel:. In: "
           "... class=\"row\"><p>of the shop</p><a href=\"{url}\">x</a>");
  // The braces of a script's own, as they are to be written.
  constexpr std::string_view script = "<script>f() {return}</script>";
  constexpr auto twice = web::detail::message_of(page_fault::script, script, 12, 8, "");
  CHECK(std::string_view(twice.data(), twice.size()).contains("write them twice: {{return}}. "));
  for (int i = 1; i <= static_cast<int>(page_fault::type); ++i)
    CHECK(web::detail::explain(static_cast<page_fault>(i)).size() > 30);
}
