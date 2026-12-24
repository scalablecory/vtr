// The size of a PNG picture, with an error for each way in which the file can be wrong:
// core_codes.cpp and core_png_test.cpp share it.
#pragma once

#include <span>
#include <vtr/core/endian.hpp>
#include <vtr/core/failure.hpp>

// guide: codes
namespace png {

enum class error : std::uint8_t { not_png = 1, cut_short };

inline constexpr vtr::error_domain domain{
    "png", [](std::uint16_t code) noexcept {
      return code == static_cast<std::uint16_t>(error::not_png) ? "not a PNG file"
                                                                : "the file is cut short";
    }};

// vtr::raise and is() find these two by the type of the code.
constexpr const vtr::error_domain& domain_of(error) noexcept { return domain; }
constexpr vtr::errc to_errc(error) noexcept { return vtr::errc::malformed; }

struct size {
  unsigned width, height;
};

inline size read_size(std::span<const std::byte> file) {
  if (file.size() >= 4 && vtr::load_be32(file.data()) != 0x89504e47)
    vtr::raise<vtr::malformed_data>(error::not_png);
  if (file.size() < 24)
    vtr::raise<vtr::malformed_data>(error::cut_short);
  return {vtr::load_be32(file.data() + 16), vtr::load_be32(file.data() + 20)};
}

} // namespace png
// guide: end
