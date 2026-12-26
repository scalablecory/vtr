// Takes the hum of the mains out of a recording: filter_hum talk.wav clean.wav 50
#include <array>
#include <cstdio>
#include <cstdlib>
#include <span>
#include <vector>
#include <vtr/filter_design/named.hpp>
#include <vtr/signal_filter/chain.hpp>
#include <vtr/wav/file.hpp>

namespace filter = vtr::signal_filter;

int main(int argc, char** argv) {
  if (argc != 4) {
    std::puts("usage: filter_hum FROM.wav TO.wav 50 (or 60, in America)");
    return 1;
  }
  char* rest = nullptr;
  const double mains = std::strtod(argv[3], &rest);
  if (*rest != '\0') { // "50Hz"
    std::printf("%s: not a number\n", argv[3]);
    return 1;
  }
  auto talk = vtr::wav::open(argv[1]);
  if (!talk) {
    std::printf("%s: %s\n", argv[1], describe(talk.error()));
    return 1;
  }

  // A hum is the pitch of the mains and its multiples: 50, 100, 150 and 200 Hz.
  std::array<filter::section_coefficients, 4> notches;
  for (int i = 0; i < 4; ++i) {
    const double pitch = mains * (i + 1);
    const auto notch = vtr::filter_design::notch(talk->rate(), {.hz = pitch, .q = pitch / 5});
    if (!notch) {
      std::printf("%g Hz: %s\n", pitch, describe(notch.error()));
      return 1;
    }
    notches[i] = *notch;
  }
  std::vector channels(talk->channels(), filter::chain(notches)); // each remembers its own past

  const auto saved = vtr::wav::save(argv[2], *talk, {.format = talk->info().encoding},
                                    [&](std::span<float> block) { // left, right, left, right
                                      for (std::size_t i = 0; i < block.size(); ++i) {
                                        auto& clean = channels[i % channels.size()];
                                        block[i] = static_cast<float>(clean(block[i]));
                                      }
                                    });
  if (!saved) {
    std::printf("%s: %s\n", argv[2], describe(saved.error()));
    return 1;
  }
  std::printf("%s: %.1f seconds without the hum\n", argv[2], double(saved->frames) / talk->rate());
  if (saved->clipped > 0)
    std::printf("%.0f samples were too loud for the file, and are cut\n", double(saved->clipped));
  if (saved->cut_off) {
    std::printf("%s ends too early: this is only its beginning\n", argv[1]);
    return 1;
  }
}
