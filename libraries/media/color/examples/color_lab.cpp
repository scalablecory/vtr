// Prints a color's Lab values as print software shows them, under the D50 white of paper.
#include <cstdio>
#include <vtr/color/color.hpp>

using namespace vtr::color;

int main() {
  const color<srgb> red{1, 0, 0};
  // guide: adapt
  const auto screen = convert<lab<d65>>(red);
  const auto print = convert<lab<d50>>(red, bradford{}); // without bradford{}: does not compile
  // guide: end
  std::printf("D65  L %.1f  a %.1f  b %.1f\n", double{screen[0]}, double{screen[1]},
              double{screen[2]});
  std::printf("D50  L %.1f  a %.1f  b %.1f\n", double{print[0]}, double{print[1]},
              double{print[2]});
}
