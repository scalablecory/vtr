// A web address as a client needs it, and what a request takes along when it is sent on to
// another (vtr/web/client.hpp). No I/O.
#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string_view>
#include <vtr/arena/arena.hpp>
#include <vtr/http/parser.hpp>
#include <vtr/http/prepared.hpp>
#include <vtr/time/time.hpp>
#include <vtr/web/client_error.hpp>

namespace vtr::web::detail {

// Whom to ask, and for what: views of the address, but for a target that had to be made.
struct place {
  bool secure = false;     // https
  std::uint16_t port = 0;  // the one that is written, or the scheme's
  std::string_view name;   // to look up and to check a certificate for: no brackets
  std::string_view host;   // the Host field: as written, with a port that is not the scheme's
  std::string_view target; // the path, "/" for none, and the query
};

// `address` taken apart, or bad_address or no_memory: a server gives addresses too. A name and
// password in it, and its fragment, are in none of the parts: they are not sent. A host with an
// escape (%6c) is none: whoever looks it up, and whoever compares origins, sees the same name.
[[nodiscard]] std::expected<place, error> place_of(std::string_view address,
                                                   alloc::arena& words) noexcept;

// The most that the head of a request may be.
inline constexpr std::size_t max_request_head = 8192;
// How large it is at most with these parts, with the length of a body.
[[nodiscard]] std::size_t head_bytes(std::string_view method, const place& to,
                                     const http::prepared_view& image) noexcept;

// Whether a client can ask with this method: a token (RFC 9110 9.1), and neither CONNECT, whose
// answer is a tunnel, nor TRACE, which has no body and repeats secrets (9.3.8).
[[nodiscard]] bool is_method(std::string_view text) noexcept;
// Whether a request with this method can be sent twice without harm (RFC 9110 9.2.1): one whose
// connection turned out to be dead then is.
[[nodiscard]] bool is_safe(std::string_view method) noexcept;
// Whether a server expects a body with it, so that an empty one is said to be empty (RFC 9110
// 8.6).
[[nodiscard]] bool has_a_body(std::string_view method) noexcept;

// For how long after an answer a connection can be used again, by the server's Keep-Alive field
// ("timeout=5, max=100"): a second less than it says, or half of two seconds or less, as the
// next request is under way for a while. Nothing when the field says nothing of it.
[[nodiscard]] std::optional<time::duration> announced_pause(std::string_view field) noexcept;

// What is sent on after a redirect with `status`: 303 asks for the answer with GET, and so do
// 301 and 302 after a POST, as every browser does (RFC 9110 15.4).
[[nodiscard]] bool becomes_get(int status, std::string_view method) noexcept;
// Whether `status` is a redirect that a client follows by itself.
[[nodiscard]] bool is_redirect(int status) noexcept;

// The status of an answer that begins with `text`, behind the 1xx heads before it; 0 while that
// cannot be said.
[[nodiscard]] int early_status(std::string_view text) noexcept;

// Which of the program's fields go along.
struct going_along {
  bool same_origin = true; // else only those that say what the client can read, and what a body is
  bool body = true;        // else none that describes a body
};

// The program's fields as they are sent, in `words`. Refused are those that the client writes
// itself, those that are about the connection and not the request (RFC 9110 7.6.1), Expect and
// Trailer, which promise what the client does not do, and values with control characters
// (5.5). Throws: invalid_argument (bad_field, request_too_large), out_of_space (no_memory).
[[nodiscard]] http::prepared_view image_of(std::span<const http::field> fields, going_along which,
                                           alloc::arena& words);

} // namespace vtr::web::detail
