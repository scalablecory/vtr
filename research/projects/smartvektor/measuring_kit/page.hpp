// The evening's result as one page that any browser opens from the disk: first the song in all its
// forms, to be listened to, then what each device does in words, and the pictures.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "player.hpp"
#include "versions.hpp"
#include "words.hpp"

namespace kit {
struct unit { // one device at one setting, as the person calls it
  std::string name;
  std::string how; // the setting in words, or empty
  result of;
  std::shared_ptr<const take> card;            // the cable alone, with the same two devices
  std::optional<result> softer = std::nullopt; // a short take after it, 18 dB softer
};
// How the curve of the softer take differs, in words.
inline std::string about_softer(const unit& of) {
  double most = 0, where = 0;
  const auto &a = of.softer->shape[0], &b = of.of.shape[0];
  for (std::size_t i = 0; i < a.hz.size(); ++i)
    if (const double by = a.gain[i] - b.gain[i]; a.hz[i] < 16000 && std::fabs(by) > std::fabs(most))
      most = by, where = a.hz[i];
  return std::fabs(most) < 0.2
             ? "18 dB softer, its curve is the same within 0.2 dB."
             : say("18 dB softer it has another curve, by %+.1f dB at %.0f Hz.", most, where);
}

inline std::string escaped(std::string_view text) {
  std::string out;
  for (const char c : text)
    switch (c) {
    case '&':
      out += "&amp;";
      break;
    case '<':
      out += "&lt;";
      break;
    case '>':
      out += "&gt;";
      break;
    case '"':
      out += "&quot;";
      break;
    case '\'':
      out += "&#39;";
      break;
    default:
      out += c;
    }
  return out;
}

struct line {
  std::vector<double> x, y;
  std::string name;
  const char* color;
  bool dashed = false;
};
inline constexpr std::array colors{"#0b6bcb", "#c2500a", "#2b7a3d",
                                   "#8a3fa0", "#a01a3c", "#5a5a5a"};
inline constexpr const char* gray = "#777";

// One chart; `x` is a pitch on a logarithmic scale, or plain.
inline std::string chart(const std::string& title, const std::vector<line>& lines, double x0,
                         double x1, const std::vector<double>& ticks, bool pitches,
                         const char* what, double least_span) {
  constexpr double wide = 760, high = 260, left = 46, bottom = 24, top = 14;
  double y0 = 1e9, y1 = -1e9;
  for (const auto& l : lines)
    for (std::size_t i = 0; i < l.y.size(); ++i)
      if (std::isfinite(l.y[i]) && l.x[i] >= x0 && l.x[i] <= x1)
        y0 = std::min(y0, l.y[i]), y1 = std::max(y1, l.y[i]);
  if (y1 < y0)
    y0 = -1, y1 = 1;
  if (y1 - y0 < least_span)
    y0 = (y0 + y1 - least_span) / 2, y1 = y0 + least_span;
  double step = 0.1;
  for (const double each : {0.1, 0.2, 0.5, 1., 2., 5., 10., 20., 45., 90.})
    if (step = each; (y1 - y0) / each <= 7)
      break;
  y0 = std::floor(y0 / step) * step, y1 = std::ceil(y1 / step) * step;
  const auto px = [&](double x) {
    const double part = pitches ? std::log(x / x0) / std::log(x1 / x0) : (x - x0) / (x1 - x0);
    return left + part * (wide - left - 8);
  };
  const auto py = [&](double y) { return top + (y1 - y) / (y1 - y0) * (high - top - bottom); };
  std::string out = "<h3>" + escaped(title) + "</h3><p class=names>";
  for (const auto& l : lines)
    out += "<span><i style='border-top:2px " + std::string(l.dashed ? "dashed " : "solid ") +
           l.color + "'></i>" + escaped(l.name) + "</span> ";
  out += say("<span>(%s)</span></p><svg viewBox='0 0 %g %g' role='img' aria-label='", what, wide,
             high) +
         escaped(title) + "'>";
  for (double y = y0; y <= y1 + step / 2; y += step)
    out += say("<path class='g' d='M%g %.1fH%g'/><text x='%g' y='%.1f' text-anchor='end'>%g</text>",
               left, py(y), wide - 8, left - 6, py(y) + 4, std::round(y * 10) / 10 + 0.);
  for (const double x : ticks)
    out += pitches && x >= 1000
               ? say("<text x='%.1f' y='%g' text-anchor='middle'>%gk</text>", px(x), high - 6,
                     x / 1000)
               : say("<text x='%.1f' y='%g' text-anchor='middle'>%g</text>", px(x), high - 6, x);
  for (const auto& l : lines) {
    std::string path;
    bool down = false;
    for (std::size_t i = 0; i < l.x.size(); ++i) {
      if (!std::isfinite(l.y[i]) || l.x[i] < x0 || l.x[i] > x1) {
        down = false;
        continue;
      }
      path += say("%c%.1f %.1f", down ? 'L' : 'M', px(l.x[i]), py(l.y[i]));
      down = true;
    }
    out += "<path class='l" + std::string(l.dashed ? " d" : "") + "' stroke='" + l.color + "' d='" +
           path + "'/>";
  }
  return out + "</svg>";
}

namespace detail {
inline const std::vector<double> pitches{20, 50, 100, 200, 500, 1000, 2000, 5000, 10000, 20000};

inline std::string pictures_of(const result& of, const take& card) {
  std::string out;
  const auto& ear = of.run.ears[0];
  const auto& dry = card.ears[0];
  const auto& shape = of.shape[0];
  std::vector<line> levels;
  const std::array names{say("middle (%.0f dB)", ear.sweeps[0]), say("loud (%.0f)", ear.sweeps[1]),
                         say("soft (%.0f)", ear.sweeps[2])};
  for (std::size_t s = 0; s < 3; ++s)
    if (!ear.at[s].empty() && !dry.at[s].empty()) {
      line one{shape.hz, {}, names[s], colors[s]};
      for (const double hz : shape.hz)
        one.y.push_back(db(ear.at[s].at(hz) / dry.at[s].at(hz)) - shape.at_1k);
      levels.push_back(std::move(one));
    }
  out += chart("The curve at three levels", levels, 20, 20000, pitches, true, "dB", 3);
  out += chart("Phase",
               {{shape.hz, shape.phase, "device", colors[0]},
                {shape.hz, shape.excess, "beyond what the curve explains", gray, true}},
               20, 20000, pitches, true, "degrees", 20);
  if (!of.run.whole || !card.whole)
    return out;
  std::vector<line> steady, bent;
  constexpr std::array tone_names{"70 Hz", "35 Hz", "1 kHz"};
  for (std::size_t t = 0; t < 3; ++t) {
    line one{{}, {}, tone_names[t], colors[t]}, two = one;
    for (const auto& each : steps_of(ear, dry, t)) {
      one.x.push_back(each.level), one.y.push_back(each.gain);
      two.x.push_back(each.level), two.y.push_back(each.overtones);
    }
    steady.push_back(std::move(one)), bent.push_back(std::move(two));
  }
  std::vector<double> steps;
  for (const auto& each : ear.stairs[0])
    steps.push_back(std::round(each.level));
  const double low = ear.stairs[0].front().level, high = ear.stairs[0].back().level;
  out += chart("A steady tone against the curve, by its level: flat for a plain filter", steady,
               low, high, steps, false, "dB", 1);
  out += chart("Overtones of a steady tone, by its level", bent, low, high, steps, false, "%", 0.5);
  if (ear.song) {
    std::vector<line> bands;
    double length = 1;
    for (std::size_t b = 0; b < 3; ++b) {
      line one{{}, ear.song->bands[b].gains, ear.song->bands[b].name, colors[b]};
      for (std::size_t i = 0; i < one.y.size(); ++i)
        one.x.push_back((static_cast<double>(i) + 1) * breath / 2);
      if (!one.x.empty())
        length = one.x.back();
      bands.push_back(std::move(one));
    }
    std::vector<double> seconds;
    for (double t = 0; t <= length; t += 10)
      seconds.push_back(t);
    out += chart("The song against the curve, over time: flat for a plain filter", bands, 0, length,
                 seconds, false, "dB; seconds", 1);
  }
  std::vector<line> overtones;
  for (std::size_t k = 0; k < 2; ++k) {
    line one{{}, {}, k == 0 ? "second" : "third", colors[k]};
    for (const auto& each : ear.over[1][k])
      one.x.push_back(each.hz), one.y.push_back(each.percent);
    overtones.push_back(std::move(one));
  }
  return out + chart(say("Overtones of each pitch when it is loud (%.0f dB), sound card included",
                         ear.sweeps[1]),
                     overtones, 20, 10000, {20, 50, 100, 200, 500, 1000, 2000, 5000, 10000}, true,
                     "%", 0.5);
}
} // namespace detail

// The song plain, through each unit that has played it, and through Contour as near as it comes to
// each. `sent` is the signal that the units got.
inline std::vector<version> versions_of(const std::vector<unit>& units, const score& what,
                                        const stereo& sent) {
  std::vector<version> out;
  const piece* song = what.first(part::song);
  if (!song)
    return out;
  version plain{.name = "Plain", .sound = {}};
  for (std::size_t side = 0; side < 2; ++side) {
    const auto part = detail::cut(sent[side], song->start, song->seconds);
    plain.sound[side].assign(part.begin(), part.end());
  }
  std::vector<version> contours;
  for (const auto& each : units) {
    if (!each.of.run.whole || !each.of.run.ears[0].song || !each.of.run.ears[1].song)
      continue;
    auto its = as_heard(each.name, each.of, *each.card, what);
    if (!match_at_1k(its, plain.sound))
      continue; // and the page says so
    out.push_back(std::move(its));
    auto near = through_contour(plain.sound, each.of.like.bass, each.of.like.treble);
    match_at_1k(near, plain.sound);
    if (std::ranges::none_of(contours, [&](const version& v) { return v.name == near.name; }))
      contours.push_back(std::move(near));
  }
  if (out.empty())
    return out;
  std::ranges::move(contours, std::back_inserter(out));
  out.push_back(std::move(plain));
  make_room(out);
  return out;
}

// What follows for the ear from being equally loud at 1 kHz alone; empty when nothing does.
inline std::string about_the_louder(const std::vector<version>& versions) {
  const auto [softest, loudest] = std::ranges::minmax_element(versions, {}, &version::loud);
  const double more = loudest->loud - softest->loud;
  if (more < 0.5)
    return "";
  return say("A form with more bass is louder as a whole, up to %.1f dB here. The louder one often "
             "seems better, so listen for the character. The loudest is ",
             more) +
         loudest->name + ": set the volume with that one.";
}
// What was done to each form so that all are equally loud at 1 kHz.
inline std::string about_loudness(const std::vector<version>& versions) {
  const version& first = versions.front();
  std::string out = "Equally loud at 1 kHz, and none too loud for the computer, means:";
  if (first.to - first.from > 300)
    out = say("Your song has too little near 1 kHz, so the forms are equally loud from %.0f to "
              "%.0f Hz instead. That means:",
              first.from, first.to);
  for (const auto& each : versions) {
    out += (&each == versions.data() ? " " : "; ") + each.name + ": ";
    out += std::fabs(each.matched) < 0.05 ? "as loud as it was" : say("%+.1f dB", each.matched);
    if (each.wanders > 0.2)
      out += say(" (its 1 kHz moves by %.1f dB during the song, so only the mean is equal)",
                 each.wanders);
  }
  return out + ".";
}

// On the page, and where the program sends somebody to it.
inline constexpr const char* before_the_page =
    "Plug your headphones into the computer, but do not put them on yet. Now turn Windows' volume "
    "down to about a tenth: it has one for each output. Put them on, press Play, and turn up the "
    "slider on the page first; Windows' volume only if that is not enough.";

// `versions` may be empty; then there is nothing to listen to.
inline std::string page_of(const std::vector<unit>& units, const std::vector<version>& versions) {
  std::string page =
      "<!doctype html><html lang=en><meta charset=utf-8>"
      "<meta name=viewport content='width=device-width'><title>What it does to your song</title>"
      "<style>body{font:16px/1.5 system-ui,sans-serif;max-width:800px;margin:2em auto;"
      "padding:0 1em;color:#1a1a1a;background:#fff}h1{font-size:1.5em}h2{font-size:1.25em;"
      "margin:2em 0 .3em}h3{font-size:1em;margin:1.4em 0 .2em}svg{width:100%;"
      "font:12px system-ui,sans-serif;fill:#555}.g{stroke:#ddd}.l{fill:none;stroke-width:2}"
      ".d{stroke-dasharray:6 4}.names{margin:0;font-size:.85em}.names span{margin-right:1em}"
      ".names i{display:inline-block;width:22px;margin-right:6px;vertical-align:middle}"
      "summary{cursor:pointer;padding:.6em 0}";
  page += player_style;
  page += "</style><h1>What it does to your song</h1>";
  if (!versions.empty())
    page += "<section id=listen><p>The same song in " + std::to_string(versions.size()) +
            " forms, all equally loud at 1 kHz. Change while it plays.</p><p><b>" +
            escaped(before_the_page) +
            "</b> Listen with your headphones straight in the computer's output, not through the "
            "unit: what the unit does is in the recording already.</p><p>" +
            escaped(about_the_louder(versions)) + "</p><div id=player></div></section><p>" +
            escaped(about_loudness(versions)) + "</p>";
  for (const auto& each : units) {
    const auto text = about_device(each.of, *each.card);
    page += "<h2>" + escaped(each.name) + "</h2>";
    if (!each.how.empty())
      page += "<p>" + escaped(each.how) + "</p>";
    for (const auto& one : each.of.run.note)
      page += "<p>Note: " + escaped(one) + "</p>";
    if (each.of.run.ears[0].song &&
        std::ranges::none_of(versions, [&](const version& v) { return v.name == each.name; }))
      page += say("<p>Note: it is not among the forms of the song. It was recorded more than %.0f "
                  "dB too softly, and raised by so much its hiss would be loud. Turn the unit or "
                  "the input's level up, and measure it again.</p>",
                  raised_at_most);
    for (const auto& one : text.answers)
      page += "<p class=answer>" + escaped(one) + "</p>";
    page += "<ul>";
    for (const auto& one : text.details)
      page += "<li>" + escaped(one);
    if (each.softer)
      page += "<li>" + escaped(about_softer(each));
    page += "</ul>";
  }
  for (std::size_t a = 0; a < units.size(); ++a)
    for (std::size_t b = a + 1; b < units.size(); ++b) {
      page += "<h2>" + escaped(units[a].name) + " and " + escaped(units[b].name) + "</h2><ul>";
      for (const auto& one : between_two(units[a].of, units[a].name, units[b].of, units[b].name))
        page += "<li>" + escaped(one);
      page += "</ul>";
    }
  page += "<h2>What this does not tell</h2><ul><li>What the unit does when it drives headphones: "
          "it was measured into a line input. A unit may give another curve or bend sooner with "
          "headphones as its load.<li>How loud you had it. This takes your player to have been at "
          "its own full volume, and Windows' volume where it was in the test. If the player was 6 "
          "dB lower, or makes all songs equally loud and turned yours down by that, the unit got 6 "
          "dB more here than when you listened, and does by so much more what it does to loud "
          "sounds.<li>What of it matters. It finds things far too small to hear, and cannot tell "
          "which of them makes a unit sound sterile or alive: only listening can. What is said "
          "\"to the ear\" goes by rules of thumb and was not measured.<li>What moves the "
          "loudness. That it moves is seen well, and why is sometimes a guess. After a loud part "
          "a slow unit may not be itself again when the next one begins, and then what follows is "
          "off too.<li>An echo. A soft copy of the sound a little later is a plain filter to this, "
          "and it is not named: the curve has many small even waves then.<li>Clicks and short "
          "breaks, as a worn plug or knob makes them. They may get any of the names here. When you "
          "hear them on this page, clean the plug or turn the knob a few times, and measure again."
          "<li>How high a narrow peak in the bass is: it may be 2 dB more than the picture has.";
  if (!units.empty())
    page += "<li>What the test may do to it that your song does not. " +
            escaped(about_the_test(units[0].of.run.over_song));
  page += "</ul><h2>Pictures</h2>";
  std::vector<line> curves;
  for (std::size_t i = 0; i < units.size(); ++i) {
    const auto& of = units[i].of;
    curves.push_back({of.shape[0].hz, of.shape[0].gain, units[i].name, colors[i % colors.size()]});
    curves.push_back({of.shape[0].hz, of.like.gain,
                      say("Contour %.2f, %.2f", of.like.bass, of.like.treble),
                      colors[i % colors.size()], true});
  }
  page += chart("How much louder each pitch comes out, against 1 kHz", curves, 20, 20000,
                detail::pitches, true, "dB", 3);
  for (const auto& each : units)
    page += "<details><summary>More of " + escaped(each.name) + "</summary>" +
            detail::pictures_of(each.of, *each.card) + "</details>";
  for (const auto& each : versions)
    page += "<script type='text/plain' class=version data-loud=" + say("%.1f", each.loud) +
            " data-name='" + escaped(each.name) + "'>" + in_letters(each.sound) + "</script>";
  if (!versions.empty())
    page += "<script>" + std::string(player_script) + "</script>";
  return page;
}
} // namespace kit
