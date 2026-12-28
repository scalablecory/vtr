// What the test signal has at which moment, and the signal itself. The order lets a short take end
// after the second sweep: noise, both channels and the curve at two levels are then recorded. The
// person's song comes last, in stereo.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numeric>
#include <random>
#include <span>
#include <vector>

#include "fourier.hpp"
#include "sweep.hpp"

namespace kit {
inline constexpr double rate = 48000;
inline constexpr sweep up_through_all;
inline constexpr double tail = 1.5; // seconds after a sweep that still belong to it
inline constexpr double mark_seconds = 0.1;
inline constexpr double stairs_first = -48, stairs_step = 6, stair_seconds = 0.75;
inline constexpr int stair_count = 8;
// None of them, nor their overtones, is where a mains of 50 or 60 Hz hums.
inline constexpr double tones[]{70, 35, 1010};
inline constexpr double soft = -30, loud = -6; // of the jumps

using stereo = std::array<signal, 2>; // left and right, of one length

// Many tones at once, half of them left and the others right. All repeat after `period` frames.
struct many_tones {
  static constexpr std::size_t period = 32768; // 0.68 s
  static constexpr double before = 0.4;        // seconds until all has settled
  static constexpr double seconds = before + 2 * period / rate + 0.05;
  static constexpr double top_db = -6, softer_db = -40;
  std::array<std::vector<std::size_t>, 2> places; // of each channel's tones, in a period
  stereo one;                                     // period, at its loudest

  many_tones() {
    std::vector<std::size_t> all;
    for (int i = 0; i < 72; ++i) {
      const double hz = 28 * std::pow(19000. / 28, i / 71.);
      const auto wanted = static_cast<std::size_t>(std::lround(hz * period / rate));
      all.push_back(all.empty() ? wanted : std::max(wanted, all.back() + 5));
    }
    std::minstd_rand turns(3);
    double most = 0;
    for (std::size_t side = 0; side < 2; ++side) {
      spectrum a(period);
      for (std::size_t i = side; i < all.size(); i += 2) {
        places[side].push_back(all[i]);
        a[all[i]] = std::polar(1., 2 * pi * static_cast<double>(turns() % 1000) / 1000);
      }
      transform(a, true);
      for (const auto& each : a)
        one[side].push_back(each.real()), most = std::max(most, std::fabs(each.real()));
    }
    for (auto& side : one)
      for (auto& each : side)
        each *= from_db(top_db) / most;
  }
};

enum class part { quiet, left, right, sweep, stairs, jump, many, bursts, song };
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
  // dB that everything but the song is louder than usual: below 0 for a song with a soft bass, so
  // that the test's bass does not ask more of the unit than the song does.
  double by_db = 0;
  // dB that the sweeps are louder from 2 to 5 kHz, where an ear hears best: 0 or below.
  double treble_db = 0;
  // What `test_over_song` says of it, for the words; it changes nothing that is played.
  std::array<double, 3> over_song{};

  explicit score(double song_seconds = 0, double louder_db = 0, double treble = 0)
      : by_db(louder_db), treble_db(treble) {
    double now = 1;
    const auto add = [&](part what, double length, double level = 0, double hz = 0,
                         double other = 0, double after = 0) {
      if (what != part::song)
        level += by_db;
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
    add(part::sweep, up_through_all.seconds, -18, 0, 0, tail);
    mark();
    add(part::sweep, up_through_all.seconds, loud, 0, 0, tail);
    mark();
    enough = now;
    add(part::sweep, up_through_all.seconds, -30, 0, 0, tail);
    mark();
    for (const double hz : tones)
      add(part::stairs, stair_count * stair_seconds, -6, hz, 0, 1.5);
    mark();
    add(part::jump, 7, loud, tones[0], tones[2], 0.6);
    add(part::jump, 7, loud, tones[2], tones[0], 0.6);
    mark();
    add(part::many, many_tones::seconds, many_tones::top_db, 0, 0, 0.3);
    add(part::many, many_tones::seconds, many_tones::top_db + many_tones::softer_db, 0, 0, 0.3);
    add(part::bursts, 3.6, -6, 50, 0, 0.6);
    mark();
    if (song_seconds > 0) {
      add(part::song, song_seconds, 0, 0, 0, 1);
      mark();
    }
    seconds = now + 0.5;
  }
  [[nodiscard]] const piece* first(part what) const {
    const auto it = std::ranges::find(pieces, what, &piece::what);
    return it == pieces.end() ? nullptr : &*it;
  }
  [[nodiscard]] std::size_t frames() const {
    return static_cast<std::size_t>(std::lround(seconds * rate));
  }
  // The song that a signal of so many frames has at its end.
  static double song_in(std::size_t frames) {
    const double more = static_cast<double>(frames) / rate - score().seconds;
    return more < 2 ? 0 : more - 1 - mark_seconds - 0.4;
  }
  // The score of a signal: how long its song is, and how loud its first mark and first sweep are.
  static score of(const stereo& played, std::size_t frames);
  [[nodiscard]] double shade(double hz) const { // of a sweep at this pitch, against its level
    return treble_db == 0
               ? 1
               : from_db(treble_db * std::min(rise(hz, 1400, 2000), 1 - rise(hz, 5000, 7000)));
  }
};
inline constexpr double marks_db = -12; // when `by_db` is 0

// A short rising tone, 500 to 8000 Hz. The falling one says left and right.
inline double chirp(double t, double length, bool falling = false) {
  if (t < 0 || t >= length)
    return 0;
  const double from = falling ? 8000 : 500, to = falling ? 500 : 8000;
  return std::sin(2 * pi * (from * t + (to - from) * t * t / (2 * length))) *
         (0.5 - 0.5 * std::cos(2 * pi * t / length));
}
inline score score::of(const stereo& played, std::size_t frames) {
  const score usual;
  // How loud something is in it, dB, to a twentieth: a file has 24 bits.
  const auto level_of = [&](double start, double length, auto&& due_at) {
    const auto from = static_cast<std::size_t>(std::lround(start * rate));
    double with = 0, own = 0;
    for (std::size_t i = 0; i < static_cast<std::size_t>(length * rate); ++i) {
      const double due = due_at(static_cast<double>(i) / rate);
      with += due * played[0].at(from + i), own += due * due;
    }
    return std::round(20 * db(std::max(1e-9, with / own))) / 20;
  };
  const double by =
      level_of(usual.marks[0], mark_seconds, [](double t) { return chirp(t, mark_seconds); }) -
      marks_db;
  const piece& sweep = *usual.first(part::sweep);
  const double at = up_through_all.fold() * std::log(3000 / up_through_all.from);
  const double treble =
      level_of(sweep.start + at, 0.05, [&](double t) { return up_through_all.at(at + t); }) - by -
      sweep.level;
  return score(song_in(frames), by, treble);
}
// 0 to 1 within 10 ms around `at`.
inline double step_at(double t, double at) {
  return 0.5 - 0.5 * std::cos(pi * std::clamp((t - at) / 0.01 + 0.5, 0., 1.));
}

// Something like a song, for when there is none: a kick and a bass line in the middle, chords to
// both sides and a hat on the right; four bars loud, two quiet, and loud again. Always the same.
inline stereo stand_in(double seconds) {
  stereo out;
  const double beat = 60. / 112;
  constexpr double notes[]{41.2, 41.2, 49, 36.7, 41.2, 55, 61.7, 49};
  std::uint32_t seed = 1;
  double before = 0;
  for (std::size_t i = 0; i < static_cast<std::size_t>(seconds * rate); ++i) {
    const double t = static_cast<double>(i) / rate;
    const auto count = static_cast<std::size_t>(t / beat);
    const double in = t - static_cast<double>(count) * beat, half = std::fmod(t, beat / 2);
    const double much = count / 4 % 6 >= 4 ? 0.12 : 1;
    const double kick =
        std::exp(-in / 0.12) * std::sin(2 * pi * (48 * in + 6 * (1 - std::exp(-in / 0.03))));
    const double note = notes[count % 8];
    const double bass = std::exp(-in / 0.4) * std::min(1., in / 0.005) *
                        (std::sin(2 * pi * note * in) + 0.4 * std::sin(4 * pi * note * in));
    std::array<double, 2> chord{};
    std::size_t side = 0;
    for (const double hz : {220., 277.2, 329.6, 440., 880., 987.8}) {
      const double one = std::sin(2 * pi * hz * t) * (0.8 + 0.2 * std::sin(2 * pi * 0.7 * t + hz));
      chord[side] += one, chord[1 - side] += 0.3 * one;
      side = 1 - side;
    }
    seed = seed * 1664525 + 1013904223;
    const double noise = static_cast<double>(seed) / 2147483648. - 1;
    const double hat = (noise - before) * std::exp(-half / 0.03);
    before = noise;
    const double ends = std::min({1., t / 0.02, (seconds - t) / 0.02});
    for (std::size_t c = 0; c < 2; ++c)
      out[c].push_back(ends * much *
                       (0.34 * kick + 0.2 * bass + 0.05 * chord[c] + (c == 0 ? 0.03 : 0.08) * hat));
  }
  return out;
}

// The whole signal. `song` is as long as the score's, at 48 kHz.
inline stereo perform(const score& what, const stereo& song = {}) {
  static const many_tones many;
  const std::size_t frames = what.frames();
  stereo out{signal(frames), signal(frames)};
  const auto put = [&](double from, double length, auto&& value) { // value(t, frame, channel)
    const auto first = static_cast<std::size_t>(std::lround(from * rate));
    const auto last =
        std::min(first + static_cast<std::size_t>(std::lround(length * rate)), frames);
    for (std::size_t c = 0; c < 2; ++c)
      for (std::size_t i = first; i < last; ++i)
        out[c][i] += value(static_cast<double>(i - first) / rate, i - first, c);
  };
  for (const double at : what.marks)
    put(at, mark_seconds, [&](double t, std::size_t, std::size_t) {
      return from_db(marks_db + what.by_db) * chirp(t, mark_seconds);
    });
  for (const piece& p : what.pieces) {
    const double top = from_db(p.level);
    const auto ends = [&](double t) {
      return step_at(t, 0.005) * (1 - step_at(t, p.seconds - 0.005));
    };
    const auto alike = [&](auto&& value) { // the same in both channels
      put(p.start, p.seconds, [&](double t, std::size_t, std::size_t) { return value(t); });
    };
    switch (p.what) {
    case part::quiet:
      break;
    case part::left:
    case part::right:
      put(p.start, p.seconds, [&](double t, std::size_t, std::size_t c) {
        return (c == 0) == (p.what == part::left) ? top * chirp(t, mark_seconds, true) : 0;
      });
      break;
    case part::sweep:
      alike([&](double t) {
        return top * up_through_all.at(t) *
               what.shade(up_through_all.from * std::exp(t / up_through_all.fold()));
      });
      break;
    case part::stairs:
      alike([&](double t) {
        double level = from_db(stairs_first);
        for (int i = 1; i < stair_count; ++i)
          level += (from_db(stairs_first + stairs_step * i) -
                    from_db(stairs_first + stairs_step * (i - 1))) *
                   step_at(t, i * stair_seconds);
        return ends(t) * from_db(what.by_db) * level * std::sin(2 * pi * p.hz * t);
      });
      break;
    case part::jump:
      alike([&](double t) {
        const double up = step_at(t, 2) - step_at(t, 4), low = from_db(soft + what.by_db);
        return ends(t) * ((low + up * (top - low)) * std::sin(2 * pi * p.hz * t) +
                          low * std::sin(2 * pi * p.other * t));
      });
      break;
    case part::many:
      put(p.start, p.seconds, [&](double t, std::size_t i, std::size_t c) {
        return ends(t) * from_db(p.level - many_tones::top_db) *
               many.one[c][i % many_tones::period];
      });
      break;
    case part::bursts:
      alike([&](double t) {
        const double in = std::fmod(t, 0.6), length = 5 / p.hz;
        return in < length ? top * std::sin(2 * pi * p.hz * in) *
                                 (0.5 - 0.5 * std::cos(2 * pi * in / length))
                           : 0;
      });
      break;
    case part::song:
      put(p.start, p.seconds, [&](double, std::size_t i, std::size_t c) {
        return i < song[c].size() ? song[c][i] : 0;
      });
      break;
    }
  }
  return out;
}
} // namespace kit
