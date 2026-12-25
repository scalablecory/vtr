// Percent-encoding (RFC 3986 2.1): a text of any bytes as one part of an address.
//
// Two forms, chosen by `plus` (percent.hpp):
// - `plus::literal`: every byte but the unreserved characters (2.3: letters, digits, "-", ".",
//   "_", "~") becomes an escape, a space "%20". The result is right in every part of an
//   address, and every reader decodes it to the same bytes. The standard would let some
//   reserved characters stand in some parts; this always escapes them.
// - `plus::space`: what a browser's form sends, the application/x-www-form-urlencoded
//   serializer of the WHATWG URL standard to the byte: a space is "+", "*" stays, "~" is
//   "%7E". For a query or a form's body alone.
// The hex digits are capitals (2.1), a zero byte is "%00", and what is no UTF-8 is escaped byte
// by byte.
#pragma once

#include <cstddef>
#include <expected>
#include <span>
#include <string_view>
#include <vtr/arena/arena.hpp>
#include <vtr/uri/percent.hpp>

namespace vtr::uri {

// The length of `text` encoded: at most three times its own.
[[nodiscard]] std::size_t encoded_size(std::string_view text, plus mode = plus::literal) noexcept;

// Encodes `text` into the front of `out`, which holds at least encoded_size(text, mode) bytes
// and is not `text`'s own storage; returns the encoded length.
std::size_t encode_into(std::string_view text, std::span<char> out,
                        plus mode = plus::literal) noexcept;

// `text` encoded: `text` itself when nothing in it is to be escaped, else a copy in `arena`,
// which must outlive the result. outcome::no_room when the arena cannot hold it.
[[nodiscard]] std::expected<std::string_view, outcome>
encode(std::string_view text, alloc::arena& arena, plus mode = plus::literal) noexcept;

} // namespace vtr::uri
