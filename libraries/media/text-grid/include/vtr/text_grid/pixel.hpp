// Pixels for the text grid: a framebuffer described by its caller (`framebuffer_view`), a
// pixel format given as channel masks (`pixel_format`, which covers UEFI GOP's three:
// PixelRedGreenBlueReserved8BitPerColor, PixelBlueGreenRedReserved8BitPerColor and
// PixelBitMask, UEFI 2.10 12.9), and the grid's fixed 16-colour palette in sRGB, converted
// once to the framebuffer's format (decision 0108, item 26). Header only, no allocation.
#pragma once

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <initializer_list>

namespace vtr::text_grid {

// An sRGB colour, 8 bits a channel.
struct rgb {
  std::uint8_t red = 0, green = 0, blue = 0;
  friend constexpr bool operator==(const rgb&, const rgb&) = default;
};

// Where red, green and blue sit in a pixel's value, and the pixel's size. A pixel is
// `bytes` bytes, least significant first in memory (GOP's framebuffers are little-endian);
// each mask is one contiguous run of 1 to 8 bits inside them, and no two overlap. Bits in
// no mask (GOP's reserved bits) are written as 0.
struct pixel_format {
  std::uint32_t red_mask = 0, green_mask = 0, blue_mask = 0;
  std::uint8_t bytes = 4; // 1 to 4

  // Whether the masks and size are as described above.
  [[nodiscard]] constexpr bool valid() const noexcept {
    if (bytes < 1 || bytes > 4)
      return false;
    const std::uint64_t inside = (std::uint64_t{1} << (8u * bytes)) - 1;
    for (const std::uint32_t m : {red_mask, green_mask, blue_mask}) {
      if (m == 0 || (m & ~inside) != 0 || std::popcount(m) > 8)
        return false;
      const std::uint32_t run = m >> std::countr_zero(m);
      if ((run & (run + 1)) != 0) // not one contiguous run
        return false;
    }
    return (red_mask & green_mask) == 0 && (red_mask & blue_mask) == 0 &&
           (green_mask & blue_mask) == 0;
  }

  // `value` as a pixel value: each channel scaled from 8 bits to its mask's width, rounded
  // to the nearest, and shifted into place. Meaningful only for a valid format.
  [[nodiscard]] constexpr std::uint32_t encode(rgb value) const noexcept {
    return channel(value.red, red_mask) | channel(value.green, green_mask) |
           channel(value.blue, blue_mask);
  }

  friend constexpr bool operator==(const pixel_format&, const pixel_format&) = default;

private:
  static constexpr std::uint32_t channel(std::uint8_t value, std::uint32_t mask) noexcept {
    if (mask == 0)
      return 0;
    const int shift = std::countr_zero(mask);
    const std::uint32_t top = mask >> shift; // 2^width - 1
    return ((value * top + 127u) / 255u) << shift;
  }
};

// GOP's PixelRedGreenBlueReserved8BitPerColor: red in the first byte.
inline constexpr pixel_format rgbx_8888{0x0000ffu, 0x00ff00u, 0xff0000u, 4};
// GOP's PixelBlueGreenRedReserved8BitPerColor: blue in the first byte (QEMU's VGA and
// ramfb).
inline constexpr pixel_format bgrx_8888{0xff0000u, 0x00ff00u, 0x0000ffu, 4};

// A framebuffer the caller owns: `height` lines of `width` pixels, each line `stride`
// pixels after the one before. The grid writes only the pixels of that rectangle, never
// the `stride - width` pixels past a line's end, and never reads any. `base` must stay
// mapped and writable while a grid draws into it.
struct framebuffer_view {
  std::byte* base = nullptr;
  std::uint32_t width = 0, height = 0;
  std::uint32_t stride = 0; // pixels from one line's start to the next's, at least width
  pixel_format format{};

  // Whether it describes a framebuffer: a base, a size of at least one pixel, a stride of
  // at least the width and a valid format.
  [[nodiscard]] constexpr bool valid() const noexcept {
    return base != nullptr && width != 0 && height != 0 && stride >= width && format.valid();
  }
  // The bytes from `base` the view spans: every line but the last at its stride, the last
  // to its width.
  [[nodiscard]] constexpr std::uint64_t span_bytes() const noexcept {
    if (height == 0)
      return 0;
    return ((std::uint64_t{height} - 1) * stride + width) * format.bytes;
  }
};

// The palette's 16 colours, named as the ANSI terminal colours (SGR 30 to 37 and 90 to 97)
// so a console and a display can share one choice of colour per message.
enum class color : std::uint8_t {
  black,
  red,
  green,
  yellow,
  blue,
  magenta,
  cyan,
  white,
  bright_black,
  bright_red,
  bright_green,
  bright_yellow,
  bright_blue,
  bright_magenta,
  bright_cyan,
  bright_white,
};
inline constexpr std::size_t palette_size = 16;

// The fixed palette, sRGB, indexed by `color`. Chosen to read on black: every entry differs
// from every other in a format of at least 4 bits a channel (text_grid_test checks 4-4-4,
// 5-5-5, 5-6-5 and both 8-8-8 orders). tools/test-runner/screen_text.py holds the same
// table: change both.
inline constexpr std::array<rgb, palette_size> palette{{
    {0x12, 0x12, 0x12}, // black
    {0xcc, 0x33, 0x33}, // red
    {0x33, 0xaa, 0x44}, // green
    {0xcc, 0xaa, 0x22}, // yellow
    {0x33, 0x66, 0xcc}, // blue
    {0xaa, 0x44, 0xaa}, // magenta
    {0x22, 0xaa, 0xaa}, // cyan
    {0xcc, 0xcc, 0xcc}, // white
    {0x66, 0x66, 0x66}, // bright black
    {0xff, 0x55, 0x55}, // bright red
    {0x55, 0xee, 0x66}, // bright green
    {0xff, 0xee, 0x55}, // bright yellow
    {0x66, 0x99, 0xff}, // bright blue
    {0xee, 0x77, 0xee}, // bright magenta
    {0x55, 0xee, 0xee}, // bright cyan
    {0xff, 0xff, 0xff}, // bright white
}};

// A cell's colours: the glyph's ink and the rest of the cell.
struct attribute {
  color foreground = color::white;
  color background = color::black;
  friend constexpr bool operator==(const attribute&, const attribute&) = default;
};

} // namespace vtr::text_grid
