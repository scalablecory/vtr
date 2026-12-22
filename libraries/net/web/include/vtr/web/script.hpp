// A static script as a handler result (decision 0116 amendment A1): `web::script{text}`
// answers 200 with `Content-Type: text/javascript; charset=utf-8` and `text` as the body,
// written into the response's buffers, as `web::html` (<vtr/web/html.hpp>) does a page: a
// script with no buffer left for it is a 500 with no body, and the text must be static (a literal,
// or an embedded file). A program that does not include this header has none of it.
//
//   web::script panel() { return web::script{metrics_js}; }
//   web::get<"/metrics.js", panel>
#pragma once

#include <string_view>
#include <vtr/http/server.hpp>
#include <vtr/web/results.hpp>

namespace vtr::web {

// Static JavaScript text, written as the response body (the header comment).
struct script {
  std::string_view text; // static: it outlives every response
};

// A script result: 200, text/javascript; one with no buffer left for it is a 500.
template <>
struct body_writer<script> {
  static constexpr bool enabled = true;
  static void write(http::response& rs, const script& code) noexcept {
    if (rs.write(code.text)) {
      rs.content_type = "text/javascript; charset=utf-8";
      return;
    }
    rs.clear_body();
    rs.status = 500;
  }
};

} // namespace vtr::web
