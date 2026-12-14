// Route predicates: what a request must carry, besides its method and path, for a route to
// take it. Each is a type given after a route's handler:
//
//   web::post<"/todos", add, web::content_type<"application/json">>
//   web::get<"/items", items_json, web::accepts<"application/json">>
//   web::get<"/items", items_v2, web::header<"x-api-version", "2">>
//
// A route whose path and method match but whose predicate refuses the request answers the
// predicate's status (415 for content_type, 406 for accepts, 404 for the others, or the
// one given to header) unless another route takes the request. Names and media types are
// written in lower case and compared without case; values compare as bytes, but a
// content_type compares the media type before any ';' and an accepts is negotiated (RFC
// 9110 12.5.1). The router reads each field it needs once per request, and a table with
// no field predicate has no field loop (router.hpp). A malformed name or value is a
// compile error.
#pragma once

#include <concepts>
#include <cstdint>
#include <string_view>
#include <vtr/web/detail/pattern.hpp>

namespace vtr::web {

namespace detail {
// A field value a predicate may require: no CR, LF or NUL (RFC 9110 5.5).
constexpr bool is_field_value(std::string_view v) noexcept {
  for (const char c : v)
    if (c == '\r' || c == '\n' || c == '\0')
      return false;
  return true;
}
// "type/subtype", both lower-case tokens without '*' (a route names one media type).
constexpr bool is_media_type(std::string_view v) noexcept {
  const std::size_t slash = v.find('/');
  if (slash == std::string_view::npos || v.find('*') != std::string_view::npos)
    return false;
  return is_lower_token(v.substr(0, slash)) && is_lower_token(v.substr(slash + 1));
}
// A host name as a Host field carries it, without a port: lower case, no ':' outside an
// IPv6 literal's brackets, no '/', '?', '#', '@' or space.
constexpr bool is_host_name(std::string_view v) noexcept {
  if (v.empty())
    return false;
  const bool literal = v.front() == '[';
  if (literal && v.back() != ']')
    return false;
  for (const char c : v)
    if ((c >= 'A' && c <= 'Z') || c == '/' || c == '?' || c == '#' || c == '@' || c == ' ' ||
        (c == ':' && !literal) || c <= 0x20 || c == 0x7f)
      return false;
  return true;
}
} // namespace detail

// The field `Name` present with exactly the value `Value` (its first occurrence); `Fail`
// is the status when it is not. Content-Type, Accept and Host have predicates of their
// own and are refused here.
template <fixed_string Name, fixed_string Value, std::uint16_t Fail = 404>
struct header {
  static_assert(detail::is_lower_token(Name.view()),
                "web::header: the field name is a lower-case token");
  static_assert(Name.view() != "content-type" && Name.view() != "accept" &&
                    Name.view() != "host",
                "web::header: use web::content_type, web::accepts or web::host");
  static_assert(detail::is_field_value(Value.view()), "web::header: a value has no CR, LF or NUL");
  static_assert(Fail >= 400 && Fail <= 599, "web::header: the failure status is 4xx or 5xx");
  static constexpr detail::predicate_info info{detail::predicate_kind::header, Name.view(),
                                               Value.view(), Fail};
};

// A Content-Type whose media type (before any ';', without case) is `Type`; 415 otherwise,
// a request without one included.
template <fixed_string Type>
struct content_type {
  static_assert(detail::is_media_type(Type.view()),
                "web::content_type: a lower-case \"type/subtype\" without '*'");
  static constexpr detail::predicate_info info{detail::predicate_kind::content_type,
                                               "content-type", Type.view(), 415};
};

// A response of media type `Type` that the Accept field allows (RFC 9110 12.5.1: the most
// specific range that matches gives its weight, and weight 0 refuses); a request without
// Accept allows any. 406 when it refuses. Routes that differ only by their accepts form a
// negotiated group: the router takes the one with the highest weight, the first declared
// among equals.
template <fixed_string Type>
struct accepts {
  static_assert(detail::is_media_type(Type.view()),
                "web::accepts: a lower-case \"type/subtype\" without '*'");
  static constexpr detail::predicate_info info{detail::predicate_kind::accepts, "accept",
                                               Type.view(), 406};
};

// A request for host `Name` (the Host field, or an absolute-form target's authority),
// compared without case and without its port; 404 otherwise.
template <fixed_string Name>
struct host {
  static_assert(detail::is_host_name(Name.view()),
                "web::host: a lower-case host name or IP literal, without a port");
  static constexpr detail::predicate_info info{detail::predicate_kind::host, "host", Name.view(),
                                               404};
};

// The query parameter `Name` (its first occurrence) present with value `Value`, both
// compared as they decode (form-encoded: '+' is a space); 404 otherwise.
template <fixed_string Name, fixed_string Value>
struct query_is {
  static_assert(!Name.view().empty(), "web::query_is: a parameter has a name");
  static constexpr detail::predicate_info info{detail::predicate_kind::query, Name.view(),
                                               Value.view(), 404};
};

// A route predicate: a type with a static `info` describing it.
template <class P>
concept predicate = requires {
  { P::info } -> std::convertible_to<const detail::predicate_info&>;
};

} // namespace vtr::web
