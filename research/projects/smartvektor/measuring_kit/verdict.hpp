// From readings to sentences: is a recording usable, and what does the device do.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <string>
#include <vector>
#include <vtr/contour/model.hpp>
#include <vtr/filter_design/response.hpp>
#include <vtr/wav/file.hpp>

#include "reading.hpp"

namespace kit {
inline std::string say(const char* form, ...) {
  char room[600];
  std::va_list rest;
  va_start(rest, form);
  std::vsnprintf(room, sizeof room, form, rest);
  va_end(rest);
  return room;
}

struct take {                          // one recording
  std::vector<std::string> stop, note; // why it must be made again; what to know about it
  alignment clock;
  double file_rate = 0, seconds = 0, peak_db = -300;
  std::array<ear, 2> ears;
  double left_leak = 0, right_leak = 0; // the silent channel against the other, dB
  bool whole = false;                   // all pieces are there
};

inline take receive(const score& what, const signal& sent, const vtr::wav::sound& file) {
  take out;
  out.file_rate = file.rate;
  out.seconds = file.seconds();
  if (file.frames() == 0) {
    out.stop.push_back("The file has no sound in it.");
    return out;
  }
  std::array<signal, 2> raw;
  const unsigned second = file.channels > 1 ? 1 : 0;
  double most = 0;
  for (std::size_t i = 0; i < file.frames(); ++i) {
    raw[0].push_back(file.samples[i * file.channels]);
    raw[1].push_back(file.samples[i * file.channels + second]);
  }
  for (const auto& side : raw) {
    for (const double each : side)
      most = std::max(most, std::fabs(each));
  }
  out.peak_db = db(most);
  if (most == 0) {
    out.stop.push_back("The recording is silent. Is the cable in the line input, and is that the "
                       "input that is recorded?");
    return out;
  }
  if (file.channels == 1)
    out.stop.push_back("The recording has one channel. Set the input to 2 channels (Sound "
                       "settings, the input's Format), and record again.");
  if (most > 0.985)
    out.stop.push_back(say("The recording is cut off at the top: too loud (%.1f dB). Turn the "
                           "input's level down by about 6 dB (half) and record again.",
                           out.peak_db));
  if (most < from_db(-40))
    out.stop.push_back(
        say("The recording is far too quiet (%.0f dB at its loudest, and it should be "
            "-20 to -3). Turn the input's level up, or look at the cables.",
            out.peak_db));
  // The louder channel finds the marks.
  const auto& guide = power_in(raw[0]) >= power_in(raw[1]) ? raw[0] : raw[1];
  out.clock = align(guide, file.rate, what);
  const auto& clock = out.clock;
  if (clock.found.size() < 2) {
    if (out.stop.empty())
      out.stop.push_back("The test signal is not in this recording. Was it the right file, and the "
                         "right input?");
    return out;
  }
  for (const auto& skip : clock.skips)
    out.stop.push_back(say("%.1f ms of sound %s between %d:%02d and %d:%02d of the signal: the "
                           "computer was busy. Close other programs and record again.",
                           std::fabs(skip.frames) / file.rate * 1000,
                           skip.frames < 0 ? "are missing" : "came twice",
                           static_cast<int>(skip.from) / 60, static_cast<int>(skip.from) % 60,
                           static_cast<int>(skip.to) / 60, static_cast<int>(skip.to) % 60));
  const auto frames = file.frames();
  const auto has = [&](const piece& p) {
    return clock.covers(p.start - 0.1, p.start + p.seconds + (p.what == part::sweep ? tail : 0.5),
                        frames);
  };
  if (!has(what.pieces[3])) {
    out.stop.push_back(
        clock.offset < 0 ? say("The recording began %.1f s after the signal. Start the recording "
                               "first, then the playback.",
                               -clock.offset / clock.pace)
                         : "The recording ends too early. Let it run until the signal has ended.");
    return out;
  }
  if (!out.stop.empty())
    return out;
  out.whole = has(what.pieces.back());
  if (clock.offset < 0)
    out.note.push_back(say("The recording began %.1f s after the signal. What it needs is there.",
                           -clock.offset / clock.pace));
  if (std::fabs(clock.drift_ppm) > 300)
    out.note.push_back(say("The two clocks are %.0f millionths apart, more than two sound devices "
                           "should be. It is taken out.",
                           clock.drift_ppm));
  std::array<signal, 2> even;
  for (std::size_t side = 0; side < 2; ++side)
    even[side] =
        on_the_signals_clock(raw[side], clock, what, static_cast<std::size_t>(what.seconds * rate));
  if (has(what.pieces[0])) {
    const auto power = [&](std::size_t piece, std::size_t side) {
      return 10 *
             std::log10(power_in(detail::cut(even[side], what.pieces[piece].start, mark_seconds)) +
                        1e-20);
    };
    out.left_leak = power(0, 1) - power(0, 0);
    out.right_leak = power(1, 0) - power(1, 1);
    if (out.left_leak > 6 && out.right_leak > 6) {
      out.note.push_back("Left and right are swapped somewhere in the cables. The program swaps "
                         "them back.");
      std::swap(even[0], even[1]);
      std::swap(out.left_leak, out.right_leak);
      out.left_leak = -out.left_leak, out.right_leak = -out.right_leak;
    } else if (out.left_leak > -6 && out.right_leak > -6) {
      out.note.push_back("Both channels have the same sound in them: a mono cable or input, or a "
                         "plug that is not all the way in. The curves are of the mix.");
    } else if (out.left_leak > -6 || out.right_leak > -6) {
      out.note.push_back("One channel is missing or very soft. Look at the plugs.");
    }
  }
  // More than the marks are uncertain by: the two clocks do not run evenly.
  const bool wanders =
      std::ranges::any_of(clock.off, [](double by) { return std::fabs(by) > 0.02; });
  for (std::size_t side = 0; side < 2; ++side)
    out.ears[side] = listen(what, sent, even[side], side == 1, wanders, has);
  const auto& ear = out.ears[0];
  if (ear.noise_heard) {
    if (ear.dead_silence)
      out.stop.push_back(
          "The silence is perfect: no sound card is that quiet. A noise filter is on "
          "in Windows (Sound settings, the input, Audio enhancements: Off), or the "
          "recording is of the computer's own output.");
    else if (ear.at[1] && ear.sweep_level - ear.noise < 50)
      out.note.push_back(
          say("The noise is only %.0f dB below the loud tones. Turn the input's level "
              "up if there is room (the loudest was %.1f dB).",
              ear.sweep_level - ear.noise, out.peak_db));
  }
  return out;
}

// The device alone: a run against the run without it.
struct curve {
  std::vector<double> hz, gain, phase; // dB against 1 kHz; degrees, the delay taken out
  std::vector<double> excess;          // degrees beyond what the magnitude implies
  double at_1k = 0;                    // dB, louder or softer than the cable
  bool inverted = false;
};
inline std::vector<double> grid() {
  std::vector<double> out;
  for (int i = -132; i <= 104; ++i) // 24 to the octave around 1 kHz: 22 Hz to 20 kHz
    out.push_back(1000 * std::exp2(i / 24.));
  return out;
}
inline curve compare(const spectrum& run, const spectrum& card) {
  curve out;
  // The phase that a filter of this magnitude has if it delays nothing needlessly, from the
  // logarithm of the magnitude over all pitches; below 6.5 Hz and above 20 kHz it is continued.
  const std::size_t half = size / 2;
  const double cell = rate / static_cast<double>(size);
  const auto ratio = [&](double hz) { return value_at(run, hz) / value_at(card, hz); };
  signal logs(half + 1);
  constexpr double lowest = 6.5;
  const double low = std::log(ratio(lowest)),
               slope = (std::log(ratio(9)) - low) / std::log(9 / lowest),
               high = std::log(ratio(19500));
  for (std::size_t i = 0; i <= half; ++i) {
    const double hz = static_cast<double>(i) * cell;
    logs[i] = hz < lowest  ? low + slope * std::log(std::max(hz, cell) / lowest)
              : hz > 19500 ? high
                           : std::log(ratio(hz));
  }
  spectrum folded(size);
  for (std::size_t i = 0; i < size; ++i)
    folded[i] = logs[i <= half ? i : size - i];
  transform(folded, true);
  for (std::size_t i = 1; i < half; ++i)
    folded[i] *= 2, folded[size - i] = 0;
  transform(folded);
  // What is left is a delay, which two separate recordings leave open, and perhaps a half turn.
  spectrum left(half);
  for (std::size_t i = 1; i < half; ++i) {
    const complex h = run[i] / card[i];
    left[i] = h / std::abs(h) * std::polar(1., -folded[i].imag());
  }
  const auto agrees = [&](double seconds) {
    complex sum = 0;
    for (double hz = 1000; hz < 10000; hz *= 1.01) {
      const auto i = static_cast<std::size_t>(std::lround(hz / cell));
      sum += left[i] * std::polar(1., 2 * pi * static_cast<double>(i) * cell * seconds);
    }
    return sum;
  };
  double delay = 0, best = 0;
  for (double t = -3e-3; t <= 3e-3; t += 1e-5)
    if (const double now = std::abs(agrees(t)); now > best)
      best = now, delay = t;
  for (double step = 5e-6; step > 1e-10; step /= 2)
    for (const double t : {delay - step, delay + step})
      if (const double now = std::abs(agrees(t)); now > best)
        best = now, delay = t;
  out.inverted = agrees(delay).real() < 0;
  const double middle = ratio(1000);
  out.at_1k = db(middle);
  for (const double hz : grid()) {
    const auto i = static_cast<std::size_t>(std::lround(hz / cell));
    complex turned = 0;
    const auto wide = static_cast<std::size_t>(hz * 0.01 / cell);
    for (std::size_t k = i - wide; k <= i + wide; ++k)
      turned += left[k] * std::polar(1., 2 * pi * static_cast<double>(k) * cell * delay);
    const double more = std::arg(out.inverted ? -turned : turned) * 180 / pi;
    out.hz.push_back(hz);
    out.gain.push_back(db(ratio(hz) / middle));
    out.excess.push_back(more);
    out.phase.push_back(
        std::remainder(folded[i].imag() * 180 / pi + more + (out.inverted ? 180 : 0), 360));
  }
  return out;
}

// Contour at the knobs whose curve is nearest, 20 Hz to 18 kHz, both against 1 kHz.
struct nearest {
  double bass = 0, treble = 0, typical = 1e9, worst = 0, worst_hz = 0;
  std::vector<double> gain;
};
inline nearest contour_like(const curve& what) {
  nearest best;
  const auto look = [&](double bass, double treble) {
    const auto filters = vtr::contour::prepare(192000, {bass, treble});
    if (!filters)
      return;
    const auto at = [&](double hz) {
      return vtr::filter_design::response_db(*filters, 192000, hz);
    };
    nearest now{.bass = bass, .treble = treble, .typical = 0, .gain = {}};
    const double middle = at(1000);
    for (std::size_t i = 0; i < what.hz.size(); ++i) {
      now.gain.push_back(at(what.hz[i]) - middle);
      const double off = what.gain[i] - now.gain.back();
      if (what.hz[i] > 18000)
        continue;
      now.typical += off * off;
      if (std::fabs(off) > std::fabs(now.worst))
        now.worst = off, now.worst_hz = what.hz[i];
    }
    now.typical = std::sqrt(now.typical / static_cast<double>(what.hz.size()));
    if (now.typical < best.typical)
      best = now;
  };
  for (int b = 0; b <= 20; ++b)
    for (int t = 0; t <= 20; ++t)
      look(b / 20., t / 20.);
  for (double step = 0.025; step > 0.001; step /= 2)
    for (int turn = 0; turn < 3; ++turn)
      for (const auto& [b, t] : {std::pair{step, 0.}, {-step, 0.}, {0., step}, {0., -step}})
        look(std::clamp(best.bass + b, 0., 1.), std::clamp(best.treble + t, 0., 1.));
  return best;
}

// The largest change of a steady tone's gain between -36 and -6 dB, and where it begins.
struct bend {
  double most = 0, hz = 0, from = 0, distortion = 0;
  double clean = 0; // the largest change among the levels that are not distorted by 1 % yet
};
inline bend bend_of(const ear& run, const ear& card) {
  bend out;
  for (std::size_t t = 0; t < std::min(run.stairs.size(), card.stairs.size()); ++t) {
    const auto gain = [&](std::size_t i) { return run.stairs[t][i].gain - card.stairs[t][i].gain; };
    double least = 1e9, top = -1e9, from = 0;
    for (std::size_t i = 2; i < stairs; ++i) {
      least = std::min(least, gain(i)), top = std::max(top, gain(i));
      if (run.stairs[t][i].distortion < 1)
        out.clean = std::max(out.clean, top - least);
      if (from == 0 && std::fabs(gain(i) - gain(2)) > 0.1)
        from = run.stairs[t][i].level;
      if (run.stairs[t][i].distortion > out.distortion)
        out.distortion = run.stairs[t][i].distortion;
    }
    if (top - least > std::fabs(out.most))
      out.most = gain(stairs - 1) < gain(2) ? least - top : top - least, out.hz = tones[t],
      out.from = from;
  }
  return out;
}

// The sentences about the sound card itself, from the run without a device.
inline std::vector<std::string> about_card(const take& run) {
  std::vector<std::string> out;
  const auto& ear = run.ears[0];
  double low = 1e9, high = -1e9, at_low = 0, at_high = 0;
  for (double hz = 30; hz < 16000; hz *= 1.03) {
    const double g = db(value_at(ear.filter, hz) / value_at(ear.filter, 1000));
    if (g < low)
      low = g, at_low = hz;
    if (g > high)
      high = g, at_high = hz;
  }
  if (high > 1 || low < -3)
    out.push_back(
        say("Without a device the curve should be flat, and it goes from %.1f dB (%.0f Hz) "
            "to %+.1f dB (%.0f Hz). An equalizer or an enhancement is on: Sound settings, "
            "the output AND the input, Audio enhancements: Off. Then record this again.",
            low, at_low, high, at_high));
  const auto level = bend_of(ear, [&] {
    kit::ear flat = ear;
    for (auto& tone : flat.stairs)
      for (auto& one : tone)
        one.gain = 0;
    return flat;
  }());
  if (std::fabs(level.most) > 0.3)
    out.push_back(
        say("Without a device something already turns the sound up or down with its level "
            "(%.1f dB at %.0f Hz, from %.0f dB on)%s",
            level.most, level.hz, level.from,
            level.distortion > 0.5
                ? ", and distorts it: the input or output is overloaded. Turn the "
                  "playback down by 6 dB and record this again."
                : ". That is an enhancement of Windows: Sound settings, the output AND the "
                  "input, Audio enhancements: Off. Then record this again."));
  else if (ear.music && ear.left_over > -45)
    out.push_back(say("Without a device the music already differs by %.0f dB from what was played. "
                      "Something works on the sound; turn the enhancements off and record this "
                      "again.",
                      ear.left_over));
  return out;
}

inline std::vector<std::string> about_device(const take& run, const take& card, const curve& shape,
                                             const nearest& like) {
  std::vector<std::string> out;
  const auto& ear = run.ears[0];
  const auto& dry = card.ears[0];
  double most = -1e9, at = 0;
  for (std::size_t i = 0; i < shape.hz.size(); ++i)
    if (shape.gain[i] > most)
      most = shape.gain[i], at = shape.hz[i];
  out.push_back(
      say("Curve: %+.1f dB at %.0f Hz, against 1 kHz, which comes out %+.1f dB against the "
          "cable%s.",
          most, at, shape.at_1k, shape.inverted ? ", upside down" : ""));
  out.push_back(
      say("Contour is nearest at bass %.2f, treble %.2f: %.2f dB apart as a rule, %+.1f dB "
          "at %.0f Hz.",
          like.bass, like.treble, like.typical, like.worst, like.worst_hz));
  double turn = 0, turn_at = 0;
  for (std::size_t i = 0; i < shape.hz.size(); ++i)
    if (shape.hz[i] > 28 && shape.hz[i] < 12000 && std::fabs(shape.excess[i]) > std::fabs(turn))
      turn = shape.excess[i], turn_at = shape.hz[i];
  if (std::fabs(turn) < 8)
    out.push_back(
        say("Phase: what a filter with this curve has, within %.0f degrees.", std::fabs(turn)));
  else
    out.push_back(
        say("Phase: %+.0f degrees at %.0f Hz beyond what the curve explains. It shifts some "
            "pitches in time without making them louder.",
            turn, turn_at));
  if (!run.whole || !card.whole) {
    if (ear.at[1] && dry.at[1]) {
      double moved = 0, where = 0;
      for (double hz = 25; hz < 16000; hz *= 1.05) {
        const double by = db(value_at(*ear.at[1], hz) / value_at(ear.filter, hz)) -
                          db(value_at(*dry.at[1], hz) / value_at(dry.filter, hz));
        if (std::fabs(by) > std::fabs(moved))
          moved = by, where = hz;
      }
      out.push_back(
          std::fabs(moved) < 0.1
              ? "Level: 12 dB louder, the curve is the same within 0.1 dB."
              : say("Level: 12 dB louder, the curve is %+.1f dB at %.0f Hz.", moved, where));
    }
    out.push_back("This was the short form. Tones, bursts and music need the whole signal.");
    return out;
  }
  const auto level = bend_of(ear, dry);
  double swing = 0, dry_swing = 0;
  std::size_t which = 0;
  for (std::size_t b = 0; b < 3; ++b) {
    const double now = ear.bands[b].high - ear.bands[b].low;
    if (now > swing)
      swing = now, which = b, dry_swing = dry.bands[b].high - dry.bands[b].low;
  }
  double passing = 0;
  for (std::size_t i = 0; i < ear.jumps.size(); ++i)
    if (std::fabs(ear.jumps[i].passing) > std::fabs(passing) + std::fabs(dry.jumps[i].passing))
      passing = ear.jumps[i].passing;
  const bool moves =
      std::fabs(level.most) > 0.1 || swing > dry_swing + 0.1 || std::fabs(passing) > 0.3;
  const bool cuts = level.distortion > 5 && level.most < -0.1;
  double adds = 0, adds_at = 0; // of a loud tone, more than the card does
  for (std::size_t t = 0; t < ear.stairs.size(); ++t)
    for (const std::size_t i : {std::size_t(6), std::size_t(7)}) {
      // A card distorts a louder tone more, and the device made it louder: the second harmonic
      // grows as the tone does.
      const double louder = std::max(1., from_db(ear.stairs[t][i].heard - dry.stairs[t][i].heard));
      if (const double by =
              ear.stairs[t][i].distortion - 1.5 * louder * dry.stairs[t][i].distortion;
          by > adds)
        adds = by, adds_at = tones[t];
    }
  const bool more = adds > 0.02 && !cuts;
  if (!moves && !more && ear.left_over < -40)
    out.push_back(
        say("IT IS A PLAIN FILTER, as far as this can see: the curve alone gives its music "
            "to %.0f dB (the sound card alone: %.0f), no gain moved by more than 0.1 dB, and "
            "it adds no overtones above 0.02 %%.",
            ear.left_over, dry.left_over));
  if (cuts)
    out.push_back(
        say("SOMETHING IS OVERLOADED: from %.0f dB on, %.0f Hz comes out up to %.1f dB lower than "
            "its curve, with %.1f %% distortion. Turn the INPUT's level down by 6 dB and "
            "record again. If this says the same, it is the device: turn the playback down. "
            "At the levels below, no tone's gain changes by more than %.1f dB.",
            level.from, level.hz, -level.most, level.distortion, level.clean));
  if (more)
    out.push_back(say("IT ADDS OVERTONES: %.2f %% to a loud %.0f Hz.", adds, adds_at));
  if (moves && !cuts)
    out.push_back(say(
        "IT FOLLOWS THE LEVEL: %s In the music the bass moves by %.1f dB, the middle by "
        "%.1f and the treble by %.1f; the %s goes %+.2f dB for each dB that the music gets "
        "louder.",
        std::fabs(level.most) > 0.1
            ? say("a steady %.0f Hz changes by %+.1f dB between soft and loud, from %.0f dB on.",
                  level.hz, level.most, level.from)
                  .c_str()
            : "no steady tone changes with its level, but other sounds do.",
        ear.bands[0].high - ear.bands[0].low, ear.bands[1].high - ear.bands[1].low,
        ear.bands[2].high - ear.bands[2].low, ear.bands[which].name, ear.bands[which].slope));
  if (!moves && !cuts && ear.left_over >= -40)
    out.push_back(
        say("IT DOES SOMETHING ELSE to the music that this cannot name: the curve alone gives "
            "it only to %.0f dB (the sound card alone: %.0f).",
            ear.left_over, dry.left_over));
  if (moves && !cuts)
    out.push_back(
        say("The curve alone gives its music to %.0f dB, and with a gain that moves in three "
            "bands to %.0f dB (the sound card alone: %.0f).",
            ear.left_over, ear.left_after_gain, dry.left_over));
  constexpr std::array loud_ones{"70 Hz", "1 kHz beside it", "1 kHz", "70 Hz beside it"};
  for (std::size_t i = 0; i < ear.jumps.size(); ++i) {
    if (const double by = ear.jumps[i].passing; !cuts && std::fabs(by) > 0.3)
      out.push_back(
          say("24 dB louder at once, %s goes %+.1f dB beyond where it settles, for a moment.",
              loud_ones[i], by));
    if (const auto& j = ear.jumps[i];
        !cuts && std::fabs(j.moved) > 0.1 && std::fabs(j.moved - dry.jumps[i].moved) > 0.1) {
      const double least =
          i % 3 == 0 ? 33 : 5; // half the window that a tone of 60 or 1000 Hz needs
      const auto time = [&](double ms) {
        return ms < least ? say("in less than %.0f ms", least) : say("most of it in %.0f ms", ms);
      };
      out.push_back(say("24 dB louder at once, %s goes %+.1f dB, %s, and comes back %+.1f dB, %s.",
                        loud_ones[i], j.moved, time(j.down_ms).c_str(), j.returned,
                        time(j.back_ms).c_str()));
    }
  }
  const auto& s60 = ear.stairs[0];
  out.push_back(
      say("Distortion of 70 Hz: %.3f %% at -24 dB, %.3f %% at -6 dB (sound card: %.3f, %.3f). "
          "At -6 dB the second harmonic is at %.0f dB, the third at %.0f.",
          s60[4].distortion, s60[7].distortion, dry.stairs[0][4].distortion,
          dry.stairs[0][7].distortion, s60[7].harmonics[0], s60[7].harmonics[1]));
  out.push_back(
      say("Two tones at once: %.3f %% and %.3f %% that neither has (sound card: %.3f, %.3f).",
          ear.two_far, ear.two_near, dry.two_far, dry.two_near));
  out.push_back(say("Bass blows: the first is %+.2f dB and the sixth %+.2f dB against the curve.",
                    ear.burst_first, ear.burst_last));
  if (ear.noise_heard && dry.noise_heard)
    out.push_back(say(
        "Noise: %.0f dB below a full 1 kHz tone (sound card: %.0f).%s",
        db(value_at(ear.filter, 1000)) - ear.noise, db(value_at(dry.filter, 1000)) - dry.noise,
        ear.hum > dry.hum + 6 && ear.hum > ear.noise - 10
            ? say(" It hums at %.0f Hz, %.0f dB. Is it charging, or on USB?", ear.hum_hz, ear.hum)
                  .c_str()
            : ""));
  return out;
}
} // namespace kit
