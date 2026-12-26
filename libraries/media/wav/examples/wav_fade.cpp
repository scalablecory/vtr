// Lets the last second of a recording fade away, and writes that as a new file:
// wav_fade song.wav faded.wav
#include <algorithm>
#include <cstdio>
#include <span>
#include <vtr/wav/file.hpp>

namespace wav = vtr::wav;

int main(int argc, char** argv) {
  if (argc != 3) {
    std::puts("usage: wav_fade FROM.wav TO.wav");
    return 1;
  }
  // guide: change
  if (wav::replaces(argv[2], argv[1])) {
    std::printf("%s: %s\n", argv[2], describe(wav::file_error::same_file));
    return 1;
  }
  auto song = wav::load(argv[1]);
  if (!song) {
    std::printf("%s: %s\n", argv[1], describe(song.error()));
    return 1;
  }

  // The last second, or all of a song that is shorter.
  const auto second = std::size_t(song->rate) * song->channels;
  const auto end = std::span(song->samples).last(std::min(second, song->samples.size()));
  for (std::size_t i = 0; i < end.size(); ++i)
    end[i] *= float(end.size() - i) / float(end.size());

  if (const auto saved = wav::save(argv[2], *song); !saved) {
    std::printf("%s: %s\n", argv[2], describe(saved.error()));
    return 1;
  }
  // guide: end
  std::printf("%s: %.1f seconds\n", argv[2], song->seconds());
  if (std::fflush(stdout) != 0) // into a file, on a full disk
    return std::perror("the answer"), 1;
}
