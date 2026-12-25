// What each effect does to a sound that is steady, and which settings it refuses.
#include "signals.hpp"
#include <array>
#include <limits>
#include <string>
#include <vtr/audio/chain.hpp>
#include <vtr/filter_design/named.hpp>
#include <vtr/filter_design/response.hpp>
#include <vtr/testing/error_texts.hpp>
#include <vtr/testing/testing.hpp>

namespace audio = vtr::audio;
namespace design = vtr::filter_design;
using namespace vtr::audio::literals;
using signals::level_db, signals::tone;

namespace {
constexpr double rate = 48000;
constexpr double infinity = std::numeric_limits<double>::infinity();
constexpr double not_a_number = std::numeric_limits<double>::quiet_NaN();

bool near(double value, double wanted, double off) { return std::fabs(value - wanted) <= off; }

// How much louder a tone comes out of an effect, once a second is over.
double change_db(auto effect, double hz, double size = 0.25) {
  audio::chain chain{audio::mono(rate), effect};
  auto sound = tone(rate, hz, size, 96000);
  chain.process(sound);
  return level_db(std::span(sound).last(48000), rate, hz) - 20 * std::log10(size);
}

// Whether `set` takes the setting where the effect runs already.
bool takes(auto good, auto how) {
  audio::chain chain{audio::mono(rate), good};
  return chain.set(how).has_value();
}
} // namespace

TEST_CASE("audio: each filter does to a tone what its name says") {
  CHECK(near(change_db(audio::low_pass(1_kHz), 1000), -3.01, 0.01));
  CHECK(near(change_db(audio::low_pass(1_kHz), 100), 0, 0.01));
  CHECK(change_db(audio::low_pass(1_kHz), 8000) < -36);
  CHECK(near(change_db(audio::high_pass(1_kHz), 1000), -3.01, 0.01));
  CHECK(change_db(audio::high_pass(1_kHz), 100) < -39);
  CHECK(near(change_db(audio::high_pass(1_kHz), 9000), 0, 0.01));
  CHECK(near(change_db(audio::band_pass(1_kHz, 2), 1000), 0, 0.01));
  CHECK(change_db(audio::band_pass(1_kHz, 2), 200) < -19);
  CHECK(change_db(audio::notch(1_kHz, 5), 1000) < -100);
  CHECK(near(change_db(audio::notch(1_kHz, 5), 2000), 0, 0.1));
  CHECK(near(change_db(audio::peak(1_kHz, 6_dB, 2), 1000), 6, 0.01));
  CHECK(near(change_db(audio::peak(1_kHz, 6_dB, 2), 50), 0, 0.01));
  CHECK(near(change_db(audio::low_shelf(1_kHz, -9_dB), 50), -9, 0.01));
  CHECK(near(change_db(audio::low_shelf(1_kHz, -9_dB), 1000), -4.5, 0.01));
  CHECK(near(change_db(audio::high_shelf(1_kHz, 9_dB), 15000), 9, 0.05));
  CHECK(near(change_db(audio::high_shelf(1_kHz, 9_dB), 50), 0, 0.01));
}

TEST_CASE("audio: an order of 4 and of 8 falls by 24 and by 48 dB in an octave") {
  CHECK(near(change_db(audio::high_pass<4>(200_Hz), 200), -3.01, 0.01));
  CHECK(near(change_db(audio::high_pass<4>(200_Hz), 100), -24.1, 0.1));
  CHECK(near(change_db(audio::low_pass<8>(200_Hz), 200), -3.01, 0.01));
  CHECK(near(change_db(audio::low_pass<8>(200_Hz), 400), -48.2, 0.2));
  // The designs are those of filter-design, section by section.
  const auto wanted = design::butterworth_low_pass<8>(rate, 200);
  REQUIRE(wanted);
  CHECK(near(change_db(audio::low_pass<8>(200_Hz), 300), design::response_db(*wanted, rate, 300),
             0.001));
}

TEST_CASE("audio: a gain is exact, and minus infinity is silence") {
  CHECK(near(change_db(audio::gain(-6_dB), 1000), -6, 1e-4));
  CHECK(near(change_db(audio::gain(20_dB), 1000), 20, 1e-4));
  audio::chain mute{audio::mono(rate), audio::gain(audio::decibels(-infinity))};
  auto sound = tone(rate, 440, 0.5, 100);
  CHECK_EQ(mute.process(sound), 0u);
  CHECK_EQ(signals::peak(sound), 0.0);
}

TEST_CASE("audio: a compressor keeps one decibel in ratio above its threshold") {
  // Without a knee: -20 dB goes in, 10 over the threshold, and a quarter of that stays.
  const audio::compressor hard{.threshold = -30_dB, .ratio = 4, .knee = 0_dB};
  CHECK(near(change_db(hard, 1000, 0.1), -7.5, 0.02));
  CHECK(near(change_db(hard, 1000, 0.01), 0, 1e-4)); // -40 dB is below
  // Full scale is 0 dB for a sine, whatever its average is.
  CHECK(near(change_db(hard, 1000, 1), -22.5, 0.02));
  // At the threshold itself, a knee of 12 dB has taken an eighth of slope times knee.
  const audio::compressor soft{.threshold = -20_dB, .ratio = 2, .knee = 12_dB};
  CHECK(near(change_db(soft, 1000, 0.1), -0.75, 0.01));
  CHECK(near(change_db(soft, 1000, 0.1 * std::pow(10, 0.3)), -3, 0.02)); // the knee's end
  const audio::compressor up{.threshold = -30_dB, .ratio = 4, .knee = 0_dB, .makeup = 5_dB};
  CHECK(near(change_db(up, 1000, 0.01), 5, 1e-4));
  CHECK(near(change_db(up, 1000, 0.1), -2.5, 0.02));
  // An infinite ratio keeps nothing of it.
  const audio::compressor wall{.threshold = -30_dB, .ratio = infinity, .knee = 0_dB};
  CHECK(near(change_db(wall, 1000, 1), -30, 0.05));
}

TEST_CASE("audio: a compressor gives every channel the gain of the loudest") {
  audio::chain chain{audio::stereo(rate),
                     audio::compressor{.threshold = -40_dB, .ratio = 10, .knee = 0_dB}};
  auto sound = tone(rate, 500, 0.5, 48000, 2);
  for (std::size_t i = 1; i < sound.size(); i += 2)
    sound[i] *= 0.125F;
  chain.process(sound);
  for (std::size_t i = 0; i < sound.size(); i += 2)
    REQUIRE(sound[i + 1] == sound[i] * 0.125F);
  CHECK(signals::peak(std::span(sound).last(9600)) < 0.02);
}

TEST_CASE("audio: attack and release are the times to 63 percent of the way") {
  audio::chain chain{audio::mono(rate), audio::compressor{.threshold = -40_dB,
                                                          .ratio = 2,
                                                          .knee = 0_dB,
                                                          .attack = audio::duration(0.05),
                                                          .release = audio::duration(0.2)}};
  // A constant stands for a tone here: its level is there with the first sample.
  const auto cut_after = [&](float level, std::size_t frames) {
    std::vector<float> sound(frames, level);
    chain.process(sound);
    return -20 * std::log10(static_cast<double>(sound.back() / level));
  };
  // From silence to 0 dB: 20 of the 40 dB go. After 50 ms it is 63.2 % of 20.
  CHECK(near(cut_after(1, 2400), 20 * (1 - std::exp(-1)), 0.01));
  CHECK(near(cut_after(1, 48000), 20, 0.01));
  // Back to -40 dB, where nothing is cut. The peak counts for one to two spans of 12.5 ms
  // more; here the span ends with sample 50400 = 84 * 600, and so 600 later it is gone.
  CHECK(near(cut_after(0.01F, 600), 20, 0.01));
  CHECK(near(cut_after(0.01F, 9600), 20 * std::exp(-1), 0.02));
}

TEST_CASE("audio: a compressor's gain stands still under a steady bass") {
  audio::chain chain{audio::mono(rate), audio::compressor{.threshold = -30_dB,
                                                          .ratio = 4,
                                                          .knee = 0_dB,
                                                          .attack = audio::duration(0),
                                                          .release = audio::duration(0.01)}};
  const auto before = tone(rate, 41, 0.5, 48000);
  auto after = before;
  chain.process(after);
  double least = 1, most = 0;
  for (std::size_t i = 24000; i < after.size(); ++i)
    if (std::fabs(before[i]) > 0.1F) {
      const double by = static_cast<double>(after[i]) / before[i];
      least = std::min(least, by);
      most = std::max(most, by);
    }
  CHECK(most < least * 1.001);
  CHECK(most < 0.2); // it does something
}

TEST_CASE("audio: a setting out of its range is refused at its edge") {
  const auto cut = audio::high_pass(80_Hz);
  CHECK(takes(cut, audio::high_pass(audio::hertz(23999))));
  CHECK(!takes(cut, audio::high_pass(24_kHz)));
  CHECK(!takes(cut, audio::high_pass(0_Hz)));
  CHECK(!takes(cut, audio::high_pass(audio::hertz(-1))));
  CHECK(!takes(cut, audio::high_pass(audio::hertz(not_a_number))));
  CHECK(!takes(cut, audio::high_pass(audio::hertz(infinity))));
  CHECK(takes(cut, audio::notch(50_Hz, 1000)));
  CHECK(!takes(cut, audio::notch(50_Hz, 1001)));
  CHECK(!takes(cut, audio::notch(50_Hz, 0)));
  CHECK(!takes(cut, audio::notch(50_Hz, not_a_number)));
  CHECK(takes(cut, audio::peak(50_Hz, -120_dB)));
  CHECK(!takes(cut, audio::peak(50_Hz, 121_dB)));
  CHECK(!takes(cut, audio::peak(50_Hz, audio::decibels(not_a_number))));
  CHECK(!takes(audio::high_pass<4>(80_Hz), audio::filter<2>{.kind = audio::shape::notch}));

  const audio::gain up(1_dB);
  CHECK(takes(up, audio::gain(120_dB)));
  CHECK(!takes(up, audio::gain(121_dB)));
  CHECK(!takes(up, audio::gain(audio::decibels(not_a_number))));

  const audio::compressor good{};
  CHECK(takes(good, audio::compressor{.threshold = -120_dB, .ratio = 1, .knee = 120_dB}));
  CHECK(!takes(good, audio::compressor{.threshold = -121_dB}));
  CHECK(!takes(good, audio::compressor{.ratio = 0.99}));
  CHECK(!takes(good, audio::compressor{.ratio = not_a_number}));
  CHECK(!takes(good, audio::compressor{.knee = audio::decibels(-0.1)}));
  CHECK(!takes(good, audio::compressor{.knee = 121_dB}));
  CHECK(!takes(good, audio::compressor{.makeup = 121_dB}));
  CHECK(takes(good, audio::compressor{.attack = audio::duration(60)}));
  CHECK(!takes(good, audio::compressor{.attack = audio::duration(61)}));
  CHECK(!takes(good, audio::compressor{.release = audio::duration(-0.001)}));
  CHECK(!takes(good, audio::compressor{.release = audio::duration(not_a_number)}));
}

TEST_CASE("audio: a refusal names the effect, its pitch and the sound's rate") {
  const audio::form phone{11025, 1};
  struct {
    audio::form at;
    audio::form form() const { return at; }
  } sound{phone};
  const auto text = [&](auto... effects) -> std::string {
    const auto made = audio::chain_for(sound, effects...);
    return made ? "made" : describe(made.error());
  };
  CHECK_EQ(text(audio::gain(1_dB), audio::high_shelf(8_kHz, 2_dB)),
           "the high shelf at 8000 Hz needs more than 16000 samples a second, and this sound has "
           "11025");
  CHECK_EQ(audio::chain_for(sound, audio::gain(1_dB), audio::notch(8_kHz)).error().place, 1u);
  CHECK_EQ(text(audio::low_pass(audio::hertz(6000.25))),
           "the low-pass at 6000.25 Hz needs more than 12000.5 samples a second, and this sound "
           "has 11025");
  CHECK_EQ(text(audio::notch(50_Hz, -1)),
           "the notch at 50 Hz has a setting that is out of its range");
  CHECK_EQ(text(audio::band_pass(0_Hz)), "the band-pass has a setting that is out of its range");
  CHECK_EQ(text(audio::gain(130_dB)), "the gain has a setting that is out of its range");
  CHECK_EQ(text(audio::compressor{.ratio = 0}),
           "the compressor has a setting that is out of its range");
  CHECK_EQ(text(audio::peak(audio::hertz(1e300), 1_dB)),
           "the peak at a great many Hz needs more than a great many samples a second, and this "
           "sound has 11025");
  sound.at.channels = 9;
  CHECK_EQ(text(), "this sound has 9 channels, and there is room for 8");
  sound.at.channels = 0;
  CHECK_EQ(text(), "this sound has no channels");
  sound.at = {0.5, 1};
  CHECK_EQ(text(), "a sound cannot have this sample rate");
}

TEST_CASE("audio: each error has a text of its own") {
  CHECK_EQ(vtr::testing::error_text_fault(audio::error::rate, audio::error::other_channels), "");
  CHECK_EQ(std::string(domain_of(audio::error::pitch).name), "audio");
}
