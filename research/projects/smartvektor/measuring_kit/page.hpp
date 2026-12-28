// The result as files: numbers for a fit (OUT.csv), and a page with pictures (OUT.html) that any
// browser opens from the disk.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "verdict.hpp"

namespace kit {
struct line {
  std::vector<double> x, y;
  const char* name;
  const char* color;
  bool dashed = false;
};
// One chart; `x` is a pitch on a logarithmic scale, or plain.
inline std::string chart(const char* title, const std::vector<line>& lines, double x0, double x1,
                         std::vector<double> ticks, bool pitches, const char* unit,
                         double least_span) {
  constexpr double wide = 760, high = 260, left = 46, bottom = 24, top = 30;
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
  std::string out = say("<h2>%s</h2><svg viewBox='0 0 %g %g' role='img' aria-label='%s'>", title,
                        wide, high, title);
  for (double y = y0; y <= y1 + step / 2; y += step)
    out += say("<path class='g' d='M%g %.1fH%g'/><text x='%g' y='%.1f' text-anchor='end'>%g</text>",
               left, py(y), wide - 8, left - 6, py(y) + 4, std::round(y * 10) / 10 + 0.);
  for (const double x : ticks)
    out += pitches && x >= 1000
               ? say("<text x='%.1f' y='%g' text-anchor='middle'>%gk</text>", px(x), high - 6,
                     x / 1000)
               : say("<text x='%.1f' y='%g' text-anchor='middle'>%g</text>", px(x), high - 6, x);
  out += say("<text x='%g' y='14'>%s</text>", 4., unit);
  double legend = left + 90;
  for (const auto& l : lines) {
    out += say("<path d='M%g 10h22' stroke='%s' class='l%s'/><text x='%g' y='14'>%s</text>", legend,
               l.color, l.dashed ? " d" : "", legend + 28, l.name);
    legend += 46 + 6.6 * static_cast<double>(std::string(l.name).size());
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

inline bool write_page(const std::string& name, const take& run, const take& card,
                       const curve& shape, const nearest& like,
                       const std::vector<std::string>& lines) {
  const auto& ear = run.ears[0];
  const auto& dry = card.ears[0];
  std::FILE* csv = std::fopen((name + ".csv").c_str(), "w");
  if (!csv)
    return false;
  const auto at_level = [&](std::size_t i, double hz) {
    return ear.at[i] && dry.at[i]
               ? db(value_at(*ear.at[i], hz) / value_at(*dry.at[i], hz)) - shape.at_1k
               : std::nan("");
  };
  std::fprintf(csv, "hz,db,phase_degrees,excess_degrees,db_loud,db_soft,contour_db\n");
  std::vector<double> loudest, softest;
  for (std::size_t i = 0; i < shape.hz.size(); ++i) {
    loudest.push_back(at_level(1, shape.hz[i]));
    softest.push_back(at_level(2, shape.hz[i]));
    std::fprintf(csv, "%.3f,%.4f,%.2f,%.2f,%.4f,%.4f,%.4f\n", shape.hz[i], shape.gain[i],
                 shape.phase[i], shape.excess[i], loudest.back(), softest.back(), like.gain[i]);
  }
  bool good = std::fclose(csv) == 0;

  std::string page =
      "<!doctype html><meta charset=utf-8><meta name=viewport content='width=device-width'>"
      "<title>What the device does</title><style>body{font:16px/1.5 "
      "system-ui,sans-serif;max-width:800px;"
      "margin:2em auto;padding:0 "
      "1em;color:#1a1a1a;background:#fff}h1{font-size:1.5em}h2{font-size:1.05em;"
      "margin:1.6em 0 .3em}svg{width:100%;font:12px system-ui,sans-serif;fill:#555}.g{stroke:#ddd}"
      ".l{fill:none;stroke-width:2}.d{stroke-dasharray:6 4}</style><h1>What the device does</h1>";
  for (const auto& each : lines)
    page += "<p>" + each + "</p>";
  const std::vector<double> pitches{20, 50, 100, 200, 500, 1000, 2000, 5000, 10000, 20000};
  constexpr const char *blue = "#0b6bcb", *orange = "#c2500a", *green = "#2b7a3d", *gray = "#777";
  page += chart("How much louder each pitch comes out, against 1 kHz",
                {{shape.hz, shape.gain, "device", blue},
                 {shape.hz, like.gain, "Contour, nearest", orange, true}},
                20, 20000, pitches, true, "dB", 3);
  page += chart("The same at three levels",
                {{shape.hz, softest, "soft (-30 dB)", green},
                 {shape.hz, shape.gain, "middle (-18)", blue},
                 {shape.hz, loudest, "loud (-6)", orange}},
                20, 20000, pitches, true, "dB", 3);
  page += chart("Phase",
                {{shape.hz, shape.phase, "device", blue},
                 {shape.hz, shape.excess, "beyond what the curve explains", gray, true}},
                20, 20000, pitches, true, "degrees", 20);
  if (run.whole && card.whole) {
    std::vector<line> tones;
    constexpr std::array names{"70 Hz", "35 Hz", "1 kHz"};
    constexpr std::array colors{blue, green, orange};
    for (std::size_t t = 0; t < 3; ++t) {
      line one{{}, {}, names[t], colors[t]};
      for (std::size_t i = 0; i < std::size_t(stairs); ++i)
        one.x.push_back(ear.stairs[t][i].level),
            one.y.push_back(ear.stairs[t][i].gain - dry.stairs[t][i].gain);
      tones.push_back(one);
    }
    page += chart("A steady tone against the curve, by its level: flat for a plain filter", tones,
                  -48, -6, {-48, -42, -36, -30, -24, -18, -12, -6}, false, "dB", 1);
    std::vector<line> bands;
    for (std::size_t b = 0; b < 3; ++b) {
      line one{{}, ear.bands[b].gains, ear.bands[b].name, colors[b]};
      for (std::size_t i = 0; i < one.y.size(); ++i)
        one.x.push_back((static_cast<double>(i) + 1) * detail::breath / 2);
      bands.push_back(one);
    }
    page += chart("The music against the curve, over time: flat for a plain filter", bands, 0,
                  music_seconds, {0, 5, 10, 15, 20}, false, "dB", 1);
    std::vector<line> overtones;
    constexpr std::array which{"second harmonic", "third"};
    for (std::size_t k = 0; k < 2; ++k) {
      line one{{}, {}, which[k], colors[k]};
      for (const auto& [hz, level] : ear.over[k])
        one.x.push_back(hz), one.y.push_back(level);
      overtones.push_back(one);
    }
    page += chart("Harmonics of a loud tone, against the tone", overtones, 20, 10000,
                  {20, 50, 100, 200, 500, 1000, 2000, 5000, 10000}, true, "dB", 20);
  }
  std::FILE* html = std::fopen((name + ".html").c_str(), "w");
  if (!html)
    return false;
  good = std::fwrite(page.data(), 1, page.size(), html) == page.size() && good;
  return std::fclose(html) == 0 && good;
}
} // namespace kit
