// A UUID as text (vtr/audio_effect/knobs.hpp, `about::id`), read when the program is compiled.
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

namespace vtr::audio_effect::detail {
// The 16 bytes of a UUID in the order of its digits, or nothing if the text is none.
constexpr std::optional<std::array<std::uint8_t, 16>> read_id(std::string_view text) {
  if (text.size() != 36)
    return std::nullopt;
  std::array<std::uint8_t, 16> made{};
  std::size_t digits = 0;
  for (std::size_t i = 0; i < text.size(); ++i) {
    const char c = text[i];
    if (i == 8 || i == 13 || i == 18 || i == 23) {
      if (c != '-')
        return std::nullopt;
      continue;
    }
    const int value = c >= '0' && c <= '9'   ? c - '0'
                      : c >= 'a' && c <= 'f' ? c - 'a' + 10
                      : c >= 'A' && c <= 'F' ? c - 'A' + 10
                                             : -1;
    if (value < 0)
      return std::nullopt;
    made[digits / 2] = static_cast<std::uint8_t>(made[digits / 2] << 4 | value);
    ++digits;
  }
  return made;
}

template <class Effect>
constexpr std::array<std::uint8_t, 16> id_of() {
  constexpr auto id = read_id(Effect::about.id);
  static_assert(id.has_value(), "the effect's id is a UUID, such as uuidgen prints: "
                                "0b6f7c1e-52a4-4d0e-9d0a-3f1f6a2f8c11");
  return id.value_or(std::array<std::uint8_t, 16>{});
}
} // namespace vtr::audio_effect::detail
