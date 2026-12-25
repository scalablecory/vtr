// Turns the knobs of night.dll while it plays, as a program with a window would.
#include "night.hpp"

#include "loud_scene.hpp"
#include <cstdio>
#include <vtr/audio_effect/settings.hpp>
#include <vtr/audio_effect/testing/engine.hpp>

int main() {
  vtr::audio_effect::testing::engine engine("night.dll", night::about.id);
  engine.start({.rate = 48000, .channels = 2});
  // guide: knobs
  vtr::audio_effect::settings<night> settings(engine.store());
  night now = settings.load();
  now.hold = 18;
  settings.save(now);
  std::printf("held more:       %5.1f dB\n", loud_scene(engine));

  settings.set_strength(0.5);
  std::printf("half as strong:  %5.1f dB\n", loud_scene(engine));

  engine.switch_to(false); // as a listener does it in Windows' settings
  std::printf("off:             %5.1f dB, stored as %s\n", loud_scene(engine),
              settings.is_on() ? "on" : "off");
  settings.turn_on();
  std::printf("on again:        %5.1f dB\n", loud_scene(engine));
  // guide: end
}
