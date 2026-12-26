// Writes a sound file at another sample rate: resample_file song.wav new.wav 48000
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <span>
#include <vtr/signal_resample/resampler.hpp>
#include <vtr/wav/file.hpp>

namespace wav = vtr::wav;

int failed(const char* what, const char* why) {
  std::printf("%s: %s\n", what, why);
  return 1;
}

int main(int argc, char** argv) {
  if (argc != 4)
    return failed("usage", "resample_file FROM.wav TO.wav 48000");
  if (std::error_code none; std::filesystem::equivalent(argv[1], argv[2], none))
    return failed(argv[2], describe(wav::file_error::same_file));
  const auto song = wav::load(argv[1]);
  if (!song)
    return failed(argv[1], describe(song.error()));
  const double rate = std::atof(argv[3]);
  if (const auto no = vtr::signal_resample::refused(song->rate, rate))
    return failed(argv[3], describe(*no));
  if (song->channels > 2)
    return failed(argv[1], "it has more than two channels");

  vtr::signal_resample::resampler<2> converter(song->rate, rate, song->channels);
  wav::sound copy;
  copy.rate = rate;
  copy.channels = song->channels;
  copy.samples.resize(converter.length(song->frames()) * song->channels);

  const auto done = converter.process(song->samples, copy.samples);
  converter.end(std::span(copy.samples).subspan(done.given * song->channels)); // the last ones

  const auto saved = wav::save(argv[2], copy, {.format = wav::pcm16});
  if (!saved)
    return failed(argv[2], describe(saved.error()));
  std::printf("%s: %zu frames for %zu, and still %.2f seconds\n", argv[2], copy.frames(),
              song->frames(), copy.seconds());
  if (saved->clipped > 0)
    std::printf("%.0f samples were too loud for the file, and are cut\n", double(saved->clipped));
}
