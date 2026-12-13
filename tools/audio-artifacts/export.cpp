// Hosted artifact driver. Numeric cases are deterministic code, not a new input format.
// tools/probe.py tools/audio-artifacts/export.cpp OUTPUT_DIRECTORY [CASE_INDEX [MAX_FRAMES]]
#include "cases.hpp"
#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <complex>
#include <cstdio>
#include <filesystem>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/contour/dynamics.hpp>

namespace {
using audio_artifacts::cases;
using audio_artifacts::spec;
constexpr double pi = 3.14159265358979323846;
struct fixture {
  std::array<vtr::signal_filter::section_state, 4> states{};
  std::array<vtr::audio_dynamics::group_state, 4> groups{};
  std::array<vtr::audio_dynamics::group_geometry, 4> links{};
  std::array<double, 4> bands{}, energy{};
  std::array<std::size_t, 4> map{0, 1, 2, 3};
  vtr::audio_dynamics::processor node;
  bool bind(const vtr::audio_dynamics::prepared& p, const spec& c) {
    const auto g = std::string(c.group) == "independent" ? c.channels : 1;
    return node
        .bind(p,
              {c.channels, g,
               g == 1 ? std::span<const std::size_t>{} : std::span(map).first(c.channels)},
              {std::span(states).first(c.channels), std::span(groups).first(g),
               std::span(links).first(g), std::span(bands).first(c.channels),
               std::span(energy).first(g)})
        .has_value();
  }
};
struct file {
  std::FILE* p = nullptr;
  explicit file(const std::filesystem::path& path) : p(std::fopen(path.c_str(), "wbx")) {}
  ~file() {
    if (p)
      std::fclose(p);
  }
  bool close() {
    if (!p)
      return false;
    const auto result = std::fclose(p);
    p = nullptr;
    return result == 0;
  }
  template <class T>
  bool write(std::span<T> data) {
    return p && std::fwrite(data.data(), sizeof(T), data.size(), p) == data.size();
  }
};
double pole_seconds(const vtr::signal_filter::section_coefficients& co, double rate) {
  const long double a1 = co.a1, a2 = co.a2;
  const auto root = std::sqrt(std::complex<long double>(a1 * a1 - 4 * a2, 0));
  const auto radius = std::max(std::abs((-a1 + root) / 2.L), std::abs((-a1 - root) / 2.L));
  if (radius == 0)
    return 0;
  if (radius >= 1)
    return std::numeric_limits<double>::infinity();
  return static_cast<double>(-1 / (std::log(radius) * rate));
}
bool run(const spec& c, std::size_t index, const std::filesystem::path& directory,
         std::size_t limit, bool settled, bool freeze) {
  using namespace vtr;
  const auto stem = directory / ("case-" + std::to_string(index));
  file metadata(stem.string() + ".json");
  if (!metadata.p)
    return false;
  std::size_t window = 4096;
  while (window < c.rate * .5)
    window *= 2;
  const auto event = std::string(c.event);
  const bool temporal = event != "none";
  auto begin = temporal ? 0 : static_cast<std::size_t>(c.rate * 1.5);
  const auto bin =
      std::max<std::size_t>(1, static_cast<std::size_t>(std::round(c.frequency * window / c.rate)));
  const double frequency = temporal ? 120 : bin * c.rate / window;
  const auto bin2 = std::max<std::size_t>(
      1, static_cast<std::size_t>(std::round(bin * (bin > window * .3 ? .7 : 1.4))));
  const double frequency2 = bin2 * c.rate / window;
  audio_dynamics::config cfg;
  cfg.frequency_hz = c.frequency;
  cfg.q = c.q;
  cfg.amount = c.amount;
  cfg.punch_preserve = c.punch;
  cfg.fast_seconds = c.fast;
  cfg.body_seconds = c.body;
  cfg.engage_seconds = c.engage;
  cfg.recover_seconds = c.recover;
  cfg.relief_rise_seconds = c.rise;
  cfg.relief_fall_seconds = c.fall;
  cfg.curve = {c.threshold, c.ratio, c.knee, c.range};
  if (freeze)
    cfg.bypass = audio_dynamics::bypass_mode::freeze;
  auto plan = audio_dynamics::prepare(c.rate, cfg);
  const auto co = filter_design::peaking(c.rate, c.frequency, c.q, 6);
  auto eq = contour::prepare(c.rate);
  const bool ready = plan && co && eq;
  double slowest = 0;
  if (ready && settled && !temporal) {
    const auto engine = std::string(c.engine);
    if (engine == "band" || engine == "contour") {
      slowest = std::max({pole_seconds(plan->coefficients(), c.rate), c.fast, c.body, c.engage,
                          c.recover, c.rise, c.fall});
      if (engine == "contour")
        for (const auto& section : *eq)
          slowest = std::max(slowest, pole_seconds(section, c.rate));
    } else if (engine == "linear")
      slowest = pole_seconds(*co, c.rate);
    if (!std::isfinite(slowest))
      return false;
    const long double periods = std::ceil(std::max(3.L, 40.L * slowest) * c.rate / window) + 3;
    if (periods > static_cast<long double>(std::numeric_limits<std::size_t>::max() / window - 1))
      return false;
    begin = static_cast<std::size_t>(periods) * window;
  }
  const auto full = temporal ? static_cast<std::size_t>(c.rate * 1.5) : begin + window;
  const auto total = std::min(full, limit);
  const auto count = total > begin ? total - begin : 0;
  std::fprintf(
      metadata.p,
      "{\"id\":%zu,\"rate\":%.17g,\"frequency\":%.17g,\"tone\":%.17g,\"tone2\":%.17g,\"q\":%.17g,"
      "\"level\":%.17g,\"amount\":%.17g,\"punch\":%.17g,\"fast\":%.17g,\"body\":%.17g,\"engage\":%."
      "17g,\"recover\":%.17g,\"rise\":%.17g,\"fall\":%.17g,\"threshold\":%.17g,\"ratio\":%.17g,"
      "\"knee\":%.17g,\"range\":%.17g,\"channels\":%u,\"stages\":%u,\"variant\":%u,\"signal\":\"%"
      "s\",\"engine\":\"%s\",\"event\":\"%s\",\"group\":\"%s\",\"analysis_start\":%zu,\"analysis_"
      "frames\":%zu,\"frames\":%zu,\"bin\":%zu,\"bin2\":%zu,\"prepared\":%s,",
      index, c.rate, c.frequency, frequency, frequency2, c.q, c.level, c.amount, c.punch, c.fast,
      c.body, c.engage, c.recover, c.rise, c.fall, c.threshold, c.ratio, c.knee, c.range,
      c.channels, c.stages, c.variant, c.signal, c.engine, c.event, c.group, begin, count, total,
      bin, bin2, ready ? "true" : "false");
  std::fprintf(
      metadata.p,
      "\"metadata_schema\":2,\"settled_override\":%s,\"slowest_time_constant_seconds\":%.17g,"
      "\"settling_time_constants\":40,\"closure_pairs_horizon\":3,\"control_seconds\":%.17g,"
      "\"onset_db\":%.17g,\"onset_width_db\":%.17g,\"floor_db\":%.17g,\"bypass\":\"%s\",",
      settled && !temporal ? "true" : "false", slowest, cfg.control_seconds, cfg.onset_db,
      cfg.onset_width_db, cfg.floor_db, freeze ? "freeze" : "track");
  if (!ready) {
    std::fprintf(metadata.p, "\"fault\":\"preparation\"}\n");
    return metadata.close();
  }
  const auto coefficients = *co;
  std::fprintf(metadata.p, "\"linear_coefficients\":[%.17g,%.17g,%.17g,%.17g,%.17g],",
               coefficients.b0, coefficients.b1, coefficients.b2, coefficients.a1, coefficients.a2);
  fixture first, second, reference;
  if (!first.bind(*plan, c) || !second.bind(*plan, c))
    return false;
  auto reference_cfg = cfg;
  reference_cfg.amount = 1;
  auto reference_plan = audio_dynamics::prepare(c.rate, reference_cfg);
  if (!reference_plan || !reference.bind(*reference_plan, c))
    return false;
  std::array<signal_filter::section_state, 4> linear{}, reference_band{};
  std::array<signal_filter::section_state, 16> eq_state{};
  std::array<double, 4> eq_scratch{};
  contour::dynamic_cascade full_filter;
  const auto engine = std::string(c.engine);
  const bool two_tone = std::string(c.signal) == "two_tone";
  const bool independent = std::string(c.group) == "independent";
  if (engine == "contour" &&
      !full_filter.bind(*eq, c.channels, std::span(eq_state).first(4 * c.channels),
                        std::span(eq_scratch).first(c.channels), 1, 1, {&first.node}))
    return false;
  file input(stem.string() + ".input.f32"), output(stem.string() + ".output.f32"),
      precise(stem.string() + ".output.f64"), gain(stem.string() + ".gain.f32"),
      ref(stem.string() + ".reference.f32");
  if (!input.p || !output.p || !precise.p || !gain.p || !ref.p)
    return false;
  bool failed = false;
  std::size_t failed_at = 0;
  double maximum_state = 0;
  std::uint32_t noise = 0x4f41b73d;
  for (std::size_t n = 0; n < total; ++n) {
    const double t = n / c.rate;
    if (event == "ramp") {
      if (n == static_cast<std::size_t>(.3 * c.rate) && !first.node.set_controls({0, .1}))
        return false;
      if (n == static_cast<std::size_t>(.305 * c.rate) && !first.node.set_controls({1, 1}))
        return false;
      if (n == static_cast<std::size_t>(.7 * c.rate) && !first.node.set_controls({.4, .5}))
        return false;
    }
    if (event == "reenable") {
      if (n == static_cast<std::size_t>(.2 * c.rate) && !first.node.set_controls({0, c.punch}))
        return false;
      if (n == static_cast<std::size_t>(.9 * c.rate) && !first.node.set_controls({1, c.punch}))
        return false;
    }
    std::array<float, 4> x{}, y{}, r{}, g{};
    std::array<double, 4> u{};
    for (unsigned channel = 0; channel < c.channels; ++channel) {
      double v = std::sin(2 * pi * frequency * t + .37 * channel);
      if (two_tone)
        v = (v + .7 * std::sin(2 * pi * frequency2 * t + .13 * channel)) / 1.7;
      if (temporal) {
        v = std::sin(2 * pi * 120 * t + .37 * channel);
        if (event == "reenable" && t >= .5)
          v = .15 *
              std::sin(2 * pi * (c.variant == 0 ? 37 : (c.variant == 1 ? 370 : 3000)) * t + 1.2);
        if (event == "level" && t > .5)
          v *= t < 1 ? .02 : .6;
        if (event == "silence" && t > .4)
          v = 0;
        if (event == "bursts")
          v = .15 * v + ((std::fmod(t, .25) < .025) ? .85 * std::cos(2 * pi * 70 * t) : 0);
        if (event == "stimulus") {
          const auto shape = std::string(c.signal);
          if (shape == "impulse")
            v = n == static_cast<std::size_t>(.1 * c.rate) ? 1 : 0;
          if (shape == "step")
            v = t >= .1 && t < .4 ? 1 : 0;
          if (shape == "sweep")
            v = std::sin(2 * pi * (.001 * c.rate * t + .16 * c.rate * t * t));
          if (shape == "noise") {
            noise ^= noise << 13;
            noise ^= noise >> 17;
            noise ^= noise << 5;
            v = t < .7 ? static_cast<double>(noise) / 2147483648. - 1 : 0;
          }
        }
      }
      if (c.variant == 1 && channel % 2)
        v = -v;
      if (c.variant == 2 && channel % 2)
        v *= .01;
      x[channel] = static_cast<float>(c.level * v);
      u[channel] = x[channel];
    }
    if (!input.write(std::span(x).first(c.channels)))
      return false;
    if (engine == "contour") {
      const auto progress =
          full_filter.process(std::span(x).first(c.channels), std::span(y).first(c.channels));
      failed = progress.produced != 1;
      std::copy_n(eq_scratch.begin(), c.channels, u.begin());
      if (c.stages == 2 && !second.node.process(std::span(u).first(c.channels)))
        failed = true;
    } else if (engine == "band") {
      failed = !first.node.process(std::span(u).first(c.channels));
      if (c.stages == 2 && !second.node.process(std::span(u).first(c.channels)))
        failed = true;
    } else
      for (unsigned channel = 0; channel < c.channels; ++channel) {
        if (engine == "linear") {
          const auto next = signal_filter::evaluate(coefficients, linear[channel], u[channel]);
          linear[channel] = next.next;
          u[channel] = next.output;
        } else if (engine == "clip")
          u[channel] = std::clamp(u[channel], -.5, .5);
      }
    if (failed) {
      failed_at = n;
      break;
    }
    if (event == "reenable") {
      std::array<double, 4> v{};
      std::copy_n(x.begin(), c.channels, v.begin());
      if (!reference.node.process(std::span(v).first(c.channels)))
        return false;
      for (unsigned channel = 0; channel < c.channels; ++channel) {
        const auto bp =
            signal_filter::evaluate(plan->coefficients(), reference_band[channel], x[channel]);
        reference_band[channel] = bp.next;
        const auto group = independent ? channel : 0;
        const auto& state = reference.groups[group];
        const double db =
            first.node.current_controls().amount * (state.sustain_db + state.relief_db);
        r[channel] = static_cast<float>(x[channel] + (std::pow(10., db / 20) - 1) * bp.output);
      }
    } else
      std::copy_n(x.begin(), c.channels, r.begin());
    for (unsigned channel = 0; channel < c.channels; ++channel) {
      y[channel] = static_cast<float>(u[channel]);
      g[channel] = static_cast<float>(first.groups[independent ? channel : 0].gain_db);
      maximum_state = std::max(
          {maximum_state, std::abs(first.states[channel].z1), std::abs(first.states[channel].z2)});
      if (c.stages == 2)
        maximum_state = std::max({maximum_state, std::abs(second.states[channel].z1),
                                  std::abs(second.states[channel].z2)});
      maximum_state =
          std::max({maximum_state, std::abs(linear[channel].z1), std::abs(linear[channel].z2)});
    }
    if (engine == "contour")
      for (const auto& state : eq_state)
        maximum_state = std::max({maximum_state, std::abs(state.z1), std::abs(state.z2)});
    if (!output.write(std::span(y).first(c.channels)) || !ref.write(std::span(r).first(c.channels)))
      return false;
    if (n >= begin && (!precise.write(std::span(u).first(c.channels)) ||
                       !gain.write(std::span(g).first(c.channels))))
      return false;
  }
  std::fprintf(metadata.p, "\"fault\":%s,\"failed_at\":%zu,\"max_state\":%.17g}\n",
               failed ? "\"processing\"" : "null", failed_at, maximum_state);
  const bool ok = !std::ferror(metadata.p);
  const bool closed = input.close() & output.close() & precise.close() & gain.close() &
                      ref.close() & metadata.close();
  return ok && closed;
}
bool integer(const char* s, std::size_t& value) {
  const auto end = s + std::char_traits<char>::length(s);
  const auto r = std::from_chars(s, end, value);
  return r.ec == std::errc{} && r.ptr == end;
}
} // namespace
int main(int argc, char** argv) {
  if (argc < 2 || argc > 6)
    return 2;
  const auto all = cases();
  std::size_t first = 0, last = all.size(), limit = std::numeric_limits<std::size_t>::max();
  bool settled = false, freeze = false;
  unsigned positional = 0;
  for (int at = 2; at < argc; ++at) {
    const std::string_view arg(argv[at]);
    if (arg == "--settled") {
      if (settled)
        return 2;
      settled = true;
    } else if (arg == "--freeze") {
      if (freeze)
        return 2;
      freeze = true;
    } else if (positional++ == 0) {
      if (!integer(argv[at], first) || first >= all.size())
        return 2;
      last = first + 1;
    } else if (positional == 2) {
      if (!integer(argv[at], limit) || limit == 0)
        return 2;
    } else
      return 2;
  }
  const std::filesystem::path directory = argv[1];
  std::filesystem::create_directories(directory);
  for (std::size_t i = first; i < last; ++i)
    if (!run(all[i], i, directory, limit, settled, freeze))
      return 1;
  std::printf("exported %zu deterministic artifact cases\n", last - first);
}
