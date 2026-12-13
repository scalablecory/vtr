#pragma once
#include <string>
#include <vector>
namespace audio_artifacts {
struct spec {
  double rate = 48000, frequency = 120, q = .7, level = .2, amount = 1, punch = .75;
  double fast = .02, body = .12, engage = .03, recover = .12, rise = .005, fall = .03;
  double threshold = -24, knee = 6, range = 6, ratio = 3;
  unsigned channels = 1, stages = 1, variant = 0;
  const char* signal = "tone";
  const char* engine = "band";
  const char* event = "none";
  const char* group = "linked";
};
inline std::vector<spec> cases() {
  std::vector<spec> out;
  for (double rate : {10000., 11111.25, 44100., 48000., 96000., 192000.}) {
    for (const char* engine : {"identity", "linear", "clip"}) {
      spec c;
      c.rate = rate;
      c.engine = engine;
      c.level = std::string(engine) == "clip" ? 1.5 : .2;
      out.push_back(c);
    }
    for (double fraction : {.003, .03, .2, .45})
      for (double q : {.3, .7, 4.})
        for (double level : {.02, .2, .8})
          for (const char* signal : {"tone", "two_tone"}) {
            spec c;
            c.rate = rate;
            c.frequency = rate * fraction;
            c.q = q;
            c.level = level;
            c.signal = signal;
            out.push_back(c);
          }
    for (const char* event : {"ramp", "reenable", "silence", "level", "bursts"})
      for (unsigned variant = 0; variant < 3; ++variant) {
        spec c;
        c.rate = rate;
        c.frequency = 120;
        c.channels = variant == 0 ? 1 : 2;
        c.variant = variant;
        c.event = event;
        c.level = .7;
        c.amount = .8;
        out.push_back(c);
      }
    for (unsigned i = 0; i < 24; ++i) {
      spec c;
      c.rate = rate;
      // A fixed integer sequence spreads deterministic stress cases across the surface.
      const unsigned k = (i * 73 + 19) % 257;
      c.frequency = rate * (i % 3 == 0 ? .49 : (i % 3 == 1 ? .001 : .08));
      c.q = i % 4 == 0 ? 32 : (i % 4 == 1 ? .1 : (i % 4 == 2 ? 1 : 8));
      c.fast = i % 2 ? .005 : .000001;
      c.body = i % 2 ? .12 : .000002;
      c.engage = i % 3 ? .03 : .000001;
      c.recover = i % 3 ? .12 : .000002;
      c.rise = i % 2 ? .005 : .000001;
      c.fall = i % 2 ? .03 : .000002;
      c.threshold = -36. + (k % 4) * 6;
      c.range = i % 2 ? 6 : 24;
      c.knee = i % 3 ? 6 : 0;
      c.ratio = i % 4 ? 3 : 20;
      c.level = .05 + .8 * (k / 256.);
      c.signal = i % 2 ? "tone" : "two_tone";
      c.channels = i % 3 == 0 ? 4 : 2;
      c.group = i % 3 == 0 ? "independent" : "linked";
      c.variant = i % 3;
      c.stages = i % 5 == 0 ? 2 : 1;
      c.engine = i % 7 == 0 ? "contour" : "band";
      out.push_back(c);
    }
  }
  for (double rate : {10000., 11111.25, 44100., 48000., 96000., 192000.})
    for (const char* shape : {"impulse", "step", "sweep", "noise"})
      for (unsigned variant = 0; variant < 2; ++variant) {
        spec c;
        c.rate = rate;
        c.signal = shape;
        c.event = "stimulus";
        c.variant = variant;
        c.channels = 2;
        c.engine = "contour";
        c.stages = variant + 1;
        c.level = variant ? 1.5 : .7;
        c.q = variant ? 8 : .7;
        c.punch = variant ? 0 : 1;
        out.push_back(c);
      }
  return out;
}
} // namespace audio_artifacts
