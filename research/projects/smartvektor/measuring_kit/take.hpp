// One recording of the test signal: is it usable, and if not, what must the person do? Then it is
// put on the signal's clock and read.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <string>
#include <thread>
#include <vector>
#include <vtr/wav/file.hpp>

#include "reading.hpp"

namespace kit {
#if defined(__GNUC__)
[[gnu::format(printf, 1, 2)]]
#endif
inline std::string say(const char* form, ...) {
  char room[800];
  std::va_list rest;
  va_start(rest, form);
  std::vsnprintf(room, sizeof room, form, rest);
  va_end(rest);
  return room;
}

enum class trouble {
  empty,
  silent,
  one_channel,
  too_loud, // the input is at its end
  too_soft,
  not_there, // the test signal
  gap,
  late,
  early,
  gated,     // perfect silence
  equalized, // the last three of the sound card alone
  follows,
  overloaded,
  unclean,
};
struct complaint {
  trouble what;
  std::string words;
};

struct take {                    // one recording
  std::vector<complaint> stop;   // why it must be made again
  std::vector<std::string> note; // what to know about it
  alignment clock;
  double file_rate = 0, seconds = 0, peak_db = -300;
  stereo even; // on the signal's clock
  std::array<ear, 2> ears;
  double left_leak = 0, right_leak = 0; // the silent channel against the other, dB
  double treble_at_most = 0;            // the loudest that was tried from 2 to 5 kHz, dB
  bool treble_softer = false;           // and that it is less than at other pitches
  std::array<double, 3> over_song{};    // the test's, as in its score
  bool whole = false;                   // all pieces are there
  bool wanders = false;                 // the clocks do not run evenly, and it is taken out
  [[nodiscard]] bool usable() const { return stop.empty(); }
};

namespace detail {
inline std::string minute(double seconds) {
  const int all = static_cast<int>(seconds);
  return say("%d:%02d", all / 60, all % 60);
}
// Both channels, side by side.
template <class Has>
std::array<ear, 2> listen_to_both(const score& what, const stereo& sent, const stereo& got,
                                  bool wanders, Has&& has) {
  std::array<ear, 2> out;
  std::thread right([&] { out[1] = listen(what, sent, got[1], 1, wanders, has); });
  out[0] = listen(what, sent, got[0], 0, wanders, has);
  right.join();
  return out;
}
} // namespace detail

// `sent` is the signal as it was played, `level_db` how much softer than the usual one.
inline take receive(const score& what, const stereo& sent, const vtr::wav::sound& file,
                    double level_db = 0) {
  take out;
  const auto stop = [&](trouble why, std::string words) {
    out.stop.push_back({why, std::move(words)});
  };
  out.treble_at_most = loud + what.by_db + what.treble_db + level_db;
  out.treble_softer = what.treble_db < 0;
  out.over_song = what.over_song;
  out.file_rate = file.rate;
  out.seconds = file.seconds();
  if (file.frames() == 0) {
    stop(trouble::empty, "Nothing was recorded.");
    return out;
  }
  stereo raw;
  const unsigned second = file.channels > 1 ? 1 : 0;
  double most = 0;
  for (std::size_t i = 0; i < file.frames(); ++i) {
    raw[0].push_back(file.samples[i * file.channels]);
    raw[1].push_back(file.samples[i * file.channels + second]);
  }
  for (const auto& side : raw)
    for (const double each : side)
      most = std::max(most, std::fabs(each));
  out.peak_db = db(most);
  if (most == 0) {
    stop(trouble::silent, "Nothing arrives at the input. Is the cable in the line input, the blue "
                          "one as a rule?");
    return out;
  }
  if (file.channels == 1)
    stop(trouble::one_channel, "The input has one channel, and two are needed. A line input has "
                               "two; a microphone input often has one.");
  if (most > 0.985)
    stop(trouble::too_loud, "It is too loud for the input, which cuts it off. Turn the input's "
                            "level down by a third (Sound settings, Input), and nothing else.");
  if (most < from_db(-40 + level_db + what.by_db))
    stop(trouble::too_soft, say("It is far too soft at the input (%.0f dB). Turn the input's level "
                                "up (Sound settings, Input), or look at the cables.",
                                out.peak_db));
  // The louder channel finds the marks.
  const auto& guide = power_in(raw[0]) >= power_in(raw[1]) ? raw[0] : raw[1];
  out.clock = align(guide, file.rate, what);
  const auto& clock = out.clock;
  if (clock.found.size() < 2) {
    if (out.stop.empty())
      stop(trouble::not_there, "Something is recorded, but not the test signal. Is it the right "
                               "input?");
    return out;
  }
  for (const auto& skip : clock.skips)
    stop(trouble::gap,
         say("%.1f ms of sound %s between %s and %s: the computer was busy. Close other programs.",
             std::fabs(skip.frames) / file.rate * 1000,
             skip.frames < 0 ? "are missing" : "came twice", detail::minute(skip.from).c_str(),
             detail::minute(skip.to).c_str()));
  const auto frames = file.frames();
  const auto has = [&](const piece& p) {
    return clock.covers(p.start - 0.1, p.start + p.seconds + (p.what == part::sweep ? tail : 0.5),
                        frames);
  };
  if (!has(what.pieces[0]) || !has(*what.first(part::sweep))) {
    if (!has(what.pieces[0]))
      stop(trouble::late,
           say("The recording began %.1f s after the signal.", -clock.offset / clock.pace));
    else
      stop(trouble::early, "The recording ended too early.");
    return out;
  }
  if (!out.stop.empty())
    return out;
  out.whole = std::ranges::all_of(what.pieces, has);
  if (std::fabs(clock.drift_ppm) > 300)
    out.note.push_back(say("The clocks of output and input are %.0f millionths apart, more than "
                           "two sound devices should be. It is taken out.",
                           clock.drift_ppm));
  const auto clocked = [&](bool through_marks) {
    stereo even;
    std::thread right(
        [&] { even[1] = on_the_signals_clock(raw[1], clock, what, what.frames(), through_marks); });
    even[0] = on_the_signals_clock(raw[0], clock, what, what.frames(), through_marks);
    right.join();
    return even;
  };
  out.even = clocked(false);
  bool swapped = false;
  if (has(what.pieces[0])) {
    const auto power = [&](std::size_t piece, std::size_t side) {
      return 10 * std::log10(power_in(detail::cut(out.even[side], what.pieces[piece].start,
                                                  mark_seconds)) +
                             1e-20);
    };
    const double left = power(0, 0), right = power(1, 1);
    out.left_leak = power(0, 1) - left;
    out.right_leak = power(1, 0) - right;
    if (out.left_leak > 6 && out.right_leak > 6) {
      out.note.push_back("Left and right are exchanged: in the cables, or in the unit itself. When "
                         "the cable alone had them right, and these are the same cables, it is the "
                         "unit. The program changes them back, in the song too.");
      swapped = true;
      out.left_leak = -out.left_leak, out.right_leak = -out.right_leak;
    } else if (out.left_leak > -6 && out.right_leak > -6) {
      out.note.push_back("Both channels have the same sound in them: a mono cable or input, or a "
                         "plug that is not all the way in. The curves are of the mix.");
    } else if (out.left_leak > -6 || out.right_leak > -6 || std::fabs(left - right) > 20) {
      // Its hiss would be read as if it was the unit's sound.
      stop(trouble::one_channel,
           say("The %s channel is missing, or almost. Is each plug all the way in? If it stays so "
               "with another cable, it is the unit. Then there is nothing to measure: type skip.",
               left < right ? "left" : "right"));
      return out;
    }
  }
  if (swapped)
    std::swap(out.even[0], out.even[1]);
  out.ears = detail::listen_to_both(what, sent, out.even, false, has);
  // The marks are off a straight line by more than they are uncertain. Either the clocks do not
  // run evenly, or a device moved them. A curve through them is right only when it leaves clearly
  // less over, also of what a moving gain leaves. A bass that moves may leave so much that this
  // does not show; but a clock that is off makes the treble seem to move, and no repair of the
  // time takes a movement away that is there.
  if (out.ears[0].song &&
      std::ranges::any_of(clock.off, [](double by) { return std::fabs(by) > 0.02; })) {
    auto even = clocked(true);
    if (swapped)
      std::swap(even[0], even[1]);
    auto ears = detail::listen_to_both(what, sent, even, true, has);
    const auto treble_moves = [](const ear& of) {
      return of.song->bands[2].high - of.song->bands[2].low;
    };
    const double better = out.ears[0].song->left_after_moving - ears[0].song->left_after_moving;
    if (better > 3 || (better > -0.5 && treble_moves(ears[0]) < treble_moves(out.ears[0]) - 0.2)) {
      out.even = std::move(even);
      out.ears = std::move(ears);
      out.wanders = true;
    }
  }
  const auto& ear = out.ears[0];
  if (ear.noise_heard) {
    if (ear.dead_silence)
      stop(trouble::gated, "The silence is perfect, and no sound card is that quiet: something "
                           "takes the noise out. Sound settings, Input, Audio enhancements: Off.");
    else if (!ear.at[1].empty() && ear.sweep_level - ear.noise < 50)
      out.note.push_back(say("The noise is only %.0f dB below the loud tones. Turn the input's "
                             "level up if there is room (the loudest was %.1f dB).",
                             ear.sweep_level - ear.noise, out.peak_db));
  }
  return out;
}
} // namespace kit
