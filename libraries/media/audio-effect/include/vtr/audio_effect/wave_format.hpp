// How Windows describes a sound: the bytes of a WAVEFORMATEX, or of a WAVEFORMATEXTENSIBLE,
// read and written without Windows' headers. (`wav` reads the same structure in a file, where
// other sizes and more kinds of samples count.)
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vtr/audio/effects.hpp>
#include <vtr/core/endian.hpp>

namespace vtr::audio_effect {
// What such a structure says of a sound, as far as an effect asks.
struct wave_format {
  std::uint32_t rate = 0; // frames a second
  std::uint16_t channels = 0;
  bool float32 = false;       // or numbers of another kind
  std::uint32_t speakers = 0; // a bit for each loudspeaker, dwChannelMask; 0 if it is not told

  [[nodiscard]] constexpr audio::form form() const noexcept {
    return {.rate = static_cast<double>(rate), .channels = channels};
  }
  bool operator==(const wave_format&) const = default;
};

inline constexpr std::size_t wave_format_bytes = 18;       // WAVEFORMATEX
inline constexpr std::size_t wave_format_most_bytes = 40;  // WAVEFORMATEXTENSIBLE
inline constexpr std::uint16_t wave_most_channels = 16383; // whose frame has a 16-bit size

namespace detail {
// KSDATAFORMAT_SUBTYPE_IEEE_FLOAT, as it lies in memory.
inline constexpr std::array<unsigned char, 16> float_subtype{3,    0, 0, 0,    0, 0,    0x10, 0,
                                                             0x80, 0, 0, 0xaa, 0, 0x38, 0x9b, 0x71};
inline constexpr std::uint16_t float_tag = 3, extensible_tag = 0xfffe;
} // namespace detail

// How many bytes a structure has that begins with these `wave_format_bytes`.
[[nodiscard]] constexpr std::size_t
wave_format_size(std::span<const std::byte, wave_format_bytes> head) noexcept {
  // The size field of another kind (cbSize) need not be set: nothing behind it is read.
  return load_le16(head.data()) == detail::extensible_tag && load_le16(head.data() + 16) >= 22
             ? wave_format_most_bytes
             : wave_format_bytes;
}

// Nothing for bytes that describe no sound: too few of them, no rate, no channels, or more
// than `wave_most_channels`. Whatever is not plain 32-bit floats is `float32 = false`.
[[nodiscard]] constexpr std::optional<wave_format>
read_wave_format(std::span<const std::byte> from) noexcept {
  if (from.size() < wave_format_bytes)
    return std::nullopt;
  const auto tag = load_le16(from.data());
  wave_format is{.rate = load_le32(from.data() + 4), .channels = load_le16(from.data() + 2)};
  if (is.rate == 0 || is.channels == 0 || is.channels > wave_most_channels)
    return std::nullopt;
  bool real = tag == detail::float_tag;
  if (tag == detail::extensible_tag) {
    if (from.size() < wave_format_most_bytes || load_le16(from.data() + 16) < 22)
      return std::nullopt;
    is.speakers = load_le32(from.data() + 20);
    real = load_le16(from.data() + 18) == 32;
    for (std::size_t i = 0; i < detail::float_subtype.size(); ++i)
      real = real && std::to_integer<unsigned>(from[24 + i]) == detail::float_subtype[i];
  }
  is.float32 =
      real && load_le16(from.data() + 14) == 32 && load_le16(from.data() + 12) == 4 * is.channels;
  return is;
}

// The same rate, channels and loudspeakers in 32-bit floats, as a WAVEFORMATEXTENSIBLE.
[[nodiscard]] constexpr std::array<std::byte, wave_format_most_bytes>
float32_format(const wave_format& like) noexcept {
  std::array<std::byte, wave_format_most_bytes> out{};
  const auto frame = static_cast<std::uint16_t>(4 * like.channels);
  store_le16(out.data(), detail::extensible_tag);
  store_le16(out.data() + 2, like.channels);
  store_le32(out.data() + 4, like.rate);
  store_le32(out.data() + 8, like.rate * frame); // a hint, modulo 2^32
  store_le16(out.data() + 12, frame);
  store_le16(out.data() + 14, 32);
  store_le16(out.data() + 16, 22);
  store_le16(out.data() + 18, 32);
  store_le32(out.data() + 20, like.speakers);
  for (std::size_t i = 0; i < detail::float_subtype.size(); ++i)
    out[24 + i] = static_cast<std::byte>(detail::float_subtype[i]);
  return out;
}
} // namespace vtr::audio_effect
