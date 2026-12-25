// Two rates that somebody typed: asked first, so that a wrong one is a sentence.
#include <cstdio>
#include <vtr/signal_resample/resampler.hpp>

int main() {
  const struct {
    double from, to;
  } typed[]{{44100, 48000}, {44100, 0}, {100, 48000}};
  // guide: ask
  for (const auto& [from, to] : typed) {
    if (const auto no = vtr::signal_resample::refused(from, to)) {
      std::printf("%g to %g: %s\n", from, to, describe(*no));
      continue;
    }
    const vtr::signal_resample::resampler<2> converter(from, to);
    std::printf("%g to %g: %zu bytes\n", from, to, sizeof converter);
  }
  // guide: end
}
