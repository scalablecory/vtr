// A test of png::read_size: a good file, then the same file cut after each of its bytes.
#include <cstdio>
#include <string_view>
#include <vector>

#include "png_size.hpp"

int main() {
  using namespace std::string_view_literals;
  // guide: test
  const auto cat =
      std::as_bytes(std::span("\x89PNG\r\n\x1a\n\0\0\0\rIHDR\0\0\x0f\xc0\0\0\x0b\xd0"sv));

  const auto [width, height] = png::read_size(cat);
  std::printf("whole: %u x %u\n", width, height);

  int cut_short = 0;
  for (std::size_t length = 0; length < cat.size(); ++length) {
    const std::vector<std::byte> cut(cat.begin(), cat.begin() + static_cast<long>(length));
    try {
      png::read_size(cut);
    } catch (const vtr::malformed_data& e) {
      cut_short += e.is(png::error::cut_short);
    }
  }
  std::printf("cut short: %d of %zu\n", cut_short, cat.size());
  // guide: end
}
