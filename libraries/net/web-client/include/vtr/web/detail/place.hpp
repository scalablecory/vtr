// A web address as a client needs it, and what a request takes along when it is sent on to
// another (vtr/web/client.hpp). No I/O.
#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vtr/arena/arena.hpp>
#include <vtr/http/parser.hpp>
#include <vtr/http/prepared.hpp>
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

// `address` taken apart. A name and password in it, and its fragment, are in none of the parts:
// they are not sent. Throws: invalid_argument (bad_address), out_of_space (no_memory).
[[nodiscard]] place place_of(std::string_view address, alloc::arena& words);

// Whether a client can ask with this method: a token (RFC 9110 9.1), and not CONNECT, whose
// answer is a tunnel.
[[nodiscard]] bool is_method(std::string_view text) noexcept;
// Whether a request with this method can be sent twice without harm (RFC 9110 9.2.1): one whose
// connection turned out to be dead then is.
[[nodiscard]] bool is_safe(std::string_view method) noexcept;
// Whether a server expects a body with it, so that an empty one is said to be empty (RFC 9110
// 8.6).
[[nodiscard]] bool has_a_body(std::string_view method) noexcept;

// What is sent on after a redirect with `status`: 303 asks for the answer with GET, and so do
// 301 and 302 after a POST, as every browser does (RFC 9110 15.4).
[[nodiscard]] bool becomes_get(int status, std::string_view method) noexcept;
// Whether `status` is a redirect that a client follows by itself.
[[nodiscard]] bool is_redirect(int status) noexcept;

// Which of the program's fields go along.
struct going_along {
  bool same_origin = true; // else only those that say what the client can read, and what a body is
  bool body = true;        // else none that describes a body
};

// The program's fields as they are sent, in `words`. Throws: invalid_argument (bad_field,
// request_too_large), out_of_space (no_memory).
[[nodiscard]] http::prepared_view image_of(std::span<const http::field> fields, going_along which,
                                           alloc::arena& words);

} // namespace vtr::web::detail
