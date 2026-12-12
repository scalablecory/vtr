// Hosted artifact driver. Numeric cases are deterministic code, not a new input format.
// tools/probe.py tools/audio-artifacts/export.cpp OUTPUT_DIRECTORY [CASE_INDEX [MAX_FRAMES]]
#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <limits>
#include <optional>
#include <string>
#include <vector>
#include <vtr/contour/dynamics.hpp>

namespace {
constexpr double pi = 3.14159265358979323846;
struct spec {
  double rate = 48000, frequency = 120, q = .7, level = .2, amount = 1, punch = .75;
  double fast = .02, body = .12, engage = .03, recover = .12, rise = .005, fall = .03;
  double threshold = -24, knee = 6, range = 6, ratio = 3;
  unsigned channels = 1, stages = 1, variant = 0;
  const char* signal = "tone";
  const char* engine = "band";
  const char* event = "none";
  const char* group = "linked";
};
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
std::vector<spec> cases() {
  std::vector<spec> out;
  for (double rate : {10000., 11111.25, 44100., 48000., 96000., 192000.}) {
    for (const char* engine : {"identity", "linear", "clip"}) {
      spec c;
      c.rate = rate;
      c.engine = engine;
      c.level = std::string(engine) == "clip" ? 1.5 : .2;
      out.push_back(c);
    }
    for (double fraction : {.003, .03, .2, .45})
      for (double q : {.3, .7, 4.})
        for (double level : {.02, .2, .8})
          for (const char* signal : {"tone", "two_tone"}) {
            spec c;
            c.rate = rate;
            c.frequency = rate * fraction;
            c.q = q;
            c.level = level;
            c.signal = signal;
            out.push_back(c);
          }
    for (const char* event : {"ramp", "reenable", "silence", "level", "bursts"})
      for (unsigned variant = 0; variant < 3; ++variant) {
        spec c;
        c.rate = rate;
        c.frequency = 120;
        c.channels = variant == 0 ? 1 : 2;
        c.variant = variant;
        c.event = event;
        c.level = .7;
        c.amount = .8;
        out.push_back(c);
      }
    for (unsigned i = 0; i < 24; ++i) {
      spec c;
      c.rate = rate;
      // A fixed integer sequence spreads deterministic stress cases across the surface.
      const unsigned k = (i * 73 + 19) % 257;
      c.frequency = rate * (i % 3 == 0 ? .49 : (i % 3 == 1 ? .001 : .08));
      c.q = i % 4 == 0 ? 32 : (i % 4 == 1 ? .1 : (i % 4 == 2 ? 1 : 8));
      c.fast = i % 2 ? .005 : .000001;
      c.body = i % 2 ? .12 : .000002;
      c.engage = i % 3 ? .03 : .000001;
      c.recover = i % 3 ? .12 : .000002;
      c.rise = i % 2 ? .005 : .000001;
      c.fall = i % 2 ? .03 : .000002;
      c.threshold = -36. + (k % 4) * 6;
      c.range = i % 2 ? 6 : 24;
      c.knee = i % 3 ? 6 : 0;
      c.ratio = i % 4 ? 3 : 20;
      c.level = .05 + .8 * (k / 256.);
      c.signal = i % 2 ? "tone" : "two_tone";
      c.channels = i % 3 == 0 ? 4 : 2;
      c.group = i % 3 == 0 ? "independent" : "linked";
      c.variant = i % 3;
      c.stages = i % 5 == 0 ? 2 : 1;
      c.engine = i % 7 == 0 ? "contour" : "band";
      out.push_back(c);
    }
  }
  for (double rate : {10000., 11111.25, 44100., 48000., 96000., 192000.})
    for (const char* shape : {"impulse", "step", "sweep", "noise"})
      for (unsigned variant = 0; variant < 2; ++variant) {
        spec c;
        c.rate = rate;
        c.signal = shape;
        c.event = "stimulus";
        c.variant = variant;
        c.channels = 2;
        c.engine = "contour";
        c.stages = variant + 1;
        c.level = variant ? 1.5 : .7;
        c.q = variant ? 8 : .7;
        c.punch = variant ? 0 : 1;
        out.push_back(c);
      }
  return out;
}
bool run(const spec& c, std::size_t index, const std::filesystem::path& directory,
         std::size_t limit) {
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
  const auto begin = temporal ? 0 : static_cast<std::size_t>(c.rate * 1.5);
  const auto full = temporal ? static_cast<std::size_t>(c.rate * 1.5) : begin + window;
  const auto total = std::min(full, limit);
  const auto count = total > begin ? total - begin : 0;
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
  auto plan = audio_dynamics::prepare(c.rate, cfg);
  const auto co = filter_design::peaking(c.rate, c.frequency, c.q, 6);
  auto eq = contour::prepare(c.rate);
  const bool ready = plan && co && eq;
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
  if (argc < 2 || argc > 4)
    return 2;
  const auto all = cases();
  std::size_t first = 0, last = all.size(), limit = std::numeric_limits<std::size_t>::max();
  if (argc >= 3) {
    if (!integer(argv[2], first) || first >= all.size())
      return 2;
    last = first + 1;
  }
  if (argc == 4 && (!integer(argv[3], limit) || limit == 0))
    return 2;
  const std::filesystem::path directory = argv[1];
  std::filesystem::create_directories(directory);
  for (std::size_t i = first; i < last; ++i)
    if (!run(all[i], i, directory, limit))
      return 1;
  std::printf("exported %zu deterministic artifact cases\n", last - first);
}
