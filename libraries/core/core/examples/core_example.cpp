// How large is this picture? Reads the width and the height from the start of a PNG file.
#include <cstdio>
#include <span>
#include <string_view>
#include <vtr/core/endian.hpp>
#include <vtr/core/failure.hpp>

struct picture_size {
  unsigned width, height;
};

picture_size png_size(std::span<const std::byte> file) {
  if (file.size() < 24 || vtr::load_be32(file.data()) != 0x89504e47) // 0x89 and "PNG"
    vtr::raise<vtr::malformed_data>(vtr::errc::malformed);
  return {vtr::load_be32(file.data() + 16), vtr::load_be32(file.data() + 20)};
}

void show(const char* name, std::string_view file) {
  try {
    const auto [width, height] = png_size(std::as_bytes(std::span(file)));
    std::printf("%s: %u x %u\n", name, width, height);
  } catch (const vtr::malformed_data& e) {
    std::printf("%s: %s\n", name, e.what());
  }
}

int main() {
  using namespace std::string_view_literals;
  show("cat.png", "\x89PNG\r\n\x1a\n\0\0\0\rIHDR\0\0\x0f\xc0\0\0\x0b\xd0\x08\2\0\0\0"sv);
  show("notes.txt", "Milk, eggs, and a birthday present for Ada."sv);
  show("half.png", "\x89PNG\r\n\x1a\n\0\0\0\rIHDR\0\0"sv);
}
