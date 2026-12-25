// Dot-segment removal (RFC 3986 5.2.4), reference resolution (5.2) and normalization
// (6.2.2, and 6.2.3 for http and https).
//
// resolve() and normalize() write their result into the caller's arena, in one allocation
// bounded by their inputs' sizes (below), and return it as a view the arena owns. A
// result whose path would begin with "//" without an authority gets "/." in front of the
// path, so that it does not read back as an authority (RFC 3986 5.3 recomposes it
// unchanged, which is ambiguous; the WHATWG URL standard's serializer adds the same "/."):
// every result parses again with the components it was built from.
#pragma once

#include <cstddef>
#include <expected>
#include <optional>
#include <span>
#include <string_view>
#include <vtr/arena/arena.hpp>
#include <vtr/uri/uri.hpp>

namespace vtr::uri {

// Removes the "." and ".." segments of `path` (RFC 3986 5.2.4), writing the result to the
// front of `out` and returning its length. `out` holds at least path.size() bytes and may
// be `path`'s own storage: the output never runs ahead of the input. A ".." above the
// root is dropped ("/../a" is "/a").
std::size_t remove_dot_segments(std::string_view path, std::span<char> out) noexcept;

// `ref` resolved against `base` (RFC 3986 5.2.2, strict: a reference whose scheme equals
// the base's is not treated as relative) and recomposed (5.3). `base` must be a URI (a
// scheme); its fragment is ignored. The result takes at most base.size() + ref.size() + 3
// bytes of `arena`. outcome::malformed when either does not parse or the base has no
// scheme; outcome::no_room when the arena is full.
[[nodiscard]] std::expected<std::string_view, outcome>
resolve(std::string_view base, std::string_view ref, alloc::arena& arena) noexcept;

// `text` (a URI-reference) in normal form, so that two equivalent references compare
// equal as strings (RFC 3986 6.2.2):
//   - the scheme and the host in lowercase (6.2.2.1), a percent-encoding's hex digits in
//     uppercase;
//   - the percent-encoding of an unreserved character decoded (6.2.2.2);
//   - dot segments removed from the path when it is absolute or the reference has a
//     scheme or authority (6.2.2.3); a relative path's ".." keeps its meaning only against
//     a base, so it stays;
//   - for http and https (6.2.3, RFC 9110 4.2.3): an empty path with an authority is "/",
//     and an empty port or the scheme's default (80, 443) is removed.
// The result takes at most text.size() + 3 bytes of `arena`. outcome::malformed when
// `text` does not parse, outcome::no_room when the arena is full.
[[nodiscard]] std::expected<std::string_view, outcome> normalize(std::string_view text,
                                                                 alloc::arena& arena) noexcept;

// The same two, written to the front of a caller's storage, which is not the storage of an
// input: `out` holds at least base.size() + ref.size() + 3 bytes for resolve_into, and
// text.size() + 3 for normalize_into. They return the length, or std::nullopt where the arena
// forms give outcome::malformed (nothing written).
[[nodiscard]] std::optional<std::size_t> resolve_into(std::string_view base, std::string_view ref,
                                                      std::span<char> out) noexcept;
[[nodiscard]] std::optional<std::size_t> normalize_into(std::string_view text,
                                                        std::span<char> out) noexcept;

} // namespace vtr::uri
