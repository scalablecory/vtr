// A spirit level. An acceleration sensor feels where down is, in three numbers, and a chip
// without `double` turns them into two angles.
#include <cstdio>
#include <vtr/fmath/single.hpp>

// guide: tilt
struct tilt {
  float forward, sideways; // degrees
};

constexpr tilt tilt_of(float x, float y, float z) { // from the sensor, in any unit
  constexpr float degrees = 57.29578f;              // in a radian
  return {vtr::fmath::atan2f(x, vtr::fmath::hypotf(y, z)) * degrees,
          vtr::fmath::atan2f(y, z) * degrees};
}
// guide: end

void show(const char* name, const tilt& seen) {
  std::printf("%s %5.1f forward, %5.1f sideways\n", name, static_cast<double>(seen.forward),
              static_cast<double>(seen.sideways));
}

int main() {
  show("a flat table: ", tilt_of(0, 0, 1000));
  show("a shelf:      ", tilt_of(-21, 35, 999));
  show("on its edge:  ", tilt_of(0, 1000, 0));
}
