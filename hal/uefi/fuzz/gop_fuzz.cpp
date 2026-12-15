// Fuzzes read_mode with any mode record. The input is text, up to ten hexadecimal numbers
// separated by anything else, so seeds stay readable: pixel format, width, height, pixels
// per scan line, the four masks, frame buffer base and size, then SizeOfInfo (missing
// numbers are 0; digits past 16 wrap). A framebuffer read_mode accepts must be a valid
// text_grid view whose lines fit the buffer without wrapping the address space.
#include <cstdint>
#include <vtr/uefi/gop.hpp>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  using namespace vtr::uefi;
  std::uint64_t v[11] = {};
  std::size_t n = 0;
  bool in_number = false;
  for (std::size_t i = 0; i < size && n < 11; ++i) {
    const std::uint8_t c = data[i];
    int digit = -1;
    if (c >= '0' && c <= '9')
      digit = c - '0';
    else if (c >= 'a' && c <= 'f')
      digit = c - 'a' + 10;
    else if (c >= 'A' && c <= 'F')
      digit = c - 'A' + 10;
    if (digit < 0) {
      n += in_number ? 1 : 0;
      in_number = false;
      continue;
    }
    v[n] = (v[n] << 4) | static_cast<std::uint64_t>(digit);
    in_number = true;
  }
  gop_mode_information info{0,
                            static_cast<std::uint32_t>(v[1]),
                            static_cast<std::uint32_t>(v[2]),
                            static_cast<gop_pixel_format>(v[0]),
                            {static_cast<std::uint32_t>(v[4]), static_cast<std::uint32_t>(v[5]),
                             static_cast<std::uint32_t>(v[6]), static_cast<std::uint32_t>(v[7])},
                            static_cast<std::uint32_t>(v[3])};
  const std::uint64_t info_size = n > 10 || v[10] != 0 ? v[10] : sizeof info;
  const gop_mode mode{1, 0, &info, info_size, v[8], v[9]};
  const auto fb = read_mode(mode);
  if (!fb)
    return 0;
  auto* p = reinterpret_cast<std::byte*>(static_cast<std::uintptr_t>(fb->base));
  const auto view = view_of(*fb, p);
  if (!view.valid() || view.span_bytes() > fb->size || fb->base + view.span_bytes() < fb->base)
    __builtin_trap();
  return 0;
}
