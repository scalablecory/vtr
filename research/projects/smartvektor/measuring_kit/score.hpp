// What the test signal has at which moment, and the signal itself. The order lets a listener stop
// after the second sweep: noise, both channels and the curve at two levels are then recorded.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "numbers.hpp"

namespace kit {
inline constexpr double rate = 48000;
inline constexpr double sweep_from = 4, sweep_to = 22000, sweep_seconds = 10, tail = 1.5;
inline constexpr double mark_seconds = 0.1, music_seconds = 20;
inline constexpr double stairs_first = -48, stairs_step = 6, stair_seconds = 0.75;
inline constexpr int stairs = 8;
// None of them, nor their overtones, is where a mains of 50 or 60 Hz hums.
inline constexpr double tones[]{70, 35, 1010};
inline constexpr double soft = -30, loud = -6; // of the jumps

enum class part { quiet, left, right, sweep, stairs, jump, two, bursts, music };
struct piece {
  part what;
  double start, seconds; // in seconds of the signal
  double level = 0;      // dB under full scale, of the loudest
  double hz = 0, other = 0;
};
struct score {
  std::vector<piece> pieces;
  std::vector<double> marks; // when each begins
  double seconds = 0, enough = 0;

  score() {
    double now = 1;
    const auto add = [&](part what, double length, double level = 0, double hz = 0,
                         double other = 0, double after = 0) {
      pieces.push_back({what, now, length, level, hz, other});
      now += length + after;
    };
    const auto mark = [&] {
      marks.push_back(now);
      now += mark_seconds + 0.4;
    };
    mark();
    add(part::left, mark_seconds, -12, 0, 0, 0.3);
    add(part::right, mark_seconds, -12, 0, 0, 0.3);
    add(part::quiet, 4);
    mark();
    add(part::sweep, sweep_seconds, -18, 0, 0, tail);
    mark();
    add(part::sweep, sweep_seconds, -6, 0, 0, tail);
    mark();
    enough = now;
    add(part::sweep, sweep_seconds, -30, 0, 0, tail);
    mark();
    for (const double hz : tones)
      add(part::stairs, stairs * stair_seconds, -6, hz, 0, 1.5);
    mark();
    add(part::jump, 7, loud, tones[0], tones[2], 0.6);
    add(part::jump, 7, loud, tones[2], tones[0], 0.6);
    mark();
    add(part::two, 2.5, -8, tones[0], 7000, 0.4);
    add(part::two, 2.5, -12, 41, 67, 0.4);
    add(part::bursts, 3.6, -6, 50, 0, 0.6);
    mark();
    add(part::music, music_seconds, 0, 0, 0, 1);
    mark();
    seconds = now + 0.5;
  }
};

// A short rising tone, 500 to 8000 Hz. The falling one says left and right.
inline double chirp(double t, double length, bool falling = false) {
  if (t < 0 || t >= length)
    return 0;
  const double from = falling ? 8000 : 500, to = falling ? 500 : 8000;
  return std::sin(2 * pi * (from * t + (to - from) * t * t / (2 * length))) *
         (0.5 - 0.5 * std::cos(2 * pi * t / length));
}
inline double sweep_at(double t) {
  if (t < 0 || t >= sweep_seconds)
    return 0;
  const double fold = sweep_seconds / std::log(sweep_to / sweep_from);
  const double ends = std::min({1., t / 0.05, (sweep_seconds - t) / 0.005});
  return std::sin(2 * pi * sweep_from * fold * std::expm1(t / fold)) *
         (0.5 - 0.5 * std::cos(pi * ends));
}
// 0 to 1 within 10 ms around `at`.
inline double step_at(double t, double at) {
  return 0.5 - 0.5 * std::cos(pi * std::clamp((t - at) / 0.01 + 0.5, 0., 1.));
}

// Something like a song when no file is given: a kick, a bass line, chords and a hat, four bars
// loud, two quiet, and loud again. The same every time.
inline signal stand_in() {
  signal out(static_cast<std::size_t>(music_seconds * rate));
  const double beat = 60. / 112;
  constexpr double notes[]{41.2, 41.2, 49, 36.7, 41.2, 55, 61.7, 49};
  std::uint32_t seed = 1;
  double before = 0;
  for (std::size_t i = 0; i < out.size(); ++i) {
    const double t = static_cast<double>(i) / rate;
    const auto count = static_cast<std::size_t>(t / beat);
    const double in = t - static_cast<double>(count) * beat, half = std::fmod(t, beat / 2);
    const double much = count / 4 == 4 || count / 4 == 5 ? 0.12 : 1;
    const double kick =
        std::exp(-in / 0.12) * std::sin(2 * pi * (48 * in + 6 * (1 - std::exp(-in / 0.03))));
    const double note = notes[count % 8];
    const double bass = std::exp(-in / 0.4) * std::min(1., in / 0.005) *
                        (std::sin(2 * pi * note * in) + 0.4 * std::sin(4 * pi * note * in));
    double chord = 0;
    for (const double hz : {220., 277.2, 329.6, 440., 880.})
      chord += std::sin(2 * pi * hz * t) * (0.8 + 0.2 * std::sin(2 * pi * 0.7 * t + hz));
    seed = seed * 1664525 + 1013904223;
    const double noise = static_cast<double>(seed) / 2147483648. - 1;
    const double hat = (noise - before) * std::exp(-half / 0.03);
    before = noise;
    const double ends = std::min({1., t / 0.02, (music_seconds - t) / 0.02});
    out[i] = ends * much * (0.34 * kick + 0.2 * bass + 0.035 * chord + 0.06 * hat);
  }
  return out;
}

// The whole signal, left and right side by side. `song` is 20 s of music at 48 kHz, both
// channels made into one; empty for the stand-in.
inline std::vector<float> perform(const score& what, signal song = {}) {
  if (song.empty())
    song = stand_in();
  const auto frames = static_cast<std::size_t>(what.seconds * rate);
  signal left(frames), right(frames);
  const auto put = [&](double from, double length, auto&& value) {
    const auto first = static_cast<std::size_t>(std::lround(from * rate));
    const auto many = static_cast<std::size_t>(std::lround(length * rate));
    for (std::size_t i = 0; i < many && first + i < frames; ++i) {
      const double v = value(static_cast<double>(i) / rate);
      left[first + i] += v;
      right[first + i] += v;
    }
  };
  for (const double at : what.marks)
    put(at, mark_seconds, [](double t) { return from_db(-12) * chirp(t, mark_seconds); });
  for (const piece& p : what.pieces) {
    const double top = from_db(p.level);
    const double ends_at = p.seconds;
    const auto ends = [&](double t) {
      return step_at(t, 0.005) * (1 - step_at(t, ends_at - 0.005));
    };
    switch (p.what) {
    case part::quiet:
      break;
    case part::left:
    case part::right: {
      signal& to = p.what == part::left ? left : right;
      const auto first = static_cast<std::size_t>(std::lround(p.start * rate));
      for (std::size_t i = 0; i < static_cast<std::size_t>(mark_seconds * rate); ++i)
        to[first + i] += top * chirp(static_cast<double>(i) / rate, mark_seconds, true);
      break;
    }
    case part::sweep:
      put(p.start, p.seconds, [&](double t) { return top * sweep_at(t); });
      break;
    case part::stairs:
      put(p.start, p.seconds, [&](double t) {
        double level = from_db(stairs_first);
        for (int i = 1; i < stairs; ++i)
          level += (from_db(stairs_first + stairs_step * i) -
                    from_db(stairs_first + stairs_step * (i - 1))) *
                   step_at(t, i * stair_seconds);
        return ends(t) * level * std::sin(2 * pi * p.hz * t);
      });
      break;
    case part::jump:
      put(p.start, p.seconds, [&](double t) {
        const double up = step_at(t, 2) - step_at(t, 4);
        return ends(t) *
               ((from_db(soft) + up * (top - from_db(soft))) * std::sin(2 * pi * p.hz * t) +
                from_db(soft) * std::sin(2 * pi * p.other * t));
      });
      break;
    case part::two:
      put(p.start, p.seconds, [&](double t) {
        const double second = p.other > 1000 ? top / 4 : top;
        return ends(t) *
               (top * std::sin(2 * pi * p.hz * t) + second * std::sin(2 * pi * p.other * t));
      });
      break;
    case part::bursts:
      put(p.start, p.seconds, [&](double t) {
        const double in = std::fmod(t, 0.6), length = 5 / p.hz;
        return in < length ? top * std::sin(2 * pi * p.hz * in) *
                                 (0.5 - 0.5 * std::cos(2 * pi * in / length))
                           : 0;
      });
      break;
    case part::music:
      put(p.start, p.seconds, [&](double t) {
        const auto i = static_cast<std::size_t>(std::lround(t * rate));
        return i < song.size() ? song[i] : 0;
      });
      break;
    }
  }
  std::vector<float> both(2 * frames);
  for (std::size_t i = 0; i < frames; ++i) {
    both[2 * i] = static_cast<float>(left[i]);
    both[2 * i + 1] = static_cast<float>(right[i]);
  }
  return both;
}
} // namespace kit
