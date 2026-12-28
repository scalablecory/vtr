// A sound card and a device with a known answer, for the measuring kit:
//
//   simulate test.wav recording.wav [bass=0.8] [treble=0] [moving=0.5] [volume=-3] [allpass=80]
//            [follow=0.3,-30,20,300] [clip=-8] [bend=0.001] [noise=-80] [hum=-70]
//            [play=44100] [record=44100] [ppm=50] [begin=2] [late=5] [end=30] [swap] [mono]
//            [bits=16] [card_noise=-80] [card_bend=0.001] [wander=0.3] [input=0] [card_clip=-3]
//            [windows=follow|gate] [skip=480] [truth=FILE]
//
// The device works at 192 kHz, so that what it distorts folds back no more than in an analog one.
// follow: dB of gain lost for each dB above a level (dB, of the device's own output), and its two
// times in ms. All levels are dB under a full-scale tone. The truth goes to FILE and to the screen.
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <random>
#include <span>
#include <string>
#include <vector>
#include <vtr/audio/chain.hpp>
#include <vtr/contour/model.hpp>
#include <vtr/contour/moving.hpp>
#include <vtr/signal_resample/resampler.hpp>
#include <vtr/wav/file.hpp>

#include "../between.hpp"
#include "../score.hpp"

namespace {
using kit::db, kit::from_db, kit::pi;
constexpr double inside = 192000;

std::vector<float> at_rate(const std::vector<float>& x, double from, double to) {
  if (from == to)
    return x;
  vtr::signal_resample::resampler<2> converter(from, to, 2);
  std::vector<float> out(converter.length(x.size() / 2) * 2);
  const auto done = converter.process(x, out);
  converter.end(std::span(out).subspan(done.given * 2));
  return out;
}
struct one_section {
  double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, s1 = 0, s2 = 0;
  double operator()(double x) {
    const double y = b0 * x + s1;
    s1 = b1 * x - a1 * y + s2;
    s2 = b2 * x - a2 * y;
    return y;
  }
  [[nodiscard]] std::complex<double> at(double hz) const {
    const auto z = std::polar(1., -2 * pi * hz / inside);
    return (b0 + z * (b1 + z * b2)) / (1. + z * (a1 + z * a2));
  }
};
// Turns the gain down as its own output gets louder.
struct follower {
  double slope = 0, above = 0, rise = 1, fall = 1, power = 0, gain_db = 0;
  double next(double x) {
    const double now = 2 * x * x;
    power += (now - power) * (now > power ? rise : fall);
    gain_db = -slope * std::max(0., 10 * std::log10(power + 1e-20) - above);
    return from_db(gain_db);
  }
};
std::vector<double> numbers(const std::string& text) {
  std::vector<double> out;
  for (const char* at = text.c_str(); *at;) {
    char* end = nullptr;
    out.push_back(std::strtod(at, &end));
    at = *end == ',' ? end + 1 : end;
    if (end == at && *at)
      break;
  }
  return out;
}
follower follow(const std::string& text) {
  const auto v = numbers(text);
  return {.slope = v.at(0),
          .above = v.at(1),
          .rise = 1 - std::exp(-1000 / (v.at(2) * inside)),
          .fall = 1 - std::exp(-1000 / (v.at(3) * inside))};
}
// What the kit should find of a follower whose gain, in dB once a millisecond, was `gains`.
void tell_gains(const kit::score& what, const std::vector<float>& gains) {
  const auto mean = [&](double from, double to) {
    double sum = 0;
    for (auto i = std::size_t(from * 1000); i < std::size_t(to * 1000); ++i)
      sum += gains[i];
    return sum / (std::floor(to * 1000) - std::floor(from * 1000));
  };
  for (const auto& p : what.pieces) {
    if (p.what == kit::part::sweep && p.level == -18)
      std::printf("  truth: gain at the sweep's bass %.2f dB, at 1 kHz %.2f dB\n",
                  mean(p.start + 2.3, p.start + 2.4), mean(p.start + 5.95, p.start + 6));
    if (p.what == kit::part::stairs)
      std::printf("  truth: %.0f Hz moves by %.2f dB from -36 to -6 dB\n", p.hz,
                  mean(p.start + p.seconds - 0.5, p.start + p.seconds - 0.05) -
                      mean(p.start + 2 * kit::stair_seconds + 0.24,
                           p.start + 3 * kit::stair_seconds - 0.01));
    if (p.what == kit::part::jump) {
      const double before = mean(p.start + 1.4, p.start + 1.9),
                   during = mean(p.start + 3.4, p.start + 3.9),
                   after = mean(p.start + 6.3, p.start + 6.8);
      const auto until = [&](double from, double a, double b) {
        for (auto i = std::size_t((p.start + from) * 1000);; ++i)
          if ((gains[i] - a) / (b - a) >= 0.632)
            return double(i) - (p.start + from) * 1000;
      };
      std::printf("  truth: a jump at %.0f Hz moves it by %.2f dB in %.0f ms, and back by %.2f "
                  "in %.0f ms\n",
                  p.hz, during - before, until(2, before, during), after - during,
                  until(4, during, after));
    }
  }
}
} // namespace

int main(int count, char** words) {
  std::map<std::string, std::string> how;
  for (int i = 3; i < count; ++i) {
    const std::string word = words[i];
    const auto split = word.find('=');
    how[word.substr(0, split)] = split == std::string::npos ? "1" : word.substr(split + 1);
  }
  const auto is = [&](const char* name) { return how.contains(name); };
  const auto number = [&](const char* name, double other) {
    return is(name) ? std::strtod(how[name].c_str(), nullptr) : other;
  };
  auto file = vtr::wav::load(words[1]);
  if (!file || file->channels != 2)
    return 1;
  const kit::score what(kit::score::song_in(file->frames()));
  auto x = file->samples;
  if (is("play")) // Windows makes the device's rate of it, and the device plays that
    x = at_rate(at_rate(x, kit::rate, number("play", 0)), number("play", 0), inside);
  else
    x = at_rate(x, kit::rate, inside);

  std::vector<one_section> filter;
  if (is("bass") || is("treble")) {
    const auto made = vtr::contour::prepare(inside, {number("bass", 0), number("treble", 0)});
    for (const auto& s : *made)
      filter.push_back({s.b0, s.b1, s.b2, s.a1, s.a2});
  }
  if (is("allpass")) { // first order: a quarter turn at that pitch
    const double t = std::tan(pi * number("allpass", 0) / inside), c = (t - 1) / (t + 1);
    filter.push_back({c, 1, 0, c, 0});
  }
  if (is("moving")) {
    vtr::audio::chain effect{
        vtr::audio_sample::stereo(inside),
        vtr::contour::moving{.bass = number("bass", 0.8), .movement = number("moving", 0)}};
    filter.clear();
    effect.process(x);
  }
  follower level = is("follow") ? follow(how["follow"]) : follower{};
  follower windows =
      is("windows") && how["windows"] != "gate" ? follow("0.6,-30,30,400") : follower{};
  const double volume = from_db(number("volume", 0)), top = from_db(number("clip", 300));
  const double bend = number("bend", 0), card_top = from_db(number("card_clip", 0));
  std::mt19937_64 random(static_cast<std::uint64_t>(number("seed", 1)));
  std::normal_distribution<double> hiss;
  const double noise =
      is("noise") ? from_db(number("noise", 0)) / std::sqrt(2) * std::sqrt(inside / 40000) : 0;
  const double hum = is("hum") ? from_db(number("hum", 0)) : 0;
  std::array<std::vector<one_section>, 2> filters{filter, filter};
  // The card: a capacitor at its input, noise 100 dB down, and a little distortion.
  const double input = from_db(number("input", 0)); // the level of the card's input
  const double card_bend = number("card_bend", 0);
  const double card_noise =
      from_db(number("card_noise", -100)) / std::sqrt(2) * std::sqrt(inside / 40000);
  std::array<double, 2> low{};
  const double leak = 1 - std::exp(-2 * pi * 3 / inside);
  std::vector<float> gains; // of the follower, every 1 ms
  for (std::size_t i = 0; i < x.size() / 2; ++i) {
    std::array<double, 2> y{x[2 * i], x[2 * i + 1]};
    for (std::size_t c = 0; c < 2; ++c)
      for (auto& each : filters[c])
        y[c] = each(y[c]);
    const double gain =
        level.slope > 0 ? level.next(std::fabs(y[0]) > std::fabs(y[1]) ? y[0] : y[1]) : 1;
    if (i % 192 == 0)
      gains.push_back(static_cast<float>(level.gain_db));
    const double t = static_cast<double>(i) / inside;
    const double buzz = hum * (std::sin(2 * pi * 60 * t) + 0.3 * std::sin(2 * pi * 180 * t));
    double both = 0;
    for (std::size_t c = 0; c < 2; ++c) {
      double v = y[c] * gain * volume;
      v = std::clamp(v + bend * v * v, -top, top);
      v += noise * hiss(random) + buzz;
      low[c] += leak * (v - low[c]);
      v -= low[c];
      v *= input;
      v += 2e-5 * v * v * v + card_bend * v * v + card_noise * hiss(random);
      y[c] = std::clamp(v, -card_top, card_top);
      both += y[c] / 2;
    }
    if (windows.slope > 0) {
      const double g = windows.next(y[0]);
      y[0] *= g, y[1] *= g;
    }
    if (is("mono"))
      y = {both, both};
    if (is("swap"))
      std::swap(y[0], y[1]);
    x[2 * i] = static_cast<float>(y[0]);
    x[2 * i + 1] = static_cast<float>(y[1]);
  }
  if (is("windows") && how["windows"] == "gate") {
    std::array<double, 2> size{};
    for (std::size_t i = 0; i < x.size(); ++i) {
      double& now = size[i % 2];
      now = std::max(now * std::exp(-1 / (0.05 * inside)), std::fabs(double(x[i])));
      if (now < 1e-4)
        x[i] = 0;
    }
  }
  vtr::wav::sound out;
  out.channels = 2;
  out.rate = number("record", kit::rate);
  out.samples =
      at_rate(x, inside, out.rate * (1 + number("ppm", 0) * 1e-6)); // a fast clock counts more
  if (is("wander")) { // so many frames ahead and behind, back and forth once in 40 s
    const kit::between reader;
    std::array<kit::signal, 2> side;
    for (std::size_t i = 0; i < out.samples.size(); ++i)
      side[i % 2].push_back(out.samples[i]);
    for (std::size_t i = 0; i < out.samples.size(); ++i) {
      const double n = static_cast<double>(i / 2);
      out.samples[i] = static_cast<float>(
          reader.at(side[i % 2], n + number("wander", 0) * std::sin(2 * pi * n / (40 * out.rate))));
    }
  }
  if (is("begin"))
    out.samples.insert(out.samples.begin(), 2 * std::size_t(number("begin", 0) * out.rate + 0.37),
                       0.f);
  if (is("end"))
    out.samples.resize(2 * std::size_t(number("end", 0) * out.rate));
  if (is("late"))
    out.samples.erase(out.samples.begin(),
                      out.samples.begin() + 2 * std::ptrdiff_t(number("late", 0) * out.rate));
  if (is("skip")) {
    const auto at = out.samples.begin() + 2 * std::ptrdiff_t(27 * out.rate);
    out.samples.erase(at, at + 2 * std::ptrdiff_t(number("skip", 0)));
  }
  if (!vtr::wav::save(words[2], out,
                      {.format = number("bits", 24) == 16 ? vtr::wav::pcm16 : vtr::wav::pcm24}))
    return 1;

  if (level.slope > 0)
    tell_gains(what, gains);
  if (is("truth")) {
    std::FILE* truth = std::fopen(how["truth"].c_str(), "w");
    const auto h = [&](double hz) {
      std::complex<double> all = 1;
      for (const auto& each : filter)
        all *= each.at(hz);
      return all;
    };
    for (double i = -132; i <= 104; ++i) {
      const double hz = 1000 * std::exp2(i / 24);
      std::fprintf(truth, "%.3f,%.5f,%.3f\n", hz, db(std::abs(h(hz)) / std::abs(h(1000))),
                   std::arg(h(hz)) * 180 / pi);
    }
    std::fclose(truth);
  }
}
