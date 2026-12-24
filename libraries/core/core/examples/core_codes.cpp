// A folder of downloads: a picture that was cut short is fetched again, and a file that is
// no picture gets an icon.
#include <cstdio>
#include <string_view>

#include "png_size.hpp"

// guide: show
void show(const char* name, std::string_view file) {
  try {
    const auto [width, height] = png::read_size(std::as_bytes(std::span(file)));
    std::printf("%s: %u x %u\n", name, width, height);
  } catch (const vtr::malformed_data& e) {
    if (e.is(png::error::cut_short))
      std::printf("%s: %s, fetching it again\n", name, e.what());
    else
      std::printf("%s: %s, showing an icon\n", name, e.what());
  }
}
// guide: end

int main() {
  using namespace std::string_view_literals;
  show("cat.png", "\x89PNG\r\n\x1a\n\0\0\0\rIHDR\0\0\x0f\xc0\0\0\x0b\xd0\x08\2\0\0\0"sv);
  show("notes.txt", "Milk, eggs, and a birthday present for Ada."sv);
  show("half.png", "\x89PNG\r\n\x1a\n\0\0\0\rIHDR\0\0"sv);
}
