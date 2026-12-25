// How large is this picture? Reads the width and the height from the start of a PNG file.
#include <cstdio>
#include <span>
#include <string_view>
#include <utility>
#include <vtr/core/endian.hpp>
#include <vtr/core/failure.hpp>

std::pair<unsigned, unsigned> png_size(std::span<const std::byte> file) {
  if (file.size() < 24 || vtr::load_be32(file, 0) != 0x89504e47) // 0x89 and "PNG"
    vtr::raise<vtr::malformed_data>();
  return {vtr::load_be32(file, 16), vtr::load_be32(file, 20)};
}

int main() {
  using namespace std::string_view_literals;
  for (const auto& [name, file] :
       {std::pair("cat.png", "\x89PNG\r\n\x1a\n\0\0\0\rIHDR\0\0\x0f\xc0\0\0\x0b\xd0\x08\2\0\0\0"sv),
        std::pair("notes.txt", "Milk, eggs, and a birthday present for Ada."sv),
        std::pair("half.png", "\x89PNG\r\n\x1a\n\0\0\0\rIHDR\0\0"sv)})
    try {
      const auto [width, height] = png_size(std::as_bytes(std::span(file)));
      std::printf("%s: %u x %u\n", name, width, height);
    } catch (const vtr::malformed_data& e) {
      std::printf("%s: %s\n", name, e.what());
    }
}
