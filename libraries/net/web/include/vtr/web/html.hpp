// A static HTML page as a handler result (decision 0116 item 2): `web::html{text}` answers
// 200 with `Content-Type: text/html; charset=utf-8` and `text` as the body, written into the
// response buffer; a page that does not fit it is a 500 with no body (the application's to
// fix: examples/hello-web bounds its page at build time). The text is not copied until the
// response is written, so it must be static (a literal, or an embedded file). A program
// that does not include this header has none of it.
//
//   web::html dashboard() { return web::html{page}; }
//   web::get<"/", dashboard, web::accepts<"text/html">>
#pragma once

#include <string_view>
#include <vtr/http/server.hpp>
#include <vtr/web/results.hpp>

namespace vtr::web {

// Static HTML text, written as the response body (the header comment).
struct html {
  std::string_view text; // static: it outlives every response
};

// An html result: 200, text/html; a page larger than the response buffer is a 500.
template <>
struct body_writer<html> {
  static constexpr bool enabled = true;
  static void write(http::response& rs, const html& page) noexcept {
    if (rs.write(page.text)) {
      rs.content_type = "text/html; charset=utf-8";
      return;
    }
    rs.clear_body();
    rs.status = 500;
  }
};

} // namespace vtr::web
