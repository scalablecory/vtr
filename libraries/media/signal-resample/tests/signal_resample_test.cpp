// The resampler: against the filter's own formula, by what it leaves beside a tone, and by how
// many frames it takes and gives.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <numbers>
#include <optional>
#include <span>
#include <vector>
#include <vtr/signal_resample/resampler.hpp>
#include <vtr/testing/error_texts.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr::signal_resample;

namespace {
// How many frames of each pair of rates are held against the formula. An emulator
// (CMakeLists.txt) works out `long double` in software, and would take over a minute.
#ifdef SIGNAL_RESAMPLE_TESTS_EMULATED
constexpr std::size_t formula_frames = 12;
#else
constexpr std::size_t formula_frames = 60;
#endif

struct pair {
  double from, to;
};
constexpr std::array<pair, 10> pairs{{{44100, 48000},
                                      {48000, 44100},
                                      {48000, 96000},
                                      {96000, 48000},
                                      {192000, 44100},
                                      {8000, 48000},
                                      {48000, 8000},
                                      {44100, 47999},
                                      {250, 64000},
                                      {192000, 10000}}};

std::vector<float> tone(double turns_a_frame, std::size_t frames) {
  std::vector<float> made(frames);
  for (std::size_t i = 0; i < frames; ++i)
    made[i] =
        static_cast<float>(std::sin(2 * std::numbers::pi * turns_a_frame * static_cast<double>(i)));
  return made;
}
// Samples of all sizes from -1 to 1 that repeat nowhere.
std::vector<float> noise(std::size_t samples) {
  std::vector<float> made(samples);
  std::uint32_t bits = 12345;
  for (float& sample : made) {
    bits = bits * 1664525 + 1013904223;
    sample = static_cast<float>(static_cast<std::int32_t>(bits)) / 0x1p31f;
  }
  return made;
}
// A whole signal, `piece` frames at a time into blocks of `room`.
template <unsigned Channels = 1>
std::vector<float> convert(std::span<const float> in, pair rates, std::size_t piece = 512,
                           std::size_t room = 512) {
  resampler<Channels> made(rates.from, rates.to);
  std::vector<float> all, out(room * Channels);
  const auto keep = [&](std::size_t frames) {
    all.insert(all.end(), out.begin(),
               out.begin() + static_cast<std::ptrdiff_t>(frames * Channels));
  };
  while (!in.empty()) {
    const auto done = made.process(in.first(std::min(in.size(), piece * Channels)), out);
    in = in.subspan(done.taken * Channels);
    keep(done.given);
  }
  while (const auto given = made.end(out))
    keep(given);
  return all;
}

long double bessel(long double x) {
  long double sum = 1, term = 1;
  for (int k = 1; term > 1e-22L * sum; ++k) {
    term *= x / 2 / k * (x / 2 / k);
    sum += term;
  }
  return sum;
}
// The filter as detail/filter.hpp describes it, at any place.
long double filter(long double x) {
  constexpr long double cut = 1 - 0.0414L, beta = 14.6L, pi = std::numbers::pi_v<long double>;
  const long double part = x / 112;
  if (part <= -1 || part >= 1)
    return 0;
  const long double sinc = x == 0 ? cut : std::sin(pi * cut * x) / (pi * x);
  return sinc * bessel(beta * std::sqrt(1 - part * part)) / bessel(beta);
}

double decibels(double power) { return 10 * std::log10(power + 1e-40); }
// What is in the middle of `sound` beside a sine of `turns_a_frame`: its size, how far it is
// late, and the power of the rest against a sine that touches 1.
struct reading {
  double size, late, rest_db;
};
reading listen(std::span<const float> sound, double turns_a_frame, std::size_t edge) {
  const double step = 2 * std::numbers::pi * turns_a_frame;
  double ss = 0, sc = 0, cc = 0, ys = 0, yc = 0, rest = 0;
  for (std::size_t i = edge; i + edge < sound.size(); ++i) {
    const double s = std::sin(step * static_cast<double>(i)),
                 c = std::cos(step * static_cast<double>(i));
    ss += s * s;
    sc += s * c;
    cc += c * c;
    ys += s * static_cast<double>(sound[i]);
    yc += c * static_cast<double>(sound[i]);
  }
  const double all = ss * cc - sc * sc, a = (ys * cc - yc * sc) / all,
               b = (yc * ss - ys * sc) / all;
  for (std::size_t i = edge; i + edge < sound.size(); ++i) {
    const double error = static_cast<double>(sound[i]) -
                         a * std::sin(step * static_cast<double>(i)) -
                         b * std::cos(step * static_cast<double>(i));
    rest += error * error;
  }
  return {std::hypot(a, b), b, decibels(2 * rest / static_cast<double>(sound.size() - 2 * edge))};
}
} // namespace

TEST_CASE("resampler: each frame is the sum that the filter's formula says") {
  const auto in = noise(1500);
  for (const pair rates : {pair{44100, 48000},
                           {48000, 44100},
                           {8000, 11025.5},
                           {48000, 16000},
                           {192000, 48000},
                           {48000, 96000},
                           {1000, 7919},
                           {7919, 1000}}) {
    const auto heard = convert(in, rates);
    const long double low = std::min(rates.from, rates.to), scale = low / rates.from;
    double worst = 0;
    for (std::size_t n = 0; n < heard.size(); n += 1 + heard.size() / formula_frames) {
      long double sum = 0;
      for (std::size_t i = 0; i < in.size(); ++i)
        sum +=
            static_cast<long double>(in[i]) * filter(static_cast<long double>(i) * scale -
                                                     static_cast<long double>(n) * low / rates.to);
      worst = std::max(worst,
                       std::fabs(static_cast<double>(heard[n]) - static_cast<double>(sum * scale)));
    }
    CHECK(worst < 4e-7);
    CHECK(worst > 0); // it is not compared with itself
  }
}
TEST_CASE("resampler: at a row of the table the weights are that row, as the curve has them") {
  namespace detail = vtr::signal_resample::detail;
  for (std::uint32_t row = 0; row < detail::places; ++row) {
    const double part = static_cast<double>(row) / detail::places;
    detail::filter_row room{}, beside{};
    const auto& there = detail::weights(part, room);
    const auto& near = detail::weights(part + 1e-9, beside);
    CHECK(&there != &room && &near == &beside); // no curve is worked out where none is needed
    float worst = 0;
    for (std::size_t i = 0; i < there.size(); ++i)
      worst = std::max(worst, std::fabs(there[i] - near[i]));
    CHECK(worst < 2e-7f);
  }
}

TEST_CASE("resampler: a tone stays as loud and as early as it was, with -130 dB beside it") {
  for (const pair rates : pairs) {
    const double low = std::min(rates.from, rates.to);
    const auto frames = static_cast<std::size_t>(4000 * rates.from / low);
    for (const double part : {0.01, 0.21, 0.4, 0.458}) {
      const auto heard = convert(tone(part * low / rates.from, frames), rates);
      const auto edge = static_cast<std::size_t>(113 * rates.to / low) + 1;
      const auto found = listen(heard, part * low / rates.to, edge);
      CHECK(std::fabs(20 * std::log10(found.size)) < 0.001);
      CHECK(std::fabs(found.late) < 1e-6);
      CHECK(found.rest_db < -130);
    }
  }
}
TEST_CASE("resampler: what the lower rate cannot hold is gone, to -130 dB") {
  for (const pair rates : pairs) {
    if (rates.to >= rates.from)
      continue;
    const auto frames = static_cast<std::size_t>(3000 * rates.from / rates.to);
    for (const double part : {0.5001, 0.52, 0.7, 1.3}) { // of the new rate
      if (part * rates.to > rates.from / 2)
        continue;
      const auto heard = convert(tone(part * rates.to / rates.from, frames), rates);
      double power = 0;
      for (std::size_t i = 113; i + 113 < heard.size(); ++i)
        power += static_cast<double>(heard[i]) * static_cast<double>(heard[i]);
      CHECK(decibels(2 * power / static_cast<double>(heard.size() - 226)) < -130);
    }
  }
}
TEST_CASE("resampler: a frame comes out for each time that lies in the signal") {
  for (const pair rates : pairs)
    for (const std::size_t frames : {0, 1, 2, 111, 112, 113, 1000}) {
      const auto heard = convert(noise(frames), rates, 100, 7);
      const auto wanted = static_cast<std::size_t>(
          std::ceil(static_cast<double>(frames) * rates.to / rates.from - 1e-9));
      CHECK_EQ(heard.size(), wanted);
      CHECK_EQ((resampler<1>(rates.from, rates.to).length(frames)), std::uint64_t{wanted});
    }
  // A day, without a frame too many or too few.
  CHECK_EQ((resampler<1>(44100, 48000).length(std::uint64_t{86400} * 44100)),
           std::uint64_t{86400} * 48000);
  CHECK_EQ((resampler<1>(1, 256).length(std::uint64_t{1} << 60)),
           std::numeric_limits<std::uint64_t>::max());
}
TEST_CASE("resampler: needed says exactly how many frames the next block takes") {
  const auto in = noise(60000);
  for (const pair rates : pairs) {
    resampler<1> made(rates.from, rates.to);
    std::size_t at = 0;
    for (const std::size_t block : {1, 1, 2, 3, 0, 480, 1, 64, 7, 100}) {
      std::vector<float> out(block);
      const auto wanted = static_cast<std::size_t>(made.needed(block));
      if (wanted > in.size() - at)
        break;
      if (wanted > 0) { // with one less, the block is not full
        auto other = made;
        std::vector<float> larger(block);
        CHECK(other.process(std::span(in).subspan(at, wanted - 1), larger).given < block);
      }
      const auto done = made.process(std::span(in).subspan(at, wanted), out);
      CHECK_EQ(done.taken, wanted);
      CHECK_EQ(done.given, block);
      at += wanted;
    }
    CHECK(at > 0);
  }
}
TEST_CASE("resampler: the same bits in blocks of any size") {
  const auto in = noise(std::size_t{2} * 1500);
  for (const pair rates : {pair{44100, 48000}, {48000, 44100}, {8000, 48000}, {96000, 10007}}) {
    const auto whole = convert<2>(in, rates, 1500, 20000);
    CHECK(whole.size() > 100);
    for (const auto& [piece, room] :
         {std::array<std::size_t, 2>{1, 1}, {1, 100}, {100, 1}, {223, 224}}) {
      const auto pieces = convert<2>(in, rates, piece, room);
      CHECK(pieces.size() == whole.size() &&
            std::memcmp(pieces.data(), whole.data(), whole.size() * sizeof(float)) == 0);
    }
  }
}
TEST_CASE("resampler: each channel is as it would be alone, also with room for more") {
  const auto left = noise(700);
  std::vector<float> both;
  for (std::size_t i = 0; i < left.size(); ++i)
    both.insert(both.end(), {left[i], 0.5f * left[left.size() - 1 - i]});
  for (const pair rates : {pair{44100, 48000}, {48000, 44100}}) {
    resampler<8> made(rates.from, rates.to, 2);
    std::vector<float> out(2000);
    const auto done = made.process(both, out);
    const auto alone = convert(left, rates);
    CHECK_EQ(done.taken, left.size());
    CHECK(done.given > 500);
    bool same = true;
    for (std::size_t i = 0; i < done.given; ++i)
      same = same && out[2 * i] == alone[i];
    CHECK(same);
  }
}
TEST_CASE("resampler: two rates that are the same give the signal itself, and at once") {
  const auto in = noise(500);
  CHECK(convert(in, {44100, 44100}, 3, 5) == in);
  resampler<1> made(44100, 44100);
  CHECK_EQ(made.window_seconds(), 0.0);
  CHECK_EQ(made.needed(480), std::uint64_t{480});
  CHECK(std::fabs(resampler<1>(44100, 48000).window_seconds() - 112 / 44100.0) < 1e-12);
  CHECK(std::fabs(resampler<1>(96000, 48000).window_seconds() - 112 / 48000.0) < 1e-12);
}
TEST_CASE("resampler: a sample that is no number is silence, and none comes out beyond float") {
  constexpr float nan = std::numeric_limits<float>::quiet_NaN(),
                  most = std::numeric_limits<float>::max(),
                  endless = std::numeric_limits<float>::infinity();
  for (const pair rates : {pair{44100, 48000}, {48000, 44100}, {48000, 48000}}) {
    auto broken = noise(600), mended = broken;
    broken[200] = nan;
    broken[201] = -endless;
    mended[200] = mended[201] = 0;
    CHECK(convert(broken, rates) == convert(mended, rates));
    resampler<1> made(rates.from, rates.to);
    std::vector<float> out(2000);
    made.process(broken, out);
    CHECK_EQ(made.replaced(), std::uint64_t{2});
  }
  // A square wave as high as `float` goes: between its samples the signal is higher.
  std::vector<float> square(1000);
  for (std::size_t i = 0; i < square.size(); ++i)
    square[i] = i / 50 % 2 ? -most : most;
  for (const pair rates : {pair{44100, 48000}, {48000, 44100}}) {
    const auto heard = convert(square, rates);
    CHECK(std::ranges::all_of(heard, [](float x) { return std::isfinite(x); }));
    CHECK(std::ranges::max(heard) == most && std::ranges::min(heard) == -most);
  }
}
TEST_CASE("resampler: after the end it is as new, and so it is after reset") {
  const auto in = noise(900);
  for (const pair rates : {pair{44100, 48000}, {48000, 44100}, {48000, 48000}}) {
    resampler<1> made(rates.from, rates.to);
    std::vector<float> first(3000), second(3000), third(3000), fourth(3000);
    const auto one = made.process(in, first).given;
    const auto rest = made.end(std::span(first).subspan(one));
    CHECK_EQ(made.end(first), std::size_t{0});
    CHECK_EQ(made.needed(480), resampler<1>(rates.from, rates.to).needed(480));
    CHECK_EQ(made.process(in, second).given, one);
    made.reset();
    CHECK_EQ(made.process(in, third).given, one);
    // An end that is not waited for: the next signal begins, and nothing of this one is in it.
    if (rest > 1)
      CHECK_EQ(made.end(std::span(fourth).first(1)), std::size_t{1});
    CHECK_EQ(made.process(in, fourth).given, one);
    CHECK(std::ranges::equal(std::span(first).first(one), std::span(second).first(one)));
    CHECK(std::ranges::equal(std::span(first).first(one), std::span(third).first(one)));
    CHECK(std::ranges::equal(std::span(first).first(one), std::span(fourth).first(one)));
    // There is no room, so nothing is over yet.
    CHECK_EQ(made.end({}), std::size_t{0});
    std::vector<float> last(3000);
    CHECK_EQ(made.end(last), rest);
  }
}
TEST_CASE("resampler: a callback may call process and end each time, wherever the signal ends") {
  for (const pair rates : {pair{44100, 48000}, {48000, 44100}, {44100, 44100}})
    for (std::size_t frames = 470; frames < 1000; frames += 1 + frames % 9) {
      const auto in = noise(frames), whole = convert(in, rates);
      resampler<1> made(rates.from, rates.to);
      std::span<const float> left(in);
      std::vector<float> all, block(96);
      for (int n = 0; n < 14; ++n) {
        const auto step = made.process(left, block);
        left = left.subspan(step.taken);
        const auto given = step.given + made.end(std::span(block).subspan(step.given));
        all.insert(all.end(), block.begin(), block.begin() + static_cast<std::ptrdiff_t>(given));
      }
      CHECK(all == whole);
    }
}
TEST_CASE("resampler: rates that cannot be are refused, by a value and by the constructor") {
  const double nan = std::numeric_limits<double>::quiet_NaN();
  CHECK(!refused(1, 256));
  CHECK(!refused(4e6, 4e6 / 256));
  CHECK(refused(1, 256.001) == std::optional(error::ratio));
  CHECK(refused(256.001, 1) == std::optional(error::ratio));
  CHECK(refused(0.999, 10) == std::optional(error::rate));
  CHECK(refused(48000, 4000000.1) == std::optional(error::rate));
  CHECK(refused(nan, 48000) == std::optional(error::rate));
  CHECK(refused(48000, nan) == std::optional(error::rate));
  CHECK_EQ(vtr::testing::error_text_fault(error::rate, error::channels), "");
  const auto thrown = [](double from, double to, unsigned channels) {
    try {
      const resampler<2> made(from, to, channels);
    } catch (const vtr::invalid_argument& no) {
      for (const error why : {error::rate, error::ratio, error::channels})
        if (no.is(why))
          return static_cast<int>(why);
    }
    return -1;
  };
  auto (*volatile made)(double, double, unsigned)->int = thrown;
  CHECK_EQ(made(44100, 48000, 2), -1);
  CHECK_EQ(made(0, 48000, 2), static_cast<int>(error::rate));
  CHECK_EQ(made(1, 48000, 2), static_cast<int>(error::ratio));
  CHECK_EQ(made(44100, 48000, 0), static_cast<int>(error::channels));
  CHECK_EQ(made(44100, 48000, 3), static_cast<int>(error::channels));
}
TEST_CASE("resampler: a block that ends inside a frame panics") {
  CHECK(vtr::testing::panics([] {
    resampler<2> made(44100, 48000);
    std::array<float, 3> in{};
    std::array<float, 4> out{};
    made.process(in, out);
  }));
  CHECK(vtr::testing::panics([] {
    resampler<2> made(44100, 48000);
    std::array<float, 4> in{};
    std::array<float, 3> out{};
    made.process(in, out);
  }));
  CHECK(vtr::testing::panics([] {
    resampler<2> made(44100, 48000);
    std::array<float, 3> out{};
    made.end(out);
  }));
}
TEST_CASE("resampler: all its memory is inside, and nothing in it throws") {
  CHECK(sizeof(resampler<1>) <= 2048);
  CHECK(sizeof(resampler<2>) <= 4096);
  resampler<1> made(44100, 48000);
  CHECK(noexcept(made.process({}, {})) && noexcept(made.end({})) && noexcept(made.needed(1)) &&
        noexcept(made.reset()));
}
