// From readings to an answer: what does the device do, beside its curve? Every answer needs a sign
// of its own, and "a plain filter" that nothing is left over which the sound card does not leave
// too.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <vector>

#include "curves.hpp"
#include "take.hpp"

namespace kit {
inline constexpr std::array<const char*, ranges> range_names{"bass", "middle", "treble"};
inline double added(double a, double b) { // two powers, in dB
  return 10 * std::log10(std::pow(10, a / 10) + std::pow(10, b / 10));
}
inline double without(double all, double part) { // the power that is left
  const double left = std::pow(10, all / 10) - std::pow(10, part / 10);
  return left > 0 ? 10 * std::log10(left) : -200;
}

struct findings {
  // Several may hold at once; `plain` only alone, and `unexplained` only when nothing else does.
  bool plain = false, follows = false, bends = false, overtones = false, noise = false,
       mixes = false, drifts = false, wanders = false, rings = false, unexplained = false;

  // A gain that a detector moves.
  double steady = 0, steady_hz = 0; // dB that a loud tone comes out louder than a soft one
  double beyond = 0;                // of it, what no bending can have done, dB
  double begins = 0;                // the softest level at which it has moved, dB
  // The largest difference between two sweeps, over a third of an octave: dB that the louder one
  // (`apart_loud`, dB) has a higher curve than the softer, and what no bending can have done.
  double apart = 0, apart_hz = 0, apart_beyond = 0, apart_loud = 0, apart_soft = 0;
  bool apart_unclear = false; // it is where overtones are too high to be heard
  bool treble_apart = false;  // and it is enough to be told
  double quiet = 0;     // dB that very soft tones are louder than due; 0 when bending explains it
  double explained = 0; // dB less left over of the song when the gain may move
  // A wave that is bent: gain and overtones change together, at once.
  double bent = 0, bent_hz = 0, bent_percent = 0, bent_level = 0; // where it is worst
  bool soft_end = false; // the soft tones are bent, and not the loud
  double most_overtones = 0, overtones_hz = 0, overtones_level = 0; // percent of a tone
  double noise_loud = 0, noise_soft = 0;                            // of it, dB against the tones
  double noise_more = 0;                       // dB more under loud tones than in silence
  bool noise_hidden = false;                   // it may be noise, or the moving gain's own trace
  double leak = 0, leak_hz = 0, card_leak = 0; // the worst from the other channel, dB
  double drift = 0;                            // dB from the first mark to the last
  double wander = 0;                           // dB between the loudest and the softest mark
  double left_over = 0, expected = 0; // of the song, dB; and by the card and the noise alone

  [[nodiscard]] std::string names() const { // for tests, and beside a kept take
    std::string out;
    for (const auto& [is, name] : {std::pair{plain, "plain"},
                                   {follows, "follows"},
                                   {bends, "bends"},
                                   {overtones, "overtones"},
                                   {noise, "noise"},
                                   {mixes, "mixes"},
                                   {drifts, "drifts"},
                                   {wanders, "wanders"},
                                   {rings, "rings"},
                                   {unexplained, "unexplained"}})
      if (is)
        out += (out.empty() ? "" : " ") + std::string(name);
    return out;
  }
};

namespace detail {
// The overtones of a steady tone beyond the card's, percent. A card distorts a louder tone more,
// and the device made it louder: the second harmonic grows as the tone does.
inline double more_overtones(double its, double cards, double its_db, double cards_db) {
  return std::max(0., its - 1.5 * std::max(1., from_db(its_db - cards_db)) * cards);
}
struct step {
  double level, gain, overtones; // dB, dB, percent
  double unsure;                 // dB by which noise alone moves the gain, as a rule
};
inline std::vector<step> steps_of(const ear& run, const ear& card, std::size_t tone) {
  std::vector<step> out;
  for (std::size_t i = 0; i < static_cast<std::size_t>(stair_count); ++i) {
    const stair &a = run.stairs[tone][i], &b = card.stairs[tone][i];
    // Of a hiss, a tone's window of 0.5 s takes in 3 Hz out of 24,000, and half of that is in its
    // phase.
    const double hiss = std::pow(10, (run.noise - a.heard) / 10) * 3 / 24000 / 2;
    out.push_back({a.level, a.gain - b.gain,
                   more_overtones(a.distortion, b.distortion, a.heard, b.heard),
                   8.7 * std::sqrt(hiss)});
  }
  return out;
}
// A bent wave that loses gain has overtones of at least a fifth of what it lost: a third for a
// soft bend, all of it where the tips are cut. What is left of a change after five times the
// overtones needs a detector. The dB that so many percent of overtones may have cost:
inline double loss_for(double overtones) { return -db(1 - std::min(5 * overtones, 90.) / 100); }

inline void look_at_tones(findings& out, const ear& run, const ear& card) {
  for (std::size_t t = 0; t < std::min(run.stairs.size(), card.stairs.size()); ++t) {
    const auto all = steps_of(run, card, t);
    for (const auto& low : all)
      for (const auto& high : all) {
        // Above 5 % the shape decides, and the rule does not hold.
        if (high.level <= low.level || low.overtones > 5 || high.overtones > 5)
          continue;
        const double moved = high.gain - low.gain;
        const double beyond = std::fabs(moved) - loss_for(low.overtones + high.overtones) -
                              4 * std::hypot(low.unsure, high.unsure);
        if (beyond > out.beyond)
          out.beyond = beyond, out.steady = moved, out.steady_hz = tones[t];
      }
    // Noise makes overtones at one level by accident, a device at the next one too. Only the
    // loudest step may have them alone: there the noise is lowest, and a device may just begin.
    for (std::size_t i = 0; i < all.size(); ++i) {
      const double beside = i + 1 == all.size()
                                ? all[i].overtones
                                : std::max(all[i + 1].overtones, i > 0 ? all[i - 1].overtones : 0);
      if (const double sure = std::min(all[i].overtones, beside); sure > out.most_overtones)
        out.most_overtones = sure, out.overtones_hz = tones[t], out.overtones_level = all[i].level;
    }
    double worst_soft = 0, worst_loud = 0;
    for (const auto& each : all) {
      auto& worst = &each - all.data() < stair_count / 2 ? worst_soft : worst_loud;
      worst = std::max(worst, each.overtones);
      // Against the neighbor that is bent least.
      const auto least = std::ranges::min_element(all, {}, &step::overtones);
      if (const double lost = least->gain - each.gain;
          each.overtones > 0.3 && lost > 0.02 && each.overtones > out.bent_percent &&
          (each.overtones > 5 || lost < loss_for(each.overtones)))
        out.bent = lost, out.bent_hz = tones[t], out.bent_percent = each.overtones,
        out.bent_level = each.level;
    }
    if (out.bent_hz == tones[t])
      out.soft_end = worst_soft > worst_loud;
  }
  for (std::size_t t = 0; t < run.stairs.size(); ++t)
    if (tones[t] == out.steady_hz) {
      const auto all = steps_of(run, card, t);
      out.begins = all.back().level;
      for (const auto& each : all)
        if (std::fabs(each.gain - all.front().gain) > 0.1) {
          out.begins = each.level;
          break;
        }
    }
}
// The harmonics of all pitches, from the three sweeps; a single pitch may be an accident, so the
// middle one of five counts.
inline void look_at_sweeps(findings& out, const ear& run, const ear& card) {
  for (std::size_t s = 0; s < 3; ++s)
    for (std::size_t k = 0; k < 2; ++k) {
      const auto &a = run.over[s][k], &b = card.over[s][k];
      signal more;
      for (std::size_t i = 0; i < std::min(a.size(), b.size()); ++i)
        more.push_back(more_overtones(a[i].percent, b[i].percent, db(run.at[s].at(a[i].hz)),
                                      db(card.at[s].at(b[i].hz))));
      for (std::size_t i = 2; i + 2 < more.size(); ++i)
        if (const double now = quantile({more.begin() + static_cast<std::ptrdiff_t>(i) - 2,
                                         more.begin() + static_cast<std::ptrdiff_t>(i) + 3},
                                        0.5);
            now > 1.5 * out.most_overtones)
          out.most_overtones = now, out.overtones_hz = a[i].hz, out.overtones_level = run.sweeps[s];
    }
}
// The same pitches at three levels: a filter gives them one curve.
inline void look_at_levels(findings& out, const ear& run, const ear& card) {
  struct place {
    double gain, unsure, overtones; // dB, dB, percent
  };
  const auto place_of = [&](std::size_t s, double hz) {
    place one{};
    double noise = 0;
    for (int i = -4; i <= 4; ++i) {
      const double at = hz * std::exp2(i / 24.);
      one.gain += db(run.at[s].at(at) / card.at[s].at(at)) / 9;
      for (const auto* each : {&run, &card})
        noise += std::pow(from_db(each->nothing_level - each->sweeps[s]) * each->nothing.at(at) /
                              each->at[s].at(at),
                          2) /
                 9;
    }
    one.unsure = 8.7 * std::sqrt(noise);
    for (std::size_t k = 0; k < 2; ++k) {
      const auto &a = run.over[s][k], &b = card.over[s][k];
      signal some;
      for (std::size_t i = 0; i < std::min(a.size(), b.size()); ++i)
        if (std::fabs(std::log2(a[i].hz / hz)) < 0.2)
          some.push_back(more_overtones(a[i].percent, b[i].percent, db(run.at[s].at(a[i].hz)),
                                        db(card.at[s].at(b[i].hz))));
      if (!some.empty())
        one.overtones = std::hypot(one.overtones, quantile(std::move(some), 0.5));
    }
    return one;
  };
  // What changes with time alone is as much for all pitches, and the marks have it.
  const auto by_time = [&](std::size_t s) {
    return out.drifts
               ? (run.marks[s + 1] - card.marks[s + 1] + run.marks[s + 2] - card.marks[s + 2]) / 2
               : 0;
  };
  for (double hz = 25; hz < 17000; hz *= std::exp2(1. / 3)) {
    // With its neighbors it reaches a sixth of an octave higher, and above 6.6 kHz the third
    // harmonic is not heard: a wave that is bent there seems to be turned down.
    const bool unclear = hz * std::exp2(1. / 6) > 6600;
    if (unclear && !out.apart_unclear) {
      if (out.apart_beyond > 0.1)
        return;
      out.apart_unclear = true, out.apart_beyond = 0;
    }
    const std::array all{place_of(0, hz), place_of(1, hz), place_of(2, hz)};
    for (const auto& [l, s] : {std::pair<std::size_t, std::size_t>{1, 0}, {0, 2}, {1, 2}}) {
      const double apart = all[l].gain - by_time(l) - all[s].gain + by_time(s),
                   sure = std::fabs(apart) - all[l].unsure - all[s].unsure,
                   beyond = sure - loss_for(all[l].overtones + all[s].overtones);
      if (beyond > out.apart_beyond)
        out.apart = apart, out.apart_hz = hz, out.apart_beyond = beyond,
        out.apart_loud = run.sweeps[l], out.apart_soft = run.sweeps[s];
      // A loud pitch that lost no more than its overtones explain.
      if (apart < 0 && sure > 0.05 && beyond <= 0 && all[l].overtones > 0.3 &&
          all[l].overtones > out.bent_percent)
        out.bent = -apart, out.bent_hz = hz, out.bent_percent = all[l].overtones,
        out.bent_level = run.sweeps[l], out.soft_end = false;
    }
  }
}
} // namespace detail

inline findings judge(const take& run, const take& card, std::size_t side = 0) {
  findings out;
  const auto &ear = run.ears[side], &dry = card.ears[side];
  out.rings = ear.rings_on;
  if (!run.whole || !card.whole || out.rings)
    return out;
  detail::look_at_tones(out, ear, dry);
  const double tones_have = out.most_overtones;
  detail::look_at_sweeps(out, ear, dry);

  // The other channel.
  out.leak = out.card_leak = -200;
  // An overtone may lie on one of the other channel's tones, so the middle one of five counts.
  const auto leaks = [](const kit::ear& one) {
    signal all, out_of;
    for (const auto& [hz, through] : one.many->crossings)
      all.push_back(std::max(-200., db(std::abs(through) / one.filter.at(hz))));
    for (std::size_t i = 0; i < all.size(); ++i) {
      const std::size_t from = std::clamp<std::size_t>(i, 2, all.size() - 3) - 2;
      out_of.push_back(quantile({all.begin() + static_cast<std::ptrdiff_t>(from),
                                 all.begin() + static_cast<std::ptrdiff_t>(from) + 5},
                                0.5));
    }
    return out_of;
  };
  const auto its = leaks(ear), cards_leaks = leaks(dry);
  for (std::size_t i = 0; i < its.size(); ++i)
    if (its[i] > out.leak)
      out.leak = its[i], out.leak_hz = ear.many->crossings[i].hz;
  out.card_leak = *std::ranges::max_element(cards_leaks);
  out.mixes = out.leak > -40 && out.leak > out.card_leak + 6;

  // The chirps, all alike: does it get louder or softer from one to the next?
  signal way;
  for (std::size_t i = 0; i < ear.marks.size(); ++i)
    way.push_back(ear.marks[i] - dry.marks[i]);
  double there = 0, back = 0;
  for (std::size_t i = 1; i < way.size(); ++i)
    (way[i] > way[i - 1] ? there : back) += std::fabs(way[i] - way[i - 1]);
  out.drift = way.back() - way.front();
  out.drifts = std::fabs(out.drift) > 0.1 && std::min(there, back) < 0.1 * std::max(there, back);
  // Up and down again, and two of the steady tones too, from step to step while they are soft: that
  // is its own doing. A gain that the level moves goes one way there, and so does what cools down.
  // In the softest step a gain may still come back from the loud sound before it.
  out.wander = *std::ranges::max_element(way) - *std::ranges::min_element(way);
  int up_and_down = 0;
  for (std::size_t t = 0; t < std::min(ear.stairs.size(), dry.stairs.size()); ++t) {
    const auto all = detail::steps_of(ear, dry, t);
    double up = 0, down = 0;
    for (std::size_t i = 2; i < 5; ++i)
      (all[i].gain > all[i - 1].gain ? up : down) += std::fabs(all[i].gain - all[i - 1].gain);
    up_and_down += std::min(up, down) > 0.1;
  }
  out.wanders = out.wander > 0.1 && up_and_down >= 2;

  // A gain that a detector moves: a change of a steady tone that no overtones go with, or of one
  // sweep against another, or of what is very soft; a tone that takes its time; or a song of which
  // clearly less is left over when the gain may move.
  detail::look_at_levels(out, ear, dry);
  const auto& softly = ear.many->soft;
  out.quiet = softly.gain - dry.many->soft.gain;
  // The sweeps have one sound in both channels, these tones only one's own. When the channels are
  // mixed, or the gain changes with time, the same tones played loud tell what is due instead.
  const bool beside_loud = out.mixes || out.drifts;
  if (beside_loud)
    out.quiet -= ear.many->loud.gain - dry.many->loud.gain;
  // Noise lies on the tones' own places too, 36 of the 13,600 up to 20 kHz.
  double hiss = 0;
  for (const double each : softly.noise)
    hiss += std::pow(10, each / 10);
  const double unsure = 8.7 * std::sqrt(hiss * 36 / 13600 / 2);
  double made = from_db(*std::ranges::max_element(softly.made));
  if (beside_loud)
    made += from_db(*std::ranges::max_element(ear.many->loud.made));
  const bool quiet_moves = std::fabs(out.quiet) > 0.1 + 4 * unsure + detail::loss_for(100 * made);
  const auto& song = *ear.song;
  double swing = 0, card_swing = 0;
  for (std::size_t b = 0; b < 3; ++b)
    if (const double now = song.bands[b].high - song.bands[b].low; now > swing)
      swing = now, card_swing = dry.song->bands[b].high - dry.song->bands[b].low;
  out.explained = song.left_after_gain - song.left_after_moving;
  out.bends = out.bent > 0.05;
  // A gain that moves also explains a part of a cut tip, which is gone within a wave.
  const bool in_song = out.explained > (out.bends ? 6 : 3) && swing > card_swing + 0.1;
  // Beside a bass whose tips are cut, 1 kHz loses what the cut takes, and that may settle slowly.
  const bool takes_time = std::ranges::any_of(ear.jumps, [&](const reaction& r) {
    const bool beside = &r == &ear.jumps[1];
    return r.hz > 100 && !(out.bends && beside) &&
           std::max(r.down_ms, r.back_ms) > 2.5 * r.least_ms;
  });
  // A bent wave is known at a few levels alone, and its overtones hide in noise at others.
  const bool apart = out.apart_beyond > (out.bends ? 0.5 : 0.1);
  // What goes up and down by itself looks like all of these.
  out.follows = !out.wanders && (in_song || (out.beyond > 0.1 && !out.drifts) || takes_time ||
                                 (apart && !out.apart_unclear) || quiet_moves);
  out.treble_apart = apart && out.apart_unclear && !out.wanders;
  if (!quiet_moves || out.wanders)
    out.quiet = 0;

  out.overtones = !out.bends && out.most_overtones > 0.02;

  // Noise under the tones, against that of silence and what the card has under them.
  const auto& many = *ear.many;
  const auto& cards = *dry.many;
  out.noise_loud = out.noise_soft = -200;
  for (std::size_t r = 0; r < ranges; ++r) {
    const auto look = [&](const under_many::one_level& level, const under_many::one_level& other,
                          double& to) {
      const double here = level.noise[r] + level.tones_db;
      // What the card adds under its tones, beyond its silence, it adds here too.
      const double more =
          without(other.noise[r] + other.tones_db, cards.silence[r]) - other.tones_db;
      const double usual = added(many.silence[r], more + level.tones_db);
      // The bass has a hundred places alone, so its noise is uncertain by a decibel.
      if (here > usual + (r == 0 ? 4 : 2)) {
        to = std::max(to, level.noise[r]);
        out.noise_more = std::max(out.noise_more, here - many.silence[r]);
      }
    };
    look(many.loud, cards.loud, out.noise_loud);
    look(many.soft, cards.soft, out.noise_soft);
  }
  // A gain that moves makes such a rest of its own, where the sound is loud enough to move it.
  out.noise_hidden =
      (out.follows || out.wanders) && out.noise_loud > -200 && out.noise_soft <= -200;
  out.noise = std::max(out.noise_loud, out.noise_soft) > -200 && !out.noise_hidden;
  // Overtones that the sweeps alone have, softer than such a noise, may be that noise.
  if (out.noise && out.most_overtones > tones_have &&
      out.most_overtones < 100 * from_db(out.noise_loud))
    out.overtones = false;

  // What is left over, and what must be left over.
  out.left_over = song.left_over;
  out.expected =
      added(without(dry.song->left_over, dry.noise - dry.song->level), ear.noise - song.level);
  const bool named = out.follows || out.bends || out.overtones || out.noise || out.mixes ||
                     out.drifts || out.wanders;
  // The simulated devices that are plain filters are at most 2 dB over what is expected.
  const bool near = song.left_over < out.expected + 4 && !apart;
  out.plain = !named && near;
  out.unexplained = !named && !near;
  return out;
}
} // namespace kit
