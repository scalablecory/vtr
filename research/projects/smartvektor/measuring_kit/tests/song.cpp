// Reads a song file as the measuring program does, and compares it with the sound that it was made
// from: windows_song.hpp alone, which opens no sound device. For Windows.
//
//   song FOLDER      a folder that it may write a WAV file into
#include <cstdio>
#include <filesystem>
#include <vtr/wav/file.hpp>

#include "../windows_song.hpp"

int main(int count, char** words) {
  if (count != 2)
    return 2;
  int wrong = 0;
  const auto check = [&](bool good, const char* what) {
    std::printf("[%s] %s\n", good ? "ok" : "FAIL", what);
    wrong += !good;
  };
  kit::stereo made; // two tones to the left, and two others to the right
  for (int i = 0; i < 5 * 48000; ++i)
    for (std::size_t side = 0; side < 2; ++side) {
      const double turn = 2 * kit::pi * i / kit::rate, low = side == 0 ? 90 : 440;
      made[side].push_back(0.3 * std::sin(turn * low) + 0.1 * std::sin(turn * 20 * low));
    }
  const auto file = std::filesystem::path(words[1]) / "a song.wav";
  vtr::wav::sound sound;
  sound.rate = 44100;
  sound.channels = 2;
  sound.samples = kit::for_rate(kit::in_turn(made), kit::rate, 44100);
  check(vtr::wav::save(file, sound, {.format = vtr::wav::pcm16}).has_value(), "a file is made");
  const auto got = kit::song_from(file.string());
  check(got.has_value(), got ? "it is read" : got.error().c_str());
  if (got) {
    const auto length = static_cast<double>((*got)[0].size()) / kit::rate;
    check(std::fabs(length - 5) < 0.01, "it is as long as before");
    double rest = 0, all = 0;
    for (std::size_t side = 0; side < 2; ++side)
      for (std::size_t i = 4800; i < 4 * 48000; ++i) {
        rest += std::pow((*got)[side][i] - made[side][i], 2);
        all += std::pow(made[side][i], 2);
      }
    std::printf("  left over: %.1f dB\n", 10 * std::log10(rest / all));
    check(rest < 1e-3 * all, "it is the same sound, left and right in their places");
  }
  check(!kit::song_from((std::filesystem::path(words[1]) / "none.mp3").string()),
        "a file that is not there is refused");
  std::filesystem::remove(file);
  return wrong ? 1 : 0;
}
