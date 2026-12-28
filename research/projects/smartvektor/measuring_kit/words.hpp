// The answer in words: about the sound card, about a device, and what one device does that another
// does not.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <vector>

#include "verdict.hpp"

namespace kit {
// Everything that is known of one device at one setting.
struct result {
  take run;
  findings found, right;      // in the left channel, and in the right one
  std::array<curve, 2> shape; // of each channel
  nearest like;               // to the left one
  // dB that the right channel is louder: at 1 kHz, and where they differ most.
  struct {
    double at_1k = 0, most = 0, hz = 0;
  } apart;
};
inline result result_of(take run, const take& card) {
  result out;
  out.found = judge(run, card);
  out.right = judge(run, card, 1);
  for (std::size_t side = 0; side < 2; ++side)
    out.shape[side] = compare(run.ears[side].filter, card.ears[side].filter);
  out.like = contour_like(out.shape[0]);
  const auto &left = out.shape[0], &right = out.shape[1];
  out.apart.at_1k = right.at_1k - left.at_1k;
  for (std::size_t i = 0; i < left.hz.size(); ++i)
    if (const double by = right.gain[i] - left.gain[i] + out.apart.at_1k;
        left.hz[i] > 28 && left.hz[i] < 16000 && std::max(left.gain[i], right.gain[i]) > -30 &&
        std::fabs(by) > std::fabs(out.apart.most))
      out.apart.most = by, out.apart.hz = left.hz[i];
  out.run = std::move(run);
  return out;
}
// Whether neither channel does more than a wire.
inline bool changes_nothing(const result& of) {
  return of.found.plain && of.right.plain && std::ranges::all_of(of.shape, [](const curve& c) {
           for (std::size_t i = 0; i < c.hz.size(); ++i)
             if (c.hz[i] > 28 && c.hz[i] < 16000 &&
                 (std::fabs(c.gain[i] + c.at_1k) > 0.2 || std::fabs(c.excess[i]) > 5))
               return false;
           return !c.inverted;
         });
}

// Why the sound card, or what Windows does to the sound, is not fit for this. Empty when it is.
inline std::vector<complaint> about_card(const take& run) {
  std::vector<complaint> out;
  const auto& ear = run.ears[0];
  constexpr const char* where = "Sound settings, the output AND the input, Audio enhancements: Off";
  double low = 1e9, high = -1e9, at_low = 0, at_high = 0;
  for (double hz = 30; hz < 16000; hz *= 1.03) {
    const double g = db(ear.filter.at(hz) / ear.filter.at(1000));
    if (g < low)
      low = g, at_low = hz;
    if (g > high)
      high = g, at_high = hz;
  }
  if (high > 1 || low < -3)
    out.push_back({trouble::equalized,
                   say("With the cable alone the curve should be flat, and it goes from %.1f dB "
                       "(%.0f Hz) to %+.1f dB (%.0f Hz). An equalizer or an enhancement is on: %s.",
                       low, at_low, high, at_high, where)});
  double most = 0, most_hz = 0, overtones = 0;
  for (std::size_t t = 0; t < ear.stairs.size(); ++t)
    for (const auto& one : ear.stairs[t]) {
      if (const double by = one.gain - ear.stairs[t].front().gain; std::fabs(by) > std::fabs(most))
        most = by, most_hz = tones[t];
      overtones = std::max(overtones, &one - ear.stairs[t].data() > 4 ? one.distortion : 0);
    }
  if (std::fabs(most) > 0.3 && overtones > 0.5)
    out.push_back({trouble::overloaded,
                   say("With the cable alone a loud %.0f Hz already has %.1f %% overtones: the "
                       "output or the input is overloaded. Turn Windows' volume down a little.",
                       most_hz, overtones)});
  else if (std::fabs(most) > 0.3)
    out.push_back({trouble::follows,
                   say("With the cable alone something already turns the sound up or down with its "
                       "level (%+.1f dB at %.0f Hz). That is an enhancement: %s.",
                       most, most_hz, where)});
  else if (ear.song && ear.song->left_over > -45)
    out.push_back({trouble::unclean,
                   say("With the cable alone the song already differs by %.0f dB from what was "
                       "played. Something works on the sound: %s.",
                       ear.song->left_over, where)});
  return out;
}

struct account {
  std::vector<std::string> answers; // what it does beside its curve, the most telling first
  std::vector<std::string> details;
};

namespace detail {
// Whether a tone was given back what a jump took from it, within the 3 s that are heard.
inline bool came_back(const reaction& r) {
  return std::fabs(r.returned) > std::max(0.1, 0.5 * std::fabs(r.moved));
}
// "in 80 ms", from the two traces of a pitch, the one that moved more.
inline std::string times_of(const ear& run, bool bass) {
  const reaction* best = nullptr;
  for (const auto& r : run.jumps)
    if ((r.hz < 100) == bass && std::fabs(r.moved) > 0.15 &&
        (!best || std::fabs(r.moved) > std::fabs(best->moved)))
      best = &r;
  if (!best)
    return "";
  const auto time = [&](double ms) {
    return ms < best->least_ms ? say("in less than %.0f ms", best->least_ms)
                               : say("most of it in %.0f ms", ms);
  };
  std::string out = say(" When a sound gets 24 dB louder at once, %s goes %+.1f dB, %s",
                        bass ? "70 Hz" : "1 kHz", best->moved, time(best->down_ms).c_str());
  if (!came_back(*best))
    return out + say(", and is not back 3 s after the end (%.1f dB of it are).",
                     std::fabs(best->returned));
  // A gain that falls back evenly has begun after a sixth of its time.
  if (best->waits_ms > 30 && best->waits_ms > 0.5 * best->back_ms)
    out += say(", and afterwards waits for %.0f ms before it comes back, most of it by %.0f ms",
               best->waits_ms, best->back_ms);
  else
    out += ", and comes back " + time(best->back_ms);
  if (std::fabs(best->returned) < 0.8 * std::fabs(best->moved))
    out += say(" (after 3 s it has come %.1f dB)", std::fabs(best->returned));
  return out + ".";
}

// For who is no engineer, below each finding: is it much, and what might it sound like? The bounds
// are rules of thumb for music, not measured, and the page says so.
inline std::string to_the_ear(double much, double small, double large, const char* like) {
  return much < small   ? "To the ear: too small to hear, as a rule."
         : much < large ? say("To the ear: small. %s", like)
                        : say("To the ear: large enough to hear. %s", like);
}
// The same of a gain that moves, by where in the song it moves most.
inline std::string follower_to_the_ear(const findings& f, const ear& of) {
  std::array<double, ranges> swing{};
  for (std::size_t b = 0; b < ranges; ++b)
    swing[b] = of.song->bands[b].high - of.song->bands[b].low;
  const double most = *std::ranges::max_element(swing);
  const double apart = f.apart_unclear ? 0 : f.apart;
  const double moved = std::fabs(apart) > std::fabs(f.steady) ? apart : f.steady;
  if (std::fabs(f.quiet) > 2 * std::max(most, std::fabs(moved)))
    return to_the_ear(std::fabs(f.quiet), 0.5, 6,
                      f.quiet < 0 ? "Echoes and the ends of notes may fade away too soon."
                                  : "Echoes and the ends of notes may stay longer.");
  if (most < 0.2) { // this song does not move it, so the test's tones tell where it would
    const auto far = [&](std::size_t tone) {
      const auto& all = of.stairs[tone];
      return std::fabs(all.back().gain - all.front().gain);
    };
    swing = {far(0), far(2), f.apart_hz > 3000 ? std::fabs(apart) : 0};
  }
  const bool bass = swing[0] > 2 * swing[1], treble = swing[2] > 2 * swing[1];
  return to_the_ear(
      std::max(most, std::fabs(moved)), 0.3, 1,
      moved > 0 ? "Loud passages may stand out more than in the song."
      : bass    ? "The bass may be fuller in quiet passages than in loud ones."
      : treble
          ? "Loud cymbals and s sounds may come out softer than in the song."
          : "Loud passages are held back, so the music may sound denser and calmer, or flatter.");
}

inline void tell_findings(account& out, const result& it, const take& card, std::size_t side) {
  const auto& f = side == 0 ? it.found : it.right;
  const auto &ear = it.run.ears[side], &dry = card.ears[side];
  std::vector<std::string> say_so;
  if (f.rings)
    say_so.push_back("IT RINGS LONGER THAN THIS CAN HEAR: some pitch goes on for seconds. The "
                     "curve below is only near there, and nothing else can be said.");
  if (f.plain)
    say_so.push_back(say("%s, as far as this can see. The curve alone gives the song but for a "
                         "rest at %.0f dB, and the sound card and the noise alone leave one at "
                         "%.0f.",
                         changes_nothing(it) ? "IT CHANGES NOTHING, like a piece of wire"
                                             : "IT IS A PLAIN FILTER",
                         f.left_over, f.expected));
  if (f.follows) {
    std::string text = "IT FOLLOWS THE LEVEL.";
    if (f.beyond > 0.1)
      text += say(" A steady %.0f Hz changes by %+.1f dB between soft and loud%s", f.steady_hz,
                  f.steady,
                  f.begins <= ear.stairs[0][1].level ? ", already among the softest."
                  : f.begins >= ear.stairs[0][5].level
                      ? say(", only when loud: at %.0f dB and above.", f.begins).c_str()
                      : say(", and has begun to at %.0f dB.", f.begins).c_str());
    if (f.apart_beyond > 0.1 && !f.apart_unclear && std::fabs(f.apart) > std::fabs(f.steady) + 0.1)
      text += say(" At %.0f Hz the curve is another when it is loud: %+.1f dB between the sweep at "
                  "%.0f dB and the one at %.0f.",
                  f.apart_hz, f.apart, f.apart_soft, f.apart_loud);
    if (f.quiet != 0)
      text += say(" Very soft sounds, below about -48 dB, come out %.1f dB %s than the same sounds "
                  "when louder.",
                  std::fabs(f.quiet), f.quiet < 0 ? "softer" : "louder");
    const auto& bands = ear.song->bands;
    text += say(" In the song the bass moves by %.1f dB, the middle by %.1f and the treble by "
                "%.1f.",
                bands[0].high - bands[0].low, bands[1].high - bands[1].low,
                bands[2].high - bands[2].low);
    say_so.push_back(text + times_of(ear, true) + times_of(ear, false));
    say_so.push_back(say("Of the song the curve alone leaves a rest at %.0f dB, a gain that moves "
                         "in three bands one at %.0f, and the sound card alone %.0f.",
                         ear.song->left_over, ear.song->left_after_moving, dry.song->left_over));
    say_so.push_back(follower_to_the_ear(f, ear));
  }
  if (f.wanders) {
    say_so.push_back(say("ITS LOUDNESS GOES UP AND DOWN BY ITSELF, by about %.1f dB: the same "
                         "sound, played again and again, came out louder and softer by turns, soft "
                         "tones too. That is no heat. Whether it follows the level besides cannot "
                         "be told.",
                         f.wander));
    say_so.push_back(to_the_ear(f.wander, 0.3, 1, "Long tones may tremble or swell."));
  }
  if (f.bends) {
    say_so.push_back(
        f.soft_end
            ? say("IT BENDS SOFT SOUNDS: a %.0f Hz at %.0f dB has %.1f %% overtones and comes out "
                  "%.1f dB softer than a loud one.",
                  f.bent_hz, f.bent_level, f.bent_percent, f.bent)
            : say("IT IS OVERLOADED BY LOUD SOUNDS at this setting: a %.0f Hz at %.0f dB comes out "
                  "%.1f dB softer than its curve and has %.1f %% overtones. Both come at once: the "
                  "wave is bent, not turned down.",
                  f.bent_hz, f.bent_level, f.bent, f.bent_percent));
    say_so.push_back(f.soft_end
                         ? to_the_ear(f.bent_percent, 1, 1e9,
                                      "Quiet tones and the ends of notes may be a little rough, "
                                      "which goes when it gets louder.")
                         : to_the_ear(f.bent_percent, 0.3, 3, "Loud notes may be rough or fuzzy."));
  }
  if (f.overtones) {
    say_so.push_back(say("IT ADDS OVERTONES: %.2f %% to a %.0f Hz at %.0f dB.", f.most_overtones,
                         f.overtones_hz, f.overtones_level));
    // Those of a soft tone are softer still.
    say_so.push_back(
        f.overtones_level < -24
            ? to_the_ear(f.most_overtones, 1, 1e9,
                         "Quiet tones and the ends of notes may be a little rough.")
            : to_the_ear(f.most_overtones, 0.1, 1, "Tones may be a little fuller, or rougher."));
  }
  if (f.noise) {
    const double most = std::max(f.noise_loud, f.noise_soft);
    say_so.push_back(say("NOISE COMES WITH THE SOUND: under many tones there is up to %.0f dB more "
                         "of it than in silence, and it lies %.0f dB below them.",
                         f.noise_more, -most));
    say_so.push_back(to_the_ear(most, -70, -50, "A hiss may come and go with the music."));
  }
  if (f.noise_hidden)
    out.details.push_back(say("Under many loud tones something like noise lies %.0f dB below them. "
                              "A gain that moves leaves such a trace too, so whether noise comes "
                              "with the sound cannot be told here.",
                              -f.noise_loud));
  if (f.mixes) {
    double apart = 0, apart_hz = 0;
    for (const auto& [hz, gain] : ear.many->alone)
      if (std::fabs(gain) > std::fabs(apart))
        apart = gain, apart_hz = hz;
    say_so.push_back(say("IT MIXES THE CHANNELS: of a %.0f Hz in the right one, %.0f dB comes out "
                         "of the left (with the cable alone %.0f). So a sound in one channel alone "
                         "has another curve than below, by up to %+.1f dB at %.0f Hz.",
                         f.leak_hz, f.leak, std::max(-120., f.card_leak), apart, apart_hz));
    say_so.push_back(
        to_the_ear(f.leak, -30, -15, "The music may stand narrower, or wider, between your ears."));
  }
  if (f.drifts) {
    say_so.push_back(say("IT CHANGES SLOWLY: the same sound went %+.1f dB from the beginning of "
                         "this take to its end. Either it was switched on not long ago, or its "
                         "battery is low, or it turns the sound up after a long silence. The next "
                         "take tells: only the last comes again.",
                         f.drift));
    say_so.push_back(to_the_ear(std::fabs(f.drift), 0.3, 1,
                                "Hardly within a song, but it misleads who compares two units."));
  }
  if (f.unexplained) {
    say_so.push_back(say("SOMETHING IS LEFT UNEXPLAINED: a rest %.0f dB softer than the song "
                         "(%.1g %% of it), and the sound card and the noise alone leave one that "
                         "is %.0f dB softer. So it is no plain filter, and this cannot tell what "
                         "else it does.",
                         -f.left_over, 100 * from_db(f.left_over), -f.expected));
    say_so.push_back(to_the_ear(f.left_over, -45, -30, "Only listening tells as what."));
  }
  if (f.treble_apart) {
    const bool softer = f.apart < 0;
    say_so.push_back(
        say("LOUD TREBLE COMES OUT %s: %+.1f dB at %.0f Hz between the sweep at %.0f dB and the "
            "one at %.0f. Whether it is bent or turned %s cannot be told%s: overtones of such a "
            "pitch are too high to be heard.",
            softer ? "SOFTER" : "LOUDER", f.apart, f.apart_hz, f.apart_soft, f.apart_loud,
            softer ? "down" : "up",
            f.bends ? " from this alone, though the bending above would do it" : ""));
    say_so.push_back(to_the_ear(std::fabs(f.apart), 0.3, 1,
                                softer ? "Loud cymbals and s sounds may be softer, or rough."
                                       : "Loud cymbals and s sounds may be sharper."));
  }
  for (auto& each : say_so)
    out.answers.push_back(
        (side == 0 || each.starts_with("To the ear") ? "" : "In the right channel: ") +
        std::move(each));
}
// When the two channels are not alike, by more than the knob of a good unit is off.
inline void tell_sides(account& out, const result& it) {
  const auto& by = it.apart;
  if (std::fabs(by.most) <= 1)
    return;
  const auto one = [](double much) {
    return say("%.1f dB %s", std::fabs(much), much < 0 ? "softer" : "louder");
  };
  out.answers.push_back("THE TWO SIDES ARE NOT ALIKE: at 1 kHz the right one is " + one(by.at_1k) +
                        " than the left one, and at " + say("%.0f Hz ", by.hz) + one(by.most) +
                        ".");
  out.answers.push_back(to_the_ear(
      std::fabs(by.most), 1, 3, "The music, or its bass or treble alone, may lean to one side."));
}
} // namespace detail

// How loud the test is beside the song, from `test_over_song`.
inline std::string about_the_test(const std::array<double, 3>& over) {
  return say("The test has loud tones at every pitch. Beside your song at the same pitch they are "
             "up to %.0f dB louder in the bass, %.0f in the middle and %.0f in the treble.",
             over[0], over[1], over[2]);
}

inline account about_device(const result& it, const take& card) {
  account out;
  const auto& f = it.found;
  if (!f.rings && !it.right.rings)
    detail::tell_sides(out, it);
  // Never better than the worse channel, and that one is told first when the left is plain.
  const bool apart = it.right.names() != f.names();
  if (apart && f.plain && !it.right.names().empty()) {
    detail::tell_findings(out, it, card, 1);
    out.answers.push_back("The left channel alone is a plain filter, as far as this can see.");
  } else {
    detail::tell_findings(out, it, card, 0);
    if (apart && !it.right.plain)
      detail::tell_findings(out, it, card, 1);
  }
  const auto &ear = it.run.ears[0], &dry = card.ears[0];
  const auto& left = it.shape[0];
  auto& more = out.details;
  const auto top = std::ranges::max_element(left.gain) - left.gain.begin();
  more.push_back(say("Curve: %+.1f dB at %.0f Hz, against 1 kHz, which comes out %+.1f dB against "
                     "the cable%s.",
                     left.gain[std::size_t(top)], left.hz[std::size_t(top)], left.at_1k,
                     left.inverted ? ", upside down" : ""));
  more.push_back(say("Contour is nearest at bass %.2f, treble %.2f: %.2f dB apart as a rule, %+.1f "
                     "dB at %.0f Hz.",
                     it.like.bass, it.like.treble, it.like.typical, it.like.worst,
                     it.like.worst_hz));
  double turn = 0, turn_at = 0;
  for (std::size_t i = 0; i < left.hz.size(); ++i)
    if (left.hz[i] > 28 && left.hz[i] < 12000 && std::fabs(left.excess[i]) > std::fabs(turn))
      turn = left.excess[i], turn_at = left.hz[i];
  more.push_back(std::fabs(turn) < 8
                     ? say("Phase: what a filter with this curve has, within %.0f degrees.",
                           std::ceil(std::fabs(turn)))
                     : say("Phase: %+.0f degrees at %.0f Hz beyond what the curve explains. Some "
                           "pitches come later, and are not louder for it.",
                           turn, turn_at));
  more.push_back(
      say("Left and right have the same curve within %.1f dB.", std::fabs(it.apart.most)));
  if (apart)
    more.push_back("The two channels give different signs. What follows is of the left one.");
  if (!ear.many || !dry.many) {
    if (!ear.at[1].empty() && !dry.at[1].empty()) {
      double moved = 0, where = 0;
      for (double hz = 25; hz < 16000; hz *= 1.05)
        if (const double by =
                db(ear.at[1].at(hz) / ear.at[0].at(hz)) - db(dry.at[1].at(hz) / dry.at[0].at(hz));
            std::fabs(by) > std::fabs(moved))
          moved = by, where = hz;
      more.push_back(
          std::fabs(moved) < 0.1
              ? "12 dB louder, the curve is the same within 0.1 dB."
              : say("12 dB louder, the curve is another, by %+.1f dB at %.0f Hz.", moved, where));
    }
    return out;
  }
  const auto near_1k = [](const under_many& many, const response& own) {
    const auto near = std::ranges::min_element(
        many.crossings, {}, [](const auto& c) { return std::fabs(std::log(c.hz / 1000)); });
    return std::max(-120., db(std::abs(near->through) / own.at(near->hz)));
  };
  if (!f.mixes)
    more.push_back(say("From the right channel into the left come %.0f dB at 1 kHz, and at most "
                       "%.0f (with the cable alone at most %.0f).",
                       near_1k(*ear.many, ear.filter), std::max(-120., f.leak),
                       std::max(-120., f.card_leak)));
  const auto& bass = ear.stairs[0];
  more.push_back(
      say("Overtones of 70 Hz: %.3f %% at %.0f dB, %.3f %% at %.0f, %.3f %% at %.0f (the "
          "sound card alone: %.3f, %.3f, %.3f). At %.0f dB the second is at %.0f dB, the "
          "third at %.0f.",
          bass[0].distortion, bass[0].level, bass[4].distortion, bass[4].level, bass[7].distortion,
          bass[7].level, dry.stairs[0][0].distortion, dry.stairs[0][4].distortion,
          dry.stairs[0][7].distortion, bass[7].level, bass[7].harmonics[0], bass[7].harmonics[1]));
  if (it.run.treble_softer)
    more.push_back(say("Between 2 and 5 kHz, where an ear hears best, the test was no louder than "
                       "%.0f dB. What the unit does to louder treble cannot be told.",
                       it.run.treble_at_most));
  const auto of = [](double each) { return each < -150 ? std::string("none") : say("%.0f", each); };
  const auto& m = *ear.many;
  more.push_back(say("Under 72 tones at once, dB below them, bass, middle, treble: made of the "
                     "tones %s, %s, %s; noise %s, %s, %s.",
                     of(m.loud.made[0]).c_str(), of(m.loud.made[1]).c_str(),
                     of(m.loud.made[2]).c_str(), of(m.loud.noise[0]).c_str(),
                     of(m.loud.noise[1]).c_str(), of(m.loud.noise[2]).c_str()));
  more.push_back(say("Bass blows: the first is %+.2f dB and the sixth %+.2f dB against the curve.",
                     ear.burst_first, ear.burst_last));
  more.push_back(
      say("Noise in silence: %.0f dB below a full 1 kHz tone (the sound card alone: "
          "%.0f).%s",
          db(ear.filter.at(1000)) - ear.noise, db(dry.filter.at(1000)) - dry.noise,
          ear.hum > dry.hum + 6 && ear.hum > ear.noise - 10
              ? say(" It hums at %.0f Hz, %.0f dB. Is it charging, or on USB?", ear.hum_hz, ear.hum)
                    .c_str()
              : ""));
  return out;
}

// The curves of the left channel as a table for other programs.
inline std::string table_of(const result& of) {
  std::string out = "hz,db,phase_degrees,excess_degrees,contour_db\n";
  const auto& c = of.shape[0];
  for (std::size_t i = 0; i < c.hz.size(); ++i)
    out += say("%.3f,%.3f,%.2f,%.2f,%.3f\n", c.hz[i], c.gain[i], c.phase[i], c.excess[i],
               of.like.gain[i]);
  return out;
}

namespace detail {
// Which of two that both follow the level takes longer, at each pitch and in each direction where
// both moved far enough for a time.
inline void tell_slower(std::vector<std::string>& out, const result& a, const std::string& name_a,
                        const result& b, const std::string& name_b) {
  constexpr double never = 1e9;
  for (const bool bass : {true, false})
    for (const bool back : {false, true}) {
      double most = 0, slow = 0, quick = 0;
      bool a_slower = false;
      for (std::size_t j = 0; j < a.run.ears[0].jumps.size(); ++j) {
        const auto &x = a.run.ears[0].jumps[j], &y = b.run.ears[0].jumps[j];
        const double least = std::min(std::fabs(x.moved), std::fabs(y.moved));
        if ((x.hz < 100) != bass || least < 0.3 || x.moved * y.moved < 0 || least < most)
          continue;
        const auto ms = [&](const reaction& r) {
          return !back          ? std::max(r.down_ms, r.least_ms)
                 : came_back(r) ? std::max(r.back_ms, r.least_ms)
                                : never;
        };
        most = least, a_slower = ms(x) > ms(y);
        slow = std::max(ms(x), ms(y)), quick = std::min(ms(x), ms(y));
        if (slow - quick < x.least_ms / 2)
          slow = quick;
      }
      if (slow <= 1.4 * quick)
        continue;
      out.push_back(say("%s is slower than %s: %s %s takes %s, and with the other %.0f ms.",
                        (a_slower ? name_a : name_b).c_str(), (a_slower ? name_b : name_a).c_str(),
                        back ? "after a loud sound" : "when a sound gets loud",
                        bass ? "70 Hz" : "1 kHz",
                        slow == never ? "over 3 s" : say("%.0f ms", slow).c_str(), quick));
    }
}
} // namespace detail

// What `a` does that `b` does not, in the order of how much there is of it.
inline std::vector<std::string> between_two(const result& a, const std::string& name_a,
                                            const result& b, const std::string& name_b) {
  std::vector<std::string> out;
  double most = 0, where = 0;
  const auto &one = a.shape[0], &two = b.shape[0];
  for (std::size_t i = 0; i < one.hz.size(); ++i)
    if (const double by = one.gain[i] - two.gain[i];
        one.hz[i] < 18000 && std::fabs(by) > std::fabs(most))
      most = by, where = one.hz[i];
  out.push_back(std::fabs(most) < 0.5
                    ? say("Their curves are the same within %.1f dB.", std::fabs(most))
                    : say("Their curves are up to %.1f dB apart: at %.0f Hz %s is louder.",
                          std::fabs(most), where, (most > 0 ? name_a : name_b).c_str()));
  if (!a.run.whole || !b.run.whole || a.found.rings || b.found.rings)
    return out;
  const std::size_t about_curves = out.size();
  const auto only = [&](const result& x, const std::string& who, const result& y,
                        const std::string& other) {
    const auto &f = x.found, &g = y.found;
    const auto more = [&](bool has, bool others, double much, double others_much, double factor,
                          const std::string& text) {
      if (has && (!others || much > factor * others_much))
        out.push_back(who + " " + text + (others ? ", more than " : ", and not ") + other + ".");
    };
    const auto swing = [](const result& r) {
      double all = 0;
      for (const auto& band : r.run.ears[0].song->bands)
        all = std::max(all, band.high - band.low);
      return all;
    };
    more(f.follows, g.follows, swing(x), swing(y), 1.5,
         say("turns the sound up and down with its level, by %.1f dB in the song", swing(x)));
    more(f.wanders, g.wanders, f.wander, g.wander, 1.5,
         say("gets louder and softer by itself, by %.1f dB", f.wander));
    more(f.bends, g.bends, f.bent_percent, g.bent_percent, 2,
         say("bends %s sounds, with up to %.1f %% overtones", f.soft_end ? "soft" : "loud",
             f.bent_percent));
    more(f.overtones, g.overtones || g.bends, f.most_overtones, g.most_overtones, 2,
         say("adds overtones, up to %.2f %%", f.most_overtones));
    const double loudest = std::max(f.noise_loud, f.noise_soft);
    more(f.noise, g.noise, from_db(loudest), from_db(std::max(g.noise_loud, g.noise_soft)), 2,
         say("has noise that comes with the sound, %.0f dB below it", -loudest));
    more(f.mixes, g.mixes, from_db(f.leak), from_db(g.leak), 2,
         say("mixes the channels, at %.0f dB", f.leak));
    more(f.drifts, g.drifts, std::fabs(f.drift), std::fabs(g.drift), 2, "changes with time");
    const auto quiet = [](const result& r) {
      return r.run.ears[0].noise - db(r.run.ears[0].filter.at(1000));
    };
    if (quiet(x) > quiet(y) + 3)
      out.push_back(say("In silence %s has %.0f dB more noise than %s.", who.c_str(),
                        quiet(x) - quiet(y), other.c_str()));
  };
  only(a, name_a, b, name_b);
  only(b, name_b, a, name_a);
  if (a.found.follows && b.found.follows)
    detail::tell_slower(out, a, name_a, b, name_b);
  if (out.size() == about_curves)
    out.push_back("Beside the curves, this finds nothing that one does and the other does not.");
  return out;
}
} // namespace kit
