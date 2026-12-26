// A level meter for a recording: envelope_first drum.wav
// Its needle jumps up with the sound and sinks back slowly.
#include <algorithm>
#include <cstdio>
#include <span>
#include <vtr/signal_envelope/follower.hpp>
#include <vtr/wav/file.hpp>

int main(int argc, char** argv) {
  if (argc != 2) {
    std::puts("usage: envelope_first FILE.wav");
    return 1;
  }
  auto file = vtr::wav::open(argv[1]);
  if (!file) {
    std::printf("%s: %s\n", argv[1], describe(file.error()));
    return 1;
  }

  const unsigned channels = file->channels();
  const auto twentieth = std::max(1u, unsigned(file->rate() / 20)); // of a second, in frames
  vtr::signal_envelope::follower needle(file->rate(),
                                        {.rise_seconds = 0.005, .fall_seconds = 0.15});
  unsigned long long frames = 0;
  const auto end = file->each_block([&](std::span<const float> block) {
    for (; !block.empty(); block = block.subspan(channels)) {
      needle.follow(block.first(channels), channels); // the louder of left and right counts
      if (++frames % twentieth == 0)
        std::printf("%5.2f s |%.*s\n", double(frames) / file->rate(), int(40 * needle.level()),
                    "########################################");
    }
  });
  if (!end) {
    std::printf("only the beginning could be read: %s\n", describe(end.error()));
    return 1;
  }
  if (std::fflush(stdout) != 0) // into a file, on a full disk
    return std::perror("the needle"), 1;
}
