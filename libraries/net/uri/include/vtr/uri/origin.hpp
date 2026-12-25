// Whether two addresses have one origin, and a link that may not leave its site (RFC 6454,
// RFC 9110 4.2.4; decision 0255 items 15 and 16).
//
// Browsers read some addresses otherwise than RFC 3986 does (the WHATWG URL standard: a
// backslash is a slash, tabs and line breaks are removed, "https:///x" has a host, 127.1 is
// 127.0.0.1). What this header promises holds for them too: a yes of `same_origin` means
// that a browser which takes both addresses gives them one origin. Its no can be too careful:
// where a browser would find two spellings of one host, and this compares their text.
#pragma once

#include <cstdint>
#include <expected>
#include <optional>
#include <string_view>
#include <vtr/arena/arena.hpp>
#include <vtr/uri/uri.hpp>

namespace vtr::uri {

// The port that `scheme` (in any case) uses when none is written: 80 for http and ws, 443 for
// https and wss, 21 for ftp. std::nullopt for any other.
[[nodiscard]] std::optional<std::uint16_t> usual_port(std::string_view scheme) noexcept;

// Whether `one` and `other` have the same origin (RFC 6454 4 and 5): the same scheme, host and
// port. Capitals do not matter in scheme and host, an escaped letter is the letter, and a port
// that is not written is the scheme's usual one. A name and password before the host are no
// part of an origin, and do not matter: see `resolve_same_origin` for a link that may not have
// them.
// False for what has no such origin, compared with itself too: a text that is no address,
// one without a scheme or host, a scheme but http, https, ws, wss and ftp (`file:`, `data:`),
// and a port over 65535.
[[nodiscard]] bool same_origin(std::string_view one, std::string_view other) noexcept;

// Whether `whole`, an address with a scheme, is on `home`'s site: same_origin, and no name and
// password before its host. What resolve_same_origin asks of the address it has put together;
// for a link as a stranger wrote it, call that instead.
[[nodiscard]] bool stays_on(std::string_view home, std::string_view whole) noexcept;

// `link`, which a stranger may have written, put together with `home` and normalized, when it
// stays on `home`'s site: a whole address, in `arena`, and the only thing to be sent on; the
// link itself may mean something else to a browser. outcome::malformed when it is no address,
// has another origin than `home`, or has a name and password before its host (RFC 9110 4.2.4:
// treat it as an error, it hides where the link goes); and for a `home` with no origin.
// outcome::no_room when the arena is full. It takes at most 2 * (home.size() + link.size()) + 9
// bytes of it.
[[nodiscard]] std::expected<std::string_view, outcome>
resolve_same_origin(std::string_view home, std::string_view link, alloc::arena& arena) noexcept;

} // namespace vtr::uri
