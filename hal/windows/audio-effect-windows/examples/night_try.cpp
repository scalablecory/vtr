// Tries night.dll in this process, as Windows' audio engine would use it: nothing is installed,
// and nothing sounds.
#include "night.hpp"

#include "loud_scene.hpp"
#include <cstdio>
#include <vtr/audio_effect/testing/engine.hpp>

int main() {
  vtr::audio_effect::testing::engine engine("night.dll", night::about.id);
  engine.start({.rate = 48000, .channels = 2});
  std::printf("a loud scene:      %5.1f dB, %.1f ms late\n", loud_scene(engine), engine.delay_ms());

  engine.start({.rate = 48000, .channels = 16});
  std::printf("with 16 channels:  %s\n", engine.shown_on() ? "on" : "off, and the sound passes");
}
