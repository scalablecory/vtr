// The router's own responses, in plain functions (src/respond.cpp): a status with its
// reason phrase, a text body, an Allow field, and which methods a standard defines.
#pragma once

#include <cstdint>
#include <span>
#include <string_view>
#include <vtr/allocators/arena_ref.hpp>
#include <vtr/http/server.hpp>

namespace vtr::web::detail {

// The reason phrase (RFC 9110 15) of a 4xx or 5xx status, with a newline: a rejection's
// body. A status without a phrase here gets "Client Error" or "Server Error".
[[nodiscard]] std::string_view reason_of(std::uint16_t code) noexcept;

// Sets `code`; a 4xx or 5xx gets its reason phrase as a text body.
void write_status(http::response& rs, std::uint16_t code) noexcept;

// Writes `text` as the body; a 500 with an empty body when it does not fit.
void write_text(http::response& rs, std::string_view text) noexcept;

// Adds "Allow: GET, HEAD, ..." for the methods whose bit is set in `bits` (bit i is
// methods[i]), the value built in `arena`. False when no bit is set, the arena cannot hold
// it, or the response has no room for another field.
bool write_allow(http::response& rs, std::uint32_t bits, std::span<const std::string_view> methods,
                 alloc::arena_ref arena) noexcept;

// Whether RFC 9110 9.3 (GET, HEAD, POST, PUT, DELETE, CONNECT, OPTIONS, TRACE) or RFC 5789
// (PATCH) defines `method`, compared with case (RFC 9110 9.1): the router answers 501 for
// any other method no route names.
[[nodiscard]] bool standard_method(std::string_view method) noexcept;

} // namespace vtr::web::detail
