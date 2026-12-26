// Tells what a WAV file holds, how long it plays and how loud it gets. A file that is cut
// off is read to where it ends, and the program says so.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <span>
#include <vtr/wav/file.hpp>

namespace wav = vtr::wav;

int main(int argc, char** argv) {
  if (argc != 2) {
    std::puts("usage: wav_meter FILE");
    return 1;
  }
  auto file = wav::open(argv[1]);
  if (!file) {
    std::printf("cannot read it: %s\n", describe(file.error()));
    return 1;
  }
  std::printf("%u channel(s), %.0f Hz, %s\n", file->channels(), file->rate(),
              name(file->info().encoding));

  // guide: blocks
  float peak = 0;
  const auto end = file->each_block([&](std::span<const float> block) {
    for (const float sample : block)
      peak = std::max(peak, std::fabs(sample));
  });
  std::printf("%.2f seconds, peak %.1f dB\n", double(file->frames_read()) / file->rate(),
              20 * std::log10(double{peak}));
  if (!end)
    std::printf("then it stops: %s\n", describe(end.error()));
  // guide: end
  if (std::fflush(stdout) != 0) // into a file, on a full disk
    return std::perror("the numbers"), 1;
}
