// Takes 24-bit sound from a pipe and writes 8 bits with dither: a quiet passage hisses a
// little and stays music. The pipe gives pieces of any size.
#include <array>
#include <cstdio>
#include <span>
#include <vtr/audio_sample/decoder.hpp>
#include <vtr/audio_sample/dither.hpp>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

namespace samples = vtr::audio_sample;

int main() {
#ifdef _WIN32 // whose pipes are text, with line ends, until the program says otherwise
  _setmode(_fileno(stdin), _O_BINARY);
  _setmode(_fileno(stdout), _O_BINARY);
#endif
  // guide: pipe
  samples::decoder in(samples::format::pcm_s24); // keeps the part of a sample
  samples::dither noise;
  std::array<std::byte, 1000> piece; // 333 samples and a third
  std::array<float, 334> sound;
  std::array<std::byte, 334> small;
  while (const auto got = std::fread(piece.data(), 1, piece.size(), stdin)) {
    const auto block = in.feed(std::span(piece).first(got), sound);
    if (!block) {
      std::fprintf(stderr, "%s\n", describe(block.error()));
      return 1;
    }
    const auto done = encode(samples::format::pcm_u8, *block, small, noise);
    if (!done || std::fwrite(small.data(), 1, done->bytes, stdout) != done->bytes)
      return std::perror("writing"), 1;
  }
  if (in.pending() > 0) {
    std::fputs("the sound ended inside a sample\n", stderr);
    return 1;
  }
  // guide: end
  if (std::ferror(stdin))
    return std::perror("reading"), 1;
  if (std::fflush(stdout) != 0)
    return std::perror("writing"), 1;
}
