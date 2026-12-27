// Writes a picture into a file: a tide gauge's readings, one every hour, with four that are
// missing. How many there are is known only at run time, so the shape says how much memory it
// needs.
//
//   raster_file tide.pgm        what most image viewers open; without a name, to the terminal
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <string>
#include <vector>
#include <vtr/raster/sweep.hpp>

namespace raster = vtr::raster;

// The line through the readings, in centimeters, black on white. Nothing when it has no room.
// guide: draw
std::vector<int> draw(const std::vector<double>& readings, int width, int height) {
  std::vector<raster::place> places;
  for (const double each : readings)
    places.push_back({static_cast<float>(places.size()) * static_cast<float>(width) /
                          static_cast<float>(readings.size() - 1),
                      static_cast<float>(height * (0.5 - each / 500))});

  raster::shape line(width, height); // without memory it only counts
  line.stroke(places, 3, raster::ends::round);
  std::vector<std::byte> memory(line.bytes());
  line.use(width, height, memory);
  line.stroke(places, 3, raster::ends::round);

  std::vector<int> gray(static_cast<std::size_t>(width * height), 255);
  const bool drawn = raster::each_pixel(line, [&](int x, int y, float share) {
    // Half of white's light is the gray 186, not 128.
    const double light = 1 - static_cast<double>(share);
    gray[static_cast<std::size_t>(y * width + x)] =
        static_cast<int>(std::lround(255 * std::pow(light, 1 / 2.2)));
  });
  return drawn ? gray : std::vector<int>{};
}
// guide: end

bool write(std::FILE* out, const std::vector<int>& gray, int width, int height) {
  std::fprintf(out, "P2 %d %d 255\n", width, height);
  for (std::size_t i = 0; i < gray.size(); ++i)
    std::fprintf(out, "%3d%c", gray[i],
                 (i + 1) % static_cast<std::size_t>(width) == 0 ? '\n' : ' ');
  return std::fflush(out) == 0 && std::ferror(out) == 0;
}

int main(int count, char** words) {
  std::vector<double> readings;
  for (int hour = 0; hour <= 48; ++hour)
    readings.push_back(hour >= 20 && hour < 24 ? std::nan("")
                                               : 190 * std::cos(6.2831853 * hour / 12.42));
  if (count < 2)
    return write(stdout, draw(readings, 64, 12), 64, 12) ? 0 : 1;

  // Under another name until it is whole.
  const std::string name = words[1], part = name + ".part";
  std::FILE* out = std::fopen(part.c_str(), "w");
  bool good = out != nullptr && write(out, draw(readings, 960, 320), 960, 320);
  good = out != nullptr && std::fclose(out) == 0 && good;
  if (!good || std::rename(part.c_str(), name.c_str()) != 0) {
    std::perror(name.c_str());
    return 1;
  }
}
