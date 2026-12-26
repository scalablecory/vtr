// Where a web client goes when a server answers with a redirect (RFC 9110 10.2.2 and 15.4;
// decision 0261):
//
//   const auto next = uri::follow_redirect(address, *answer.field("Location"), arena);
//   if (next && !next->same_origin)
//     // Authorization and Cookie stay behind
//
// The server that is asked chooses the address, so this trusts nothing of it: only http and
// https are gone to, never from https to http, and a name and password in it are dropped.
// Counting the redirects, and which method the next request has, are the client's.
#pragma once

#include <cstdint>
#include <expected>
#include <string_view>
#include <vtr/arena/arena.hpp>

namespace vtr::uri {

// Where a redirect leads: a whole http or https address with a host and without a name and
// password, in the arena that follow_redirect was given.
struct redirect {
  std::string_view address;
  // Whether it is still the origin that the redirect came from (uri::same_origin). What was
  // meant for that one only, a password or a cookie, is not sent to another.
  bool same_origin = false;
};

// Why a redirect is not followed: a value, as the server chooses what it sends.
enum class redirect_refusal : std::uint8_t {
  malformed,    // `location` is no address, has no host, or a port that is none
  other_scheme, // it leads to something that is neither http nor https
  insecure,     // it leads from https to http
  no_room,      // the arena is full
};

// The address that `location`, the Location field of an answer, means behind `from`, the
// address that was asked: resolved against it (RFC 3986 5.2), and with the fragment of `from`
// when it has none of its own (RFC 9110 10.2.2). Its escapes stay as they are, since a signed
// address is one byte for byte. `from` is a whole http or https address; malformed otherwise.
// Takes at most 2 * (from.size() + location.size()) + 6 bytes of `arena`.
[[nodiscard]] std::expected<redirect, redirect_refusal>
follow_redirect(std::string_view from, std::string_view location, alloc::arena& arena) noexcept;

} // namespace vtr::uri
