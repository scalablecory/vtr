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

// The hues that get more room: `more` times the room of the others at `hue`, fading to none
// `reach` degrees from it.
struct room {
  double more, hue, reach;
};
// Pure blue, where the limit nearly jumps: 2.8 times the room of the others.
constexpr room rooms[] = {{1.8, 264, 26}};
constexpr double most_change = 1.9; // of the chroma, as if it went on across the whole width
constexpr int across = 3;           // how far the smoothing reaches, in samples

double less(double a, double b) noexcept { return a < b ? a : b; }

// Where the limit is smoothed, and how much of that is taken: beside pure blue all, and at the
// green of the screen, where the slope turns sharply, half. Every other crease of the limit is
// left as it is: to round it off would take the brightest yellow, pink and cyan away.
double smoothed_part(double hue) noexcept {
  const auto within = [&](double from, double to, double fade) {
    const double out = hue < from ? from - hue : hue > to ? hue - to : 0;
    return out >= fade ? 0 : (1 + fmath::cos(pi * out / fade)) / 2;
  };
  return within(255, 272, 10) + within(142, 142, 8) / 2;
}

// The room taken by the hues from 0 to `hue`: each room is half of 1 + cos, whose sum is known.
double room_up_to(double hue) noexcept {
  double out = hue;
  for (const room& each : rooms) {
    const auto up_to = [&](double at) {
      const double part = (at - each.hue) / each.reach;
      const double within = part < -1 ? -1 : part > 1 ? 1 : part;
      return each.more * each.reach / 2 * (within + 1 + fmath::sin(pi * within) / pi);
    };
    out += up_to(hue) - up_to(0);
  }
  return out;
}

// Whether the screen's nearest color differs from this one by less than an eye sees. At the hue
// and the lightness of #0000ff the edge of sRGB bends in: from a chroma of 0.266 to 0.313 the
// colors are outside, but by 0.001 at most, and a limit at 0.266 would leave out pure blue.
template <class Space>
bool nearly_in(const theme::tone& wanted) noexcept {
  constexpr double unseen = 0.0025;
  const auto shown = color::clip(color::convert<Space>(wanted));
  return color::delta_e_ok(color::convert<color::oklab>(shown),
                           color::convert<color::oklab>(wanted)) < unseen;
}

template <class Space>
double most_of(double lightness, double hue) noexcept {
  double inside = color::max_chroma<Space>(lightness, hue);
  if (inside <= 0)
    return 0;
  constexpr double step = 0.008, precision = 1e-5;
  double outside = inside + step;
  while (nearly_in<Space>({lightness, outside, hue})) {
    inside = outside;
    outside += step;
  }
  while (outside - inside > precision) {
    const double middle = (inside + outside) / 2;
    (nearly_in<Space>({lightness, middle, hue}) ? inside : outside) = middle;
  }
  return inside;
}

// The values of a row, a circle, without a crease: the least within `across` of each, then a
// mean over the same reach. Each value that the mean takes is at most the one in its middle, so
// the result is, too.
void smooth(const double (&row)[color_field::wide], double (&out)[color_field::wide]) noexcept {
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

double color_field::place_of(double hue) noexcept { return room_up_to(hue) / room_up_to(360); }

double color_field::hue_at(double x) noexcept {
  double low = 0, high_end = 360;
  for (int i = 0; i < 40; ++i) {
    const double middle = (low + high_end) / 2;
    (place_of(middle) < x ? low : high_end) = middle;
  }
  return (low + high_end) / 2;
}

double color_field::limit(screen on, double lightness, double hue) noexcept {
  return on == screen::srgb ? most_of<color::srgb>(lightness, hue)
                            : most_of<color::display_p3>(lightness, hue);
}

bool color_field::shows(screen on, const theme::tone& wanted) noexcept {
  return on == screen::srgb ? nearly_in<color::srgb>(wanted) : nearly_in<color::display_p3>(wanted);
}

theme::hex color_field::nearest(const theme::tone& wanted) noexcept {
  return theme::hex{color::encode<color::b8g8r8x8>(color::gamut_map<color::srgb>(wanted))};
}

void color_field::fill(screen on) noexcept {
  const int which = static_cast<int>(on);
  if (filled_[which])
    return;
  filled_[which] = true;
  double hues[wide], part[wide];
  for (int x = 0; x < wide; ++x) {
    hues[x] = hue_at((x + 0.5) / wide);
    part[x] = smoothed_part(hues[x]);
  }
  constexpr double step = most_change / wide;
  for (int y = 0; y < high; ++y) {
    double most[wide], row[wide], soft[wide];
    for (int x = 0; x < wide; ++x)
      most[x] = row[x] = limit(on, lightness_at((y + 0.5) / high), hues[x]);
    if (on == screen::srgb)
      for (int x = 0; x < wide; ++x)
        srgb_limit_[y][x] = static_cast<float>(most[x]);
    // No steeper than the step, seen from either side; twice around, since the hues are a circle.
    for (int x = 1; x < 2 * wide; ++x)
      row[x % wide] = less(row[x % wide], row[(x - 1) % wide] + step);
    for (int x = 2 * wide; x > 0; --x)
      row[(x - 1) % wide] = less(row[(x - 1) % wide], row[x % wide] + step);
    smooth(row, soft);
    for (int x = 0; x < wide; ++x) {
      soft_[which][y][x] = static_cast<float>(soft[x]);
      edge_[which][y][x] = static_cast<float>(most[x] + part[x] * (soft[x] - most[x]));
    }
  }
}

double color_field::edge(screen on, double lightness, double hue) noexcept {
  constexpr double least = 1e-4; // where the screen has black or white alone; it is divided by
  const double part = smoothed_part(hue), most = limit(on, lightness, hue);
  if (part <= 0 || most < least)
    return most < least ? least : most;
  fill(on);
  double y = (top - lightness) / (top - bottom) * high - 0.5;
  y = y < 0 ? 0 : y > high - 1 ? high - 1 : y;
  const double x = place_of(hue) * wide - 0.5 + wide; // not below 0
  const int row = y >= high - 1 ? high - 2 : static_cast<int>(y), column = static_cast<int>(x);
  const double lower = y - row, right = x - column;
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

void color_field::draw(screen on, double strength, int step, std::span<std::uint8_t> out,
                       theme::vision who) noexcept {
  VTR_ASSERT(step > 0 && wide % step == 0 && high % step == 0);
  VTR_ASSERT(out.size() >= static_cast<std::size_t>(wide / step * (high / step) * 4));
  fill(on);
  double hue_cos[wide], hue_sin[wide];
  for (int x = step / 2; x < wide; x += step) {
    const double angle = hue_at((x + 0.5) / wide) * pi / 180;
    hue_cos[x] = fmath::cos(angle);
    hue_sin[x] = fmath::sin(angle);
  }
  const auto code_in = [&]<class Space>(Space, const color::color<color::oklab, float>& wanted) {
    if (who == theme::vision::normal)
      return color::encode<color::b8g8r8x8>(color::convert<Space>(wanted));
    return color::encode<color::b8g8r8x8>(seen_on<Space>(wanted, who));
  };
  std::size_t at = 0;
  for (int y = step / 2; y < high; y += step)
    for (int x = step / 2; x < wide; x += step) {
      const double chroma = strength * edge_[static_cast<int>(on)][y][x];
      const color::color<color::oklab, float> wanted{
          static_cast<float>(lightness_at((y + 0.5) / high)),
          static_cast<float>(chroma * hue_cos[x]), static_cast<float>(chroma * hue_sin[x])};
      const std::uint32_t code = on == screen::srgb ? code_in(color::srgb{}, wanted)
                                                    : code_in(color::display_p3{}, wanted);
      out[at++] = static_cast<std::uint8_t>(code >> 16);
      out[at++] = static_cast<std::uint8_t>(code >> 8);
      out[at++] = static_cast<std::uint8_t>(code);
      out[at++] = 255;
    }
}

double color_field::inside_srgb(double strength, int column, int row) noexcept {
  fill(screen::srgb);
  fill(screen::p3);
  return static_cast<double>(srgb_limit_[row][column]) -
         strength * static_cast<double>(edge_[static_cast<int>(screen::p3)][row][column]);
}

} // namespace studio
