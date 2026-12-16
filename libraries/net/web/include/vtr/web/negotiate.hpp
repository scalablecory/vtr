// Media types and proactive negotiation (RFC 9110 8.3.1, 12.4.2, 12.5.1), as route
// predicates use them; usable on their own.
//
// An Accept field value is a list of media ranges ("type/subtype", "type/*" or "*/*"), each
// with optional parameters and a weight "q=" (0 to 1, at most three decimals; 1 when
// absent). The weight a response type gets is that of the most specific range that
// matches it (an exact type over "type/*" over "*/*"; the first among equals). A range
// carrying parameters other than its weight matches only a type with those parameters, so
// it matches none of the parameterless types a route names. An element that does not
// parse (no '/', a bad weight) is ignored, as a recipient may ignore what it does not
// understand; nothing here fails or allocates. The text is a peer's: parsed in one pass,
// never trusted for a length.
#pragma once

#include <cstdint>
#include <span>
#include <string_view>

namespace vtr::web {

// A weight in thousandths: 0 (not acceptable) to 1000 (q=1).
using weight = std::uint16_t;
inline constexpr weight full_weight = 1000;

// How an Accept value rates one media type: the specificity of the range that matched it
// (0: none matched, 1: "*/*", 2: "type/*", 3: the type itself) and that range's weight.
struct accept_match {
  std::uint8_t specificity = 0;
  weight value = 0;
};

// How the Accept field value `accept` rates `type` ("type/subtype", without parameters;
// compared without case).
[[nodiscard]] accept_match match_accept(std::string_view accept, std::string_view type) noexcept;

// How `accept` rates each of `types`, as match_accept rates one, in one pass over the value
// (each element parsed once), into out[k] for types[k]: a range more specific than out[k]
// replaces it, so ratings start as {} and a list split across fields (RFC 9110 5.3) is
// rated by calling it on each in turn, the first among equals kept. `out` holds at least
// types.size() ratings; those past it are left alone.
void match_accepts(std::string_view accept, std::span<const std::string_view> types,
                   std::span<accept_match> out) noexcept;

// The weight `accept` gives `type`: that of the most specific matching range, 0 when none
// matches.
[[nodiscard]] inline weight accept_weight(std::string_view accept, std::string_view type) noexcept {
  return match_accept(accept, type).value;
}

// A Content-Type value's media type: the text before any ';', without surrounding space or
// tab ("Application/JSON; charset=utf-8" gives "Application/JSON").
[[nodiscard]] std::string_view media_type_of(std::string_view content_type) noexcept;

// Whether two ASCII strings are equal without case.
[[nodiscard]] bool equal_without_case(std::string_view first, std::string_view second) noexcept;

} // namespace vtr::web
