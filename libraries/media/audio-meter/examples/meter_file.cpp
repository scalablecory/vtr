// How loud is this recording, and what is wrong with it? meter_file talk.wav
#include <cstdio>
#include <span>
#include <vtr/audio_meter/loudness.hpp>
#include <vtr/audio_meter/meter.hpp>
#include <vtr/audio_meter/true_peak.hpp>
#include <vtr/wav/file.hpp>

namespace meters = vtr::audio_meter;

int main(int argc, char** argv) {
  if (argc != 2) {
    std::puts("usage: meter_file FILE.wav");
    return 1;
  }
  auto file = vtr::wav::open(argv[1]);
  if (!file) {
    std::printf("%s: %s\n", argv[1], describe(file.error()));
    return 1;
  }
  if (const auto no = meters::loudness_refused(file->form())) { // a film's six channels, say
    std::printf("%s: %s\n", argv[1], describe(*no));
    return 1;
  }

  const meters::layout<2> like{file->rate(), file->channels()}; // room for two, or one
  meters::loudness loudness(like);
  meters::true_peak peak(like);
  meters::meter level(like);
  const auto end = file->each_block([&](std::span<const float> block) {
    loudness.process(block);
    peak.process(block);
    level.process(block);
  });
  peak.finish();
  if (!end)
    std::printf("only the beginning could be read: %s\n", describe(end.error()));

  std::printf("%s: %.1f seconds\n", argv[1], double(file->frames_read()) / file->rate());
  if (const auto all = loudness.integrated())
    std::printf("%.1f LUFS: change it by %+.1f dB for a podcast, %+.1f dB for European TV\n",
                all->value, -16 - all->value, -23 - all->value);
  else
    std::puts("too quiet or too short to have a loudness");
  for (unsigned channel = 0; channel < file->channels(); ++channel) {
    const auto r = level.read(channel);
    std::printf("channel %u: peak %6.1f dB, average %6.1f dB, offset %+.2f\n", channel + 1,
                peak.read(channel).value, r.rms_db(), r.dc);
  }
  if (std::fflush(stdout) != 0) // into a file, on a full disk
    return std::perror("the numbers"), 1;
  return end ? 0 : 1;
}
