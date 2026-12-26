// The size of a PNG picture, with an error for each way in which the file can be wrong:
// core_codes.cpp and core_png_test.cpp share it.
#pragma once

#include <span>
#include <vtr/core/endian.hpp>
#include <vtr/core/failure.hpp>

// guide: codes
namespace png {

enum class error : std::uint8_t { not_png = 1, cut_short };

// vtr::raise and is() find this by the type of the code.
constexpr auto errors_of(error) noexcept {
  return vtr::list_errors<error>(
      "png", {{error::not_png, "not a PNG file"}, {error::cut_short, "the file is cut short"}});
}

struct size {
  unsigned width, height;
};

inline size read_size(std::span<const std::byte> file) {
  if (file.size() >= 4 && vtr::load_be32(file, 0) != 0x89504e47)
    vtr::raise<vtr::malformed_data>(error::not_png);
  if (file.size() < 24)
    vtr::raise<vtr::malformed_data>(error::cut_short);
  return {vtr::load_be32(file, 16), vtr::load_be32(file, 20)};
}

} // namespace png
// guide: end
