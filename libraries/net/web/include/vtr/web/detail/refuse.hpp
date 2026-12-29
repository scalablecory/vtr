// How a router whose state has a refusal_handler (refusals.hpp) answers what is refused: where a
// status is decided the response is only marked, and once, when the request has its answer, the
// handler is asked for the body. The mark stands in the place of the content type
// (results.hpp's refusal_mark), so nothing is kept beside the response, and a table without
// such a state has none of this.
#pragma once

#include <concepts>
#include <cstdint>
#include <string_view>
#include <type_traits>
#include <vtr/http/handler.hpp>
#include <vtr/web/detail/heads.hpp>
#include <vtr/web/detail/invoke.hpp>
#include <vtr/web/detail/respond.hpp>
#include <vtr/web/refusals.hpp>
#include <vtr/web/results.hpp>

namespace vtr::web::detail {

template <class T>
struct is_with_status : std::false_type {};
template <class T>
struct is_with_status<with_status<T>> : std::true_type {};

// Whether an answer with this status must have a field that says more, which the answer has only
// if the refusal had the status from the start: WWW-Authenticate, Allow, Proxy-Authenticate and
// Upgrade (RFC 9110 15.5.2, 15.5.6, 15.5.8, 15.5.22).
constexpr bool needs_a_field(std::uint16_t status) noexcept {
  return status == 401 || status == 405 || status == 407 || status == 426;
}
// The status that the handler's answer gives instead of `was` (with_status's comment).
constexpr std::uint16_t status_instead(std::uint16_t was, std::uint16_t given) noexcept {
  return given < 400 || given > 599 || needs_a_field(given) ? was : given;
}

template <class T>
void write_said(http::response& rs, const T& said) noexcept {
  if constexpr (std::is_convertible_v<const T&, std::string_view>)
    if (std::string_view(said).empty())
      return;
  write_value(rs, said);
}

// Writes the body of a refusal whose fields are in `rs`, with the status there.
template <refusal_handler H>
void write_refusal(const H& handler, const refused& why, http::response& rs) noexcept {
  std::uint16_t status = why.status;
  const auto said = handler.answer_refusal(why);
  rs.clear_body();
  rs.content_type = http::default_content_type();
  rs.status = 200; // what write_value writes a body for
  if constexpr (is_with_status<std::remove_cvref_t<decltype(said)>>::value) {
    status = status_instead(status, said.status);
    write_said(rs, said.value);
  } else {
    write_said(rs, said);
  }
  const bool written = rs.status == 200 && rs.body_size() != 0;
  rs.status = status;
  if (written)
    return;
  // It said nothing, or there was no room for it: the reason phrase, where that still fits.
  rs.clear_body();
  rs.content_type = http::default_content_type();
  write_status(rs, status);
}

} // namespace vtr::web::detail
