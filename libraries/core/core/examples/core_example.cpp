// How large are these pictures? core_example cat.png dog.png
// Reads the width and the height from the start of each PNG file.
#include <array>
#include <cstdio>
#include <fstream>
#include <span>
#include <utility>
#include <vtr/core/endian.hpp>
#include <vtr/core/failure.hpp>

std::pair<unsigned, unsigned> png_size(std::span<const std::byte> file) {
  if (file.size() < 24 || vtr::load_be32(file, 0) != 0x89504e47 || // 0x89 and "PNG"
      vtr::load_be32(file, 12) != 0x49484452)                      // "IHDR", where the size is
    vtr::raise<vtr::malformed_data>();
  return {vtr::load_be32(file, 16), vtr::load_be32(file, 20)};
}

int main(int argc, char** argv) {
  if (argc < 2)
    return std::puts("usage: core_example PICTURE.png..."), 1;
  int failed = 0;
  for (const char* name : std::span(argv, argc).subspan(1)) {
    std::ifstream file(name, std::ios::binary);
    std::array<char, 24> start;
    file.read(start.data(), start.size());
    if (file.gcount() == 0) {
      std::printf("%s: nothing to read\n", name);
      failed = 1;
      continue;
    }
    try {
      const auto [width, height] =
          png_size(std::as_bytes(std::span(start)).first(std::size_t(file.gcount())));
      std::printf("%s: %u x %u\n", name, width, height);
    } catch (const vtr::malformed_data& e) {
      std::printf("%s: %s\n", name, e.what());
      failed = 1;
    }
  }
  if (std::fflush(stdout) != 0) // into a file, on a full disk
    return std::perror("the sizes"), 1;
  return failed;
}
