// Fuzzes the text grid with any bytes as text: the view (size, stride, pixel format, scale 1 or 2)
// comes from the first bytes, then each op writes, sets the status, ends a line or paints. The
// framebuffer is allocated at exactly the view's span (ASan sees any write past it), and
// the pixels between each line's width and its stride must keep their sentinel. Nothing
// throws: the view is chosen valid and the storage exact.
#include <cstdint>
#include <string_view>
#include <vector>
#include <vtr/text_grid/grid.hpp>

using namespace vtr::text_grid;

namespace {
constexpr pixel_format formats[] = {
    bgrx_8888,
    rgbx_8888,
    {0xf800u, 0x07e0u, 0x001fu, 2},
    {0x0000ffu, 0x00ff00u, 0xff0000u, 3},
    {0xe0u, 0x1cu, 0x03u, 1},
};
constexpr std::byte sentinel{0x5a};
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size < 5)
    return 0;
  const pixel_format format = formats[data[0] % std::size(formats)];
  // Bit 6 of the fourth byte selects a view at scale 2 (2560 by 1440 and up to 63 pixels
  // more each way), so the scaled paint loops are fuzzed too; else scale 1.
  const bool scaled = (data[3] & 0x40) != 0;
  const std::uint32_t width =
      scaled ? 2 * scale_width + data[1] % 64u : 64 + data[1] * 3u; // 64 to 829: 8 to 103 columns
  const std::uint32_t height =
      scaled ? 2 * scale_height + data[2] % 64u : 32 + data[2] * 2u; // 32 to 542: 2 to 33 rows
  const std::uint32_t stride = width + data[3] % 8u;
  const std::uint8_t seed = data[4];
  data += 5;
  size -= 5;
  std::vector<std::byte> fb(((std::size_t{height} - 1) * stride + width) * format.bytes, sentinel);
  const framebuffer_view view{fb.data(), width, height, stride, format};
  std::vector<cell> cells(cells_needed(view));
  grid g(view, cells);
  if (g.layout().scale != (scaled ? 2u : 1u))
    __builtin_trap();
  const auto padding_intact = [&] {
    for (std::uint32_t y = 0; y + 1 < height; ++y)
      for (std::size_t b = std::size_t{width} * format.bytes;
           b < std::size_t{stride} * format.bytes; ++b)
        if (fb[std::size_t{y} * stride * format.bytes + b] != sentinel)
          return false;
    return true;
  };
  attribute attr{static_cast<color>(seed & 15), static_cast<color>(seed >> 4)};
  while (size > 0) {
    const std::uint8_t op = data[0];
    const std::size_t n = size > 1 ? data[1] % 48u : 0;
    const std::size_t take = 2 + n <= size ? n : (size > 2 ? size - 2 : 0);
    const std::string_view text(reinterpret_cast<const char*>(data) + (size >= 2 ? 2 : size), take);
    switch (op % 5) {
    case 0:
      g.write(text, attr);
      break;
    case 1:
      g.status(text, attr);
      break;
    case 2:
      g.end_line();
      break;
    case 3:
      g.paint();
      if (!padding_intact())
        __builtin_trap();
      break;
    default:
      attr = {static_cast<color>(op >> 4), static_cast<color>((op >> 1) & 15)};
      break;
    }
    const std::size_t used = (size >= 2 ? 2 : size) + take;
    data += used;
    size -= used;
  }
  g.paint();
  if (!padding_intact() || g.dirty())
    __builtin_trap();
  return 0;
}
