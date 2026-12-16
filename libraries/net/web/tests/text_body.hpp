// A body parameter of the tests' own (bind.hpp's body_parameter): the whole request body as
// text, as an adapter such as web-json's reads it, never refused. Shared by web's tests of
// body routes (web_pull_test, web_h2_test, web_serve_test).
#pragma once

#include <cstdint>
#include <string_view>
#include <vtr/http/server.hpp>
#include <vtr/web/bind.hpp>

namespace web_testing {

// The body a route bound, borrowed from the request.
struct text_body {
  std::string_view text;
};

} // namespace web_testing

template <>
struct vtr::web::body_parameter<web_testing::text_body> {
  static constexpr bool enabled = true;
  static std::uint16_t read(const vtr::http::request& rq, vtr::http::response& /*rs*/,
                            web_testing::text_body& out) noexcept {
    out.text = {reinterpret_cast<const char*>(rq.body.data()), rq.body.size()};
    return 0;
  }
};
