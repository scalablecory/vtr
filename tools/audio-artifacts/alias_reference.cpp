// Independent high-rate controller model with the BASE-RATE band response held fixed.
// tools/probe.py ... OUTPUT_DIRECTORY CASE_INDEX FACTOR
#include "cases.hpp"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <complex>
#include <cstdio>
#include <filesystem>
#include <numbers>
#include <string_view>
#include <vtr/filter_design/bands.hpp>
namespace {
bool integer(const char* text, std::size_t& value) {
  const std::string_view s(text);
  const auto r = std::from_chars(s.data(), s.data() + s.size(), value);
  return r.ec == std::errc{} && r.ptr == s.data() + s.size();
}
struct model {
  long double fast = 0, body = 0, sustain = 0, relief = 0;
  long double f, b, e, r, up, down;
  const audio_artifacts::spec& c;
  model(const audio_artifacts::spec& cfg, std::size_t factor) : c(cfg) {
    const auto step = [&](double seconds) {
      return -std::expm1(-1.L / (cfg.rate * factor * seconds));
    };
    f = step(c.fast);
    b = step(c.body);
    e = step(c.engage);
    r = step(c.recover);
    up = step(c.rise);
    down = step(c.fall);
  }
  long double delta(long double band) {
    const auto power = band * band;
    fast += (power - fast) * f;
    body += (power - body) * b;
    long double cut = 0, onset = 0;
    if (body >= 1e-12L) {
      const auto db = 10 * std::log10(body), fd = 10 * std::log10(std::max(fast, 1e-12L));
      onset = std::clamp((fd - db - 3) / 6, 0.L, 1.L);
      const auto d = db - c.threshold, h = c.knee * .5L, slope = 1 - 1.L / c.ratio;
      if (d > -h) {
        if (c.knee == 0 || d >= h)
          cut = std::min(static_cast<long double>(c.range), slope * d);
        else {
          const auto t = d / c.knee + .5L;
          cut = std::min(static_cast<long double>(c.range), slope * h * t * t);
        }
      }
    }
    const auto target = -cut;
    sustain += (target - sustain) * (target < sustain ? e : r);
    sustain = std::clamp(sustain, -static_cast<long double>(c.range), 0.L);
    const auto relief_target = -sustain * c.punch * onset;
    relief += (relief_target - relief) * (relief_target > relief ? up : down);
    relief = std::clamp(relief, 0.L, -sustain);
    return (std::pow(10.L, c.amount * (sustain + relief) / 20) - 1) * band;
  }
};
} // namespace
int main(int argc, char** argv) {
  if (argc != 4)
    return 2;
  std::size_t index = 0, factor = 0;
  const auto all = audio_artifacts::cases();
  if (!integer(argv[2], index) || index >= all.size() || !integer(argv[3], factor) || factor < 1 ||
      factor > 4096)
    return 2;
  const auto c = all[index];
  if (std::string_view(c.event) != "none" || std::string_view(c.engine) != "band" ||
      c.stages != 1 || (c.channels > 1 && std::string_view(c.group) != "independent") ||
      c.variant != 0)
    return 2;
  std::size_t window = 4096;
  while (window < c.rate * .5)
    window *= 2;
  const auto bin =
      std::max<std::size_t>(1, static_cast<std::size_t>(std::round(c.frequency * window / c.rate)));
  const auto bin2 = std::max<std::size_t>(
      1, static_cast<std::size_t>(std::round(bin * (bin > window * .3 ? .7 : 1.4))));
  const auto co = vtr::filter_design::normalized_bandpass(c.rate, c.frequency, c.q);
  if (!co)
    return 1;
  const auto response = [&](std::size_t k) {
    const auto z = std::polar(1.L, -2 * std::numbers::pi_v<long double> * k / window);
    const long double b0 = co->b0, b1 = co->b1, b2 = co->b2, a1 = co->a1, a2 = co->a2;
    return (b0 + b1 * z + b2 * z * z) / (1.L + a1 * z + a2 * z * z);
  };
  const auto h1 = response(bin), h2 = response(bin2);
  // Enough warmup/context for the selected fast corner; factor-one comparison
  // with the real export is mandatory before attributing differences to aliasing.
  constexpr std::size_t context = 256;
  const auto begin = static_cast<std::size_t>(c.rate * 1.5);
  model controller(c, factor);
  std::filesystem::create_directories(argv[1]);
  const auto path = std::filesystem::path(argv[1]) / ("case-" + std::to_string(index) + "-factor-" +
                                                      std::to_string(factor) + ".delta.f64");
  std::FILE* file = std::fopen(path.c_str(), "wbx");
  if (!file)
    return 1;
  bool good = true;
  for (std::size_t i = 0; i < (window + 2 * context) * factor; ++i) {
    const long double n =
        static_cast<long double>(begin - context) + static_cast<long double>(i) / factor;
    const auto value = [&](std::size_t k, std::complex<long double> h) {
      return std::abs(h) *
             std::sin(2 * std::numbers::pi_v<long double> * k * n / window + std::arg(h));
    };
    long double band = value(bin, h1);
    if (std::string_view(c.signal) == "two_tone")
      band = (band + .7L * value(bin2, h2)) / 1.7L;
    const double delta = static_cast<double>(controller.delta(c.level * band));
    if (!std::isfinite(delta) || std::fwrite(&delta, sizeof(delta), 1, file) != 1) {
      good = false;
      break;
    }
  }
  const bool closed = std::fclose(file) == 0;
  return good && closed ? 0 : 1;
}
