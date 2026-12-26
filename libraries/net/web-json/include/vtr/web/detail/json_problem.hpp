// The body of an RFC 9457 problem, for the three answers that have one: src/json.cpp's 400,
// src/named.cpp's for a type with an enumeration, and src/checked.cpp's 422. Each has a source
// file of its own, so that a program links the answers of its types, and no other's text.
#pragma once

#include <cstddef>
#include <string_view>
#include <vtr/web/json.hpp>

namespace vtr::web::json_detail {

[[nodiscard]] inline std::string_view detail_of(const vtr::json::read_failure& why) noexcept {
  return vtr::json::describe_without_names(why.code); // the other overload has the names
}
[[nodiscard]] inline std::string_view detail_of(const vtr::json::named_read_failure& why) noexcept {
  return vtr::json::describe(why.code);
}
[[nodiscard]] inline std::string_view detail_of(const problem& why) noexcept { return why.detail; }
[[nodiscard]] inline bool has_pointer(const vtr::json::read_failure& why) noexcept {
  return !why.pointer_lost;
}
[[nodiscard]] inline bool has_pointer(const problem&) noexcept { return true; }

// The answer `Status` with `why` as its problem; `phrase` is its reason phrase and a line
// break.
template <int Status, class Why, std::size_t N>
[[gnu::always_inline]] inline void write_as_problem(http::response& rs, const char (&phrase)[N],
                                                    const Why& why) noexcept {
  rs.clear_body();
  rs.status = Status;
  response_writer<1> out{response_sink{&rs}}; // the results' writer: one in the program
  out.begin_object();
  out.key("title");
  out.value(std::string_view(phrase, N - 2));
  out.key("status");
  out.value(Status);
  out.key("detail");
  out.value(detail_of(why));
  if (has_pointer(why)) {
    out.key("pointer");
    out.value(why.pointer);
  }
  if constexpr (requires { why.names; }) {
    if (!why.names.empty()) {
      out.key("names");
      out.value(why.names);
    }
  }
  out.end_object();
  if (out.complete()) {
    rs.content_type = "application/problem+json";
    return;
  }
  // The body does not fit, or a check()'s text is not UTF-8: the status, with its phrase.
  rs.clear_body();
  (void)rs.write(std::string_view(phrase, N - 1));
}

} // namespace vtr::web::json_detail
