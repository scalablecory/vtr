// What is wrong with an address that `parse` refused, and where: for a person, after the
// refusal. A server that answers 400 needs none of it, and does not link it.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

namespace vtr::uri {

// What an address cannot have.
enum class fault : std::uint8_t {
  character, // a byte that may not stand there unescaped: a space, a backslash, a letter
             // outside ASCII
  escape,    // a '%' without two hex digits behind it
  scheme,    // a ':' before the first '/' behind what is no scheme
  ip,        // brackets that hold no IPv6 address, or do not close
  port,      // a port that is no number
};

// The first thing wrong with an address, and the offset of the byte that it begins with.
struct mistake {
  fault what = fault::character;
  std::size_t offset = 0;
  friend bool operator==(const mistake&, const mistake&) = default;
};

// What is wrong with `text`; empty exactly when `parse` takes it. All bytes before the offset
// are ones that an address may have.
[[nodiscard]] std::optional<mistake> find_mistake(std::string_view text) noexcept;

// A static English description: "a port that is no number".
[[nodiscard]] const char* describe(fault what) noexcept;

} // namespace vtr::uri
