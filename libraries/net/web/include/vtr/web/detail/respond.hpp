// The router's own responses, in plain functions (src/respond.cpp): a status with its
// reason phrase, a text body, an Allow field, and which methods a standard defines.
#pragma once

#include <cstdint>
#include <span>
#include <string_view>
#include <vtr/arena/arena.hpp>
#include <vtr/http/server.hpp>

namespace vtr::web::detail {

// The reason phrase (RFC 9110 15; 429, 507 and the other registered names) of a 4xx or
// 5xx status, with a newline: a rejection's body. A status without a phrase here gets
// "Client Error" or "Server Error".
[[nodiscard]] std::string_view reason_of(std::uint16_t code) noexcept;

// Sets `code`; a 4xx or 5xx gets its reason phrase as a text body.
void write_status(http::response& rs, std::uint16_t code) noexcept;

// 401 Unauthorized (RFC 9110 15.5.2) with its reason phrase as the body and the
// WWW-Authenticate field (RFC 9110 11.6.1) holding `challenge` (results.hpp's
// unauthorized_t). A response with no room for the field is a 500 with its reason instead:
// a 401 without its challenge is not a valid response.
void write_unauthorized(http::response& rs, std::string_view challenge) noexcept;

// Makes `word` and a newline the body of a refusal with status `code`, unless there is no word,
// or the response has another status by now (write_unauthorized's 500).
void write_word(http::response& rs, std::uint16_t code, std::string_view word) noexcept;

// 503 with its reason phrase and Retry-After: `retry_after_s` rounded up to a power of two
// (at least 1, at most 2^17), from a constant table (results.hpp's unavailable_t).
void write_unavailable(http::response& rs, std::uint32_t retry_after_s) noexcept;

// Writes `text` as the body; a 500 with an empty body when it does not fit.
void write_text(http::response& rs, std::string_view text) noexcept;

// Makes a written 200 a 201 with a Location field (RFC 9110 15.3.2, 10.2.2) holding
// `location`, which must outlive the response. A location holding a byte no URI-reference
// holds (RFC 3986 2: CR, LF, NUL, a space or a raw non-ASCII byte included, or a '%' not
// starting an escape), or no room for the field, makes the response a 500 with its reason
// as the body instead: a 201 that lost its Location would name the request's target as
// the resource created.
void write_location(http::response& rs, std::string_view location) noexcept;

// Adds "Allow: GET, HEAD, ..." for the methods whose bit is set in `bits` (bit i is
// methods[i]), the value built in `arena`. False when no bit is set, the arena cannot hold
// it, or the response has no room for another field.
bool write_allow(http::response& rs, std::uint32_t bits, std::span<const std::string_view> methods,
                 alloc::arena& arena) noexcept;

// Whether RFC 9110 9.3 (GET, HEAD, POST, PUT, DELETE, CONNECT, OPTIONS, TRACE) or RFC 5789
// (PATCH) defines `method`, compared with case (RFC 9110 9.1): the router answers 501 for
// any other method no route names.
[[nodiscard]] bool standard_method(std::string_view method) noexcept;

// Looks for the header field `name` (in lower case) in `head`: 0, with its value and whether
// it is there, or 400 when it is there twice.
[[nodiscard]] std::uint16_t find_field(const http::request_head& head, std::string_view name,
                                       std::string_view& out_value, bool& out_present) noexcept;

} // namespace vtr::web::detail
