// One song in several forms for listening: plain, through Contour, and as each device gave it. A
// device's form is freed of the sound card's curve and lies on the original's clock, and all are
// equally loud at 1 kHz.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <random>
#include <span>
#include <string>
#include <vector>
#include <vtr/contour/model.hpp>
#include <vtr/filter_design/response.hpp>

#include "words.hpp"

namespace kit {
struct version {
  std::string name;
  stereo sound;       // at `rate`
  double matched = 0; // dB that it was made louder, for 1 kHz's sake and so that all have room
  double wanders = 0; // dB by which 1 kHz moves during the song, so that only its mean is matched
  double from = 0;    // and `to`: the pitches that were made equally loud, Hz; 0 in the plain one
  double to = 0;
  double loud = 0; // as a whole, as an ear hears it, dB to a tenth
};
// No form of the song is raised by more, dB: its hiss would be raised too.
inline constexpr double raised_at_most = 24;

// Makes 1 kHz in the song as loud as in `plain`, over the whole passage and both channels: the
// power of a third of an octave, or of a wider band where the song has too little there. Both
// channels by the same, so that one that is softer than the other stays so. False, and nothing is
// changed, when it would have to be raised too far.
inline bool match_at_1k(version& of, const stereo& plain) {
  const std::size_t n = power_of_two(plain[0].size());
  const auto spectra = [&](const stereo& x) {
    return std::array{transformed(x[0], n), transformed(x[1], n)};
  };
  const auto its = spectra(of.sound), due = spectra(plain);
  const auto power = [&](const std::array<spectrum, 2>& all, double octaves) {
    const double from = 1000 * std::exp2(-octaves / 2), to = 1000 * std::exp2(octaves / 2);
    double sum = 0;
    for (std::size_t i = 1; i < n / 2; ++i)
      if (const double hz = pitch_of(i, n, rate); hz >= from && hz < to)
        sum += std::norm(all[0][i]) + std::norm(all[1][i]);
    return sum;
  };
  double octaves = 0.31; // 898 to 1113 Hz: the note a'' at 880 Hz stays outside
  while (octaves < 4 && power(due, octaves) < 1e-4 * power(due, 20))
    octaves *= 2;
  const double here = power(its, octaves), there = power(due, octaves);
  const double by = here > 0 && there > 0 ? std::sqrt(there / here) : 1;
  if (db(by) > raised_at_most)
    return false;
  of.matched = db(by);
  of.from = 1000 * std::exp2(-octaves / 2), of.to = 1000 * std::exp2(octaves / 2);
  for (auto& side : of.sound)
    for (double& x : side)
      x *= by;
  return true;
}

// The song as the device gave it: the recording through the card's curve upside down, from 15 Hz
// to 20 kHz.
inline version as_heard(const std::string& name, const result& of, const take& card,
                        const score& what) {
  version out{.name = name, .sound = {}};
  const piece& song = *what.first(part::song);
  for (std::size_t side = 0; side < 2; ++side) {
    const auto& at_1k = of.run.ears[side].song->at_1k;
    out.wanders = std::max(out.wanders, at_1k.high - at_1k.low);
    const spectrum& through = card.ears[side].filter.places();
    spectrum back(through.size());
    for (std::size_t i = 0; i < back.size(); ++i) {
      const double hz = std::fabs(pitch_of(i, back.size(), rate));
      back[i] = std::conj(through[i]) / (std::norm(through[i]) + 1e-12) *
                (rise(hz, 10, 15) * (1 - rise(hz, 20000, 21500)));
    }
    const signal whole = filtered(of.run.even[side], std::move(back));
    const auto part = detail::cut(whole, song.start, song.seconds);
    out.sound[side].assign(part.begin(), part.end());
  }
  return out;
}

inline version through_contour(const stereo& song, double bass, double treble) {
  version out{.name = say("Contour, bass %.2f, treble %.2f", bass, treble), .sound = song};
  // Without its room: what is too loud is brought down for all versions alike.
  const auto filters = vtr::contour::prepare(rate, {bass, treble});
  if (!filters)
    return out;
  for (auto& side : out.sound)
    for (const auto& s : *filters) {
      double one = 0, two = 0;
      for (auto& x : side) {
        const double y = s.b0 * x + one;
        one = s.b1 * x - s.a1 * y + two;
        two = s.b2 * x - s.a2 * y;
        x = y;
      }
    }
  return out;
}

// How loud all of it is to an ear, dB: ITU-R BS.1770's two filters at 48 kHz and the mean power,
// without its gates; to a tenth, and never below -100.
inline double loudness_as_a_whole(const stereo& sound) {
  struct step {
    double b0, b1, b2, a1, a2;
  };
  constexpr std::array steps{
      step{1.53512485958697, -2.69169618940638, 1.19839281085285, -1.69065929318241,
           0.73248077421585},
      step{1, -2, 1, -1.99004745483398, 0.99007225036621},
  };
  double sum = 0;
  for (const auto& side : sound) {
    std::array<std::array<double, 2>, 2> kept{};
    for (double x : side) {
      for (std::size_t k = 0; k < 2; ++k) {
        const step& s = steps[k];
        const double y = s.b0 * x + kept[k][0];
        kept[k][0] = s.b1 * x - s.a1 * y + kept[k][1];
        kept[k][1] = s.b2 * x - s.a2 * y;
        x = y;
      }
      sum += x * x;
    }
  }
  const double mean = sum / std::max(1., static_cast<double>(sound[0].size()));
  return std::round(10 * std::max(-100., 10 * std::log10(mean + 1e-30) - 0.691)) / 10;
}

// All of them softer by the same amount, so that the loudest stays below full scale; and notes how
// loud each is as a whole then.
inline void make_room(std::span<version> all) {
  double most = 0;
  for (const auto& each : all)
    for (const auto& side : each.sound)
      for (const double x : side)
        most = std::max(most, std::fabs(x));
  const double less = std::min(1., from_db(-1) / std::max(most, 1e-9));
  for (auto& each : all) {
    for (auto& side : each.sound)
      for (double& x : side)
        x *= less;
    each.matched += db(less);
    each.loud = loudness_as_a_whole(each.sound);
  }
}

// 16 bits, both channels in turn, as base64 for a page. The dither makes the rounding a steady
// hiss below any recording's noise.
inline std::string in_letters(const stereo& sound) {
  std::minstd_rand random(1);
  const auto part = [&] { return static_cast<double>(random()) / std::minstd_rand::max(); };
  std::string bytes;
  bytes.reserve(4 * sound[0].size());
  for (std::size_t i = 0; i < sound[0].size(); ++i)
    for (const auto& side : sound) {
      const double x = std::clamp(side[i] * 32767 + part() - part(), -32768., 32767.);
      const auto value = static_cast<unsigned>(std::lround(x)) & 0xffff;
      bytes += static_cast<char>(value & 255);
      bytes += static_cast<char>(value >> 8);
    }
  static constexpr char letters[] =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string out;
  out.reserve(bytes.size() * 4 / 3 + 4);
  for (std::size_t i = 0; i < bytes.size(); i += 3) {
    unsigned three = 0;
    for (std::size_t k = 0; k < 3; ++k)
      three = three << 8 | (i + k < bytes.size() ? static_cast<unsigned char>(bytes[i + k]) : 0);
    for (std::size_t k = 0; k < 4; ++k)
      out += i + k > bytes.size() ? '=' : letters[three >> (18 - 6 * k) & 63];
  }
  return out;
}
} // namespace kit
