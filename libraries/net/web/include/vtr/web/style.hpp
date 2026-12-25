// A static style sheet as a handler result: `web::style{text}` answers 200 with
// `Content-Type: text/css; charset=utf-8` and `text` as the body, written into the
// response's buffers, as `web::script` (<vtr/web/script.hpp>) does a script: a sheet with no
// buffer left for it is a 500 with no body, and the text must be static (a literal, an
// embedded file, or a theme's sheet made at compile time). A program that does not include
// this header has none of it.
//
//   web::style colors() { return web::style{theme_css}; }
//   web::get<"/theme.css", colors>
#pragma once

#include <string_view>
#include <vtr/http/server.hpp>
#include <vtr/web/results.hpp>

namespace vtr::web {

// Static CSS text, written as the response body (the header comment).
struct style {
  std::string_view text; // static: it outlives every response
};

// A style result: 200, text/css; one with no buffer left for it is a 500.
template <>
struct body_writer<style> {
  static constexpr bool enabled = true;
  static void write(http::response& rs, const style& sheet) noexcept {
    if (rs.write(sheet.text)) {
      rs.content_type = "text/css; charset=utf-8";
      return;
    }
    rs.clear_body();
    rs.status = 500;
  }
};

} // namespace vtr::web
