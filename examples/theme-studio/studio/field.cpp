#include "field.hpp"

#include <vtr/color/difference.hpp>
#include <vtr/color/format.hpp>
#include <vtr/color/gamut.hpp>
#include <vtr/color/gamut_edge.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/fmath/fmath.hpp>

#include "view.hpp"

namespace studio {

namespace {
namespace fmath = vtr::fmath;

constexpr double pi = 3.14159265358979323846;

// How softly the limit nearly jumps in the field of a screen: the most that the chroma changes in
// a degree, and how far its creases are rounded off, in samples of the field.
struct passage {
  double steepest;
  int across;
};
// For each gamut, as soft as it takes for no step to be larger than those of other hues: softer
// than that only makes the blues dull. The limit of P3 falls more gently.
constexpr passage passages[] = {{0.010, 1}, {0.013, 0}, {0.010, 0}};

double less(double a, double b) noexcept { return a < b ? a : b; }

// The hues of the purest green and blue of a screen, which are not the same for each gamut.
struct primaries {
  double green, blue;
};
template <class Space>
constexpr primaries primaries_of() noexcept {
  const auto hue = [](double green, double blue) {
    return color::convert<color::oklch>(color::color<Space, double>{0.0, green, blue})[2];
  };
  return {hue(1, 0), hue(0, 1)};
}
constexpr primaries purest[] = {primaries_of<color::srgb>(), primaries_of<color::display_p3>(),
                                primaries_of<color::rec2020>()};

// Where the limit is smoothed, and how much of that is taken: beside pure blue all, and at the
// green of the screen, where the slope turns sharply, half. Every other crease of the limit is
// left as it is: to round it off would take the brightest yellow, pink and cyan away.
double smoothed_part(screen on, double hue) noexcept {
  const auto within = [&](double from, double to, double fade) {
    const double out = hue < from ? from - hue : hue > to ? hue - to : 0;
    return out >= fade ? 0 : (1 + fmath::cos(pi * out / fade)) / 2;
  };
  const auto [green, blue] = purest[static_cast<int>(on)];
  return within(blue - 9, blue + 12, 10) + within(green, green, 8) / 2;
}

// Whether the screen's nearest color differs from this one by less than an eye sees. At the hue
// and the lightness of #0000ff the edge of sRGB bends in: from a chroma of 0.266 to 0.313 the
// colors are outside, but by 0.001 at most, and a limit at 0.266 would leave out pure blue.
// Clipped in the light of the screen, which is the same as in its numbers and takes no curve:
// a field asks this some 100,000 times, and it is most of what a field takes. A theme crosses
// the same bend by the same limit, in vtr/theme/detail/cut.hpp: change both.
constexpr double unseen = 0.0025;
template <class Space>
double beyond(const color::color<color::oklab, double>& wanted) noexcept {
  using light = color::rgb_linear<typename Space::definition>;
  const auto shown = color::clip(color::convert<light>(wanted));
  return color::delta_e_ok(color::convert<color::oklab>(shown), wanted);
}
template <class Space>
bool nearly_in(const color::color<color::oklab, double>& wanted) noexcept {
  return beyond<Space>(wanted) < unseen;
}

template <class Space>
double most_of(double lightness, double hue) noexcept {
  double inside = color::max_chroma<Space>(lightness, hue);
  if (inside <= 0)
    return 0;
  const double a = fmath::cos(hue * pi / 180), b = fmath::sin(hue * pi / 180);
  const auto over = [&](double chroma) {
    return beyond<Space>({lightness, a * chroma, b * chroma}) - unseen;
  };
  constexpr double step = 0.008, precision = 1e-5;
  double under = over(inside), outside = inside + step;
  if (under >= 0) {
    outside = inside; // next to black max_chroma goes a little beyond what is told from black
    inside = 0;
    under = -unseen;
  }
  double above = over(outside);
  while (above < 0) {
    inside = outside;
    under = above;
    outside += step;
    above = over(outside);
  }
  // The way out is nearly straight here, so the line between the two ends finds the place in a
  // few steps. Each looks a little to the side of the end that is farther away, so that both
  // close in; a step that brought little is followed by a halving.
  for (bool halve = false; outside - inside > precision;) {
    const double apart = outside - inside;
    double next = inside + apart / 2;
    if (!halve) {
      const double there = inside - under * apart / (above - under);
      next = there + (there - inside < outside - there ? 0.4 : -0.4) * precision;
    }
    const double value = over(next);
    (value < 0 ? inside : outside) = next;
    (value < 0 ? under : above) = value;
    halve = outside - inside > apart / 2;
  }
  return inside;
}

// The values of a row, a circle, without a crease: the least within `across` of each, then a
// mean over the same reach. Each value that the mean takes is at most the one in its middle, so
// the result is, too.
void smooth(const double (&row)[color_field::wide], int across,
            double (&out)[color_field::wide]) noexcept {
  constexpr int wide = color_field::wide;
  double least[wide];
  for (int x = 0; x < wide; ++x) {
    least[x] = row[x];
    for (int k = -across; k <= across; ++k)
      least[x] = less(least[x], row[(x + k + wide) % wide]);
  }
  for (int x = 0; x < wide; ++x) {
    double sum = 0, weights = 0;
    for (int k = -across; k <= across; ++k) {
      const double weight = 1 + fmath::cos(pi * k / (across + 1));
      sum += weight * least[(x + k + wide) % wide];
      weights += weight;
    }
    out[x] = sum / weights;
  }
}
} // namespace

double color_field::limit(screen on, double lightness, double hue) noexcept {
  return on == screen::srgb ? most_of<color::srgb>(lightness, hue)
         : on == screen::p3 ? most_of<color::display_p3>(lightness, hue)
                            : most_of<color::rec2020>(lightness, hue);
}

bool color_field::shows(screen on, const theme::tone& wanted) noexcept {
  const auto lab = color::convert<color::oklab>(wanted);
  return on == screen::srgb ? nearly_in<color::srgb>(lab)
         : on == screen::p3 ? nearly_in<color::display_p3>(lab)
                            : nearly_in<color::rec2020>(lab);
}

theme::hex color_field::nearest(const theme::tone& wanted) noexcept {
  return theme::hex{color::encode<color::b8g8r8x8>(color::gamut_map<color::srgb>(wanted))};
}

void color_field::need(screen on, int y) noexcept {
  const int which = static_cast<int>(on);
  if (has_[which][y])
    return;
  has_[which][y] = true;
  const double step = passages[which].steepest * 360 / wide;
  double most[wide], row[wide], soft[wide];
  for (int x = 0; x < wide; ++x) {
    most[x] = row[x] = limit(on, lightness_at((y + 0.5) / high), hue_at((x + 0.5) / wide));
    limit_[which][y][x] = static_cast<float>(most[x]);
  }
  // No steeper than the step, seen from either side; twice around, since the hues are a circle.
  for (int x = 1; x < 2 * wide; ++x)
    row[x % wide] = less(row[x % wide], row[(x - 1) % wide] + step);
  for (int x = 2 * wide; x > 0; --x)
    row[(x - 1) % wide] = less(row[(x - 1) % wide], row[x % wide] + step);
  smooth(row, passages[which].across, soft);
  for (int x = 0; x < wide; ++x) {
    const double part = smoothed_part(on, hue_at((x + 0.5) / wide));
    soft_[which][y][x] = static_cast<float>(soft[x]);
    edge_[which][y][x] = static_cast<float>(most[x] + part * (soft[x] - most[x]));
  }
}

int color_field::missing(screen on) const noexcept {
  int out = 0;
  for (const bool each : has_[static_cast<int>(on)])
    out += !each;
  return out;
}

int color_field::work_ahead(screen on) noexcept {
  for (int y = 0; y < high; ++y)
    if (!has_[static_cast<int>(on)][y]) {
      need(on, y);
      break;
    }
  return missing(on);
}

double color_field::edge(screen on, double lightness, double hue) noexcept {
  constexpr double least = 1e-4; // where the screen has black or white alone; it is divided by
  const double part = smoothed_part(on, hue), most = limit(on, lightness, hue);
  if (part <= 0 || most < least)
    return most < least ? least : most;
  double y = (top - lightness) / (top - bottom) * high - 0.5;
  y = y < 0 ? 0 : y > high - 1 ? high - 1 : y;
  const double x = place_of(hue) * wide - 0.5 + wide; // not below 0
  const int row = y >= high - 1 ? high - 2 : static_cast<int>(y), column = static_cast<int>(x);
  const double lower = y - row, right = x - column;
  need(on, row);
  need(on, row + 1);
  const auto& all = soft_[static_cast<int>(on)];
  const auto between = [&](int at) {
    return static_cast<double>(all[at][column % wide]) * (1 - right) +
           static_cast<double>(all[at][(column + 1) % wide]) * right;
  };
  const double soft = between(row) * (1 - lower) + between(row + 1) * lower;
  return most + part * (less(soft, most) - most);
}

theme::tone color_field::color_at(screen on, const spot& at) noexcept {
  const double most = limit(on, at.lightness, at.hue), field = edge(on, at.lightness, at.hue);
  const double wanted =
      at.strength <= 1 ? at.strength * field : field + (at.strength - 1) * (most - field);
  return {at.lightness, wanted < most ? wanted : most, at.hue};
}

spot color_field::spot_of(screen on, const theme::tone& color) noexcept {
  constexpr double close = 2e-4; // to the limit, below a step of 8 bits
  const double most = limit(on, color[0], color[2]), field = edge(on, color[0], color[2]);
  const double strength = most <= close || color[1] < field - close ? color[1] / field
                          : color[1] >= most - close                ? 2
                          : color[1] < field                        ? 1
                                             : 1 + (color[1] - field) / (most - field);
  return {color[2], color[0], strength};
}

theme::given_color color_field::picked(screen on, const spot& at, bool finer) noexcept {
  const theme::tone wanted = color_at(on, at);
  if (!finer && shows(screen::srgb, wanted))
    return nearest(wanted);
  const theme::given_color out = wanted;
  if (out.widest <= on)
    return out;
  // Clipped, not mapped: a map takes the pure blues, beside which the edge bends in, far away.
  return on == screen::srgb ? theme::given_color(color::clip(color::convert<color::srgb>(wanted)))
         : on == screen::p3
             ? theme::given_color(color::clip(color::convert<color::display_p3>(wanted)))
             : theme::given_color(color::clip(color::convert<color::rec2020>(wanted)));
}

template <class Take>
void color_field::each_sample(screen of, screen shown_on, double strength, int step,
                              Take take) noexcept {
  VTR_ASSERT(step > 0 && wide % step == 0 && high % step == 0);
  const bool cut = of > shown_on;
  double hue_cos[wide], hue_sin[wide];
  for (int x = step / 2; x < wide; x += step) {
    const double angle = hue_at((x + 0.5) / wide) * pi / 180;
    hue_cos[x] = fmath::cos(angle);
    hue_sin[x] = fmath::sin(angle);
  }
  for (int y = step / 2; y < high; y += step) {
    need(of, y);
    if (cut)
      need(shown_on, y);
    for (int x = step / 2; x < wide; x += step) {
      double chroma = strength * static_cast<double>(edge_[static_cast<int>(of)][y][x]);
      if (cut)
        chroma = less(chroma, static_cast<double>(edge_[static_cast<int>(shown_on)][y][x]));
      take(color::color<color::oklab, float>{static_cast<float>(lightness_at((y + 0.5) / high)),
                                             static_cast<float>(chroma * hue_cos[x]),
                                             static_cast<float>(chroma * hue_sin[x])});
    }
  }
}

void color_field::draw(screen of, screen shown_on, double strength, int step,
                       std::span<std::uint8_t> out, theme::vision who) noexcept {
  VTR_ASSERT(shown_on != screen::rec2020);
  VTR_ASSERT(out.size() >= static_cast<std::size_t>(wide / step * (high / step) * 4));
  const auto code_in = [&]<class Space>(Space, const color::color<color::oklab, float>& wanted) {
    if (who == theme::vision::normal)
      return color::encode<color::b8g8r8x8>(color::convert<Space>(wanted));
    return color::encode<color::b8g8r8x8>(seen_on<Space>(wanted, who));
  };
  std::size_t at = 0;
  each_sample(of, shown_on, strength, step, [&](const auto& wanted) {
    const std::uint32_t code = shown_on == screen::srgb ? code_in(color::srgb{}, wanted)
                                                        : code_in(color::display_p3{}, wanted);
    out[at++] = static_cast<std::uint8_t>(code >> 16);
    out[at++] = static_cast<std::uint8_t>(code >> 8);
    out[at++] = static_cast<std::uint8_t>(code);
    out[at++] = 255;
  });
}

void color_field::draw_wide(screen of, double strength, int step, std::span<float> out,
                            theme::vision who) noexcept {
  VTR_ASSERT(out.size() >= static_cast<std::size_t>(wide / step * (high / step) * 4));
  std::size_t at = 0;
  each_sample(of, screen::rec2020, strength, step, [&](const auto& wanted) {
    const auto shown = color::convert<color::display_p3>(seen_on<color::rec2020>(wanted, who));
    for (const double part : shown.c)
      out[at++] = static_cast<float>(part);
    out[at++] = 1;
  });
}

double color_field::inside(screen narrower, screen of, double strength, int column,
                           int row) noexcept {
  need(narrower, row);
  need(of, row);
  return static_cast<double>(limit_[static_cast<int>(narrower)][row][column]) -
         strength * static_cast<double>(edge_[static_cast<int>(of)][row][column]);
}

} // namespace studio
