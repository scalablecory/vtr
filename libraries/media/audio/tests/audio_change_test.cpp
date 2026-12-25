// A setting that changes while the sound goes on (decision 0247 item 13): it is heard within
// a known time, without a click, and nearly as if it had always been so.
#include "signals.hpp"
#include <utility>
#include <vector>
#include <vtr/audio/chain.hpp>
#include <vtr/testing/testing.hpp>

namespace audio = vtr::audio;
using namespace vtr::audio::literals;
using signals::tone;

namespace {
constexpr double rate = 48000;
constexpr std::size_t glide = 960; // 20 ms

// The largest difference, in decibels under the sound's peak, between a chain that is
// changed from `from` to `to` at frame `at` and one that was `to` all along, once the
// change is over; and the frame of the first sample that is not `from`'s any more.
struct outcome {
  double off_db;
  std::size_t heard, over;
};
template <class Filter>
outcome changed(Filter from, Filter to, std::span<const float> sound, std::size_t at) {
  audio::chain changes{audio::mono(rate), from}, old{audio::mono(rate), from},
      always{audio::mono(rate), to};
  std::vector<float> a(sound.begin(), sound.end()), b = a, c = a;
  changes.process(std::span(a).first(at));
  CHECK(changes.set(to));
  changes.process(std::span(a).subspan(at));
  old.process(b);
  always.process(c);
  outcome made{.off_db = 0, .heard = 0, .over = 0};
  while (made.heard < a.size() && a[made.heard] == b[made.heard])
    ++made.heard;
  made.over = made.heard + glide - 1; // the first heard frame is the first of the fade
  double off = 0;
  for (std::size_t i = made.over; i < a.size(); ++i)
    off = std::max(off, std::fabs(static_cast<double>(a[i]) - c[i]));
  made.off_db = 20 * std::log10(off / signals::peak(sound));
  return made;
}
} // namespace

TEST_CASE("audio: a changed filter is within a thousandth of one that always ran") {
  const std::size_t frames = 3 * 48000;
  const std::vector<std::vector<float>> sounds{
      tone(rate, 50, 0.5, frames),                                   // hum
      tone(rate, 30, 0.5, frames),                                   // basses
      tone(rate, 41, 0.5, frames), std::vector<float>(frames, 0.5F), // an offset
  };
  double worst = -1000;
  // From phases all over a wave of the sound.
  for (const auto& sound : sounds)
    for (const std::size_t at : {48000u, 48111u, 48333u, 48555u}) {
      const auto keep = [&](outcome one) {
        worst = std::max(worst, one.off_db);
        REQUIRE(one.off_db < -60);
      };
      keep(changed(audio::notch(60_Hz, 10), audio::notch(50_Hz, 10), sound, at));
      keep(changed(audio::notch(50_Hz, 5), audio::notch(50_Hz, 10), sound, at));
      keep(changed(audio::peak(1_kHz, 0_dB), audio::high_pass(20_Hz), sound, at));
      keep(changed(audio::high_pass<8>(60_Hz), audio::high_pass<8>(50_Hz), sound, at));
      keep(changed(audio::peak(60_Hz, 0_dB, 5), audio::peak(60_Hz, 12_dB, 5), sound, at));
      keep(changed(audio::low_shelf(200_Hz, 0_dB), audio::low_shelf(200_Hz, 12_dB), sound, at));
    }
  CHECK(worst > -80); // the bound is no larger than it has to be
}

TEST_CASE("audio: a new filter is heard after seven of its time constants, and not later") {
  const auto sound = tone(rate, 441, 0.5, 3 * 48000);
  // A high-pass at 100 Hz: 1/e in 108.0 samples. The first faded frame is the 757th.
  const auto quick = changed(audio::high_pass(50_Hz), audio::high_pass(100_Hz), sound, 48000);
  CHECK(quick.heard >= 48000 + 750 && quick.heard <= 48000 + 765);
  // A notch at 50 Hz with a q of 10: 3056 samples, so 21390 of them.
  const auto slow = changed(audio::notch(60_Hz, 10), audio::notch(50_Hz, 10), sound, 48000);
  CHECK(slow.heard >= 48000 + 21380 && slow.heard <= 48000 + 21400);
}

TEST_CASE("audio: a filter that needs an hour to settle is heard after ten seconds") {
  audio::chain chain{audio::mono(1000), audio::peak(100_Hz, 0_dB)};
  auto made = tone(1000, 5, 0.5, 11000);
  CHECK(chain.set(audio::notch(audio::hertz(0.01), 1000)));
  chain.process(made);
  // The old filter leaves the sound alone, and so does the new one: they differ by less than
  // can be heard, but the change itself is over.
  CHECK(chain.set(audio::peak(5_Hz, 20_dB, 0.5)));
  auto after = tone(1000, 5, 0.01, 2000);
  chain.process(after);
  CHECK(signals::peak(std::span(after).last(500)) > 0.09);
}

TEST_CASE("audio: a filter so wide that it never settles is heard after ten seconds too") {
  // Down to where rounding leaves no filter that is stable, which `set` refuses.
  int taken = 0;
  for (double q = 1e-6; q > 1e-20; q /= 1.1) {
    audio::chain chain{audio::mono(1000), audio::peak(100_Hz, 0_dB)};
    if (!chain.set(audio::notch(100_Hz, q)))
      continue;
    ++taken;
    std::vector<float> made(10100, 0.5F);
    chain.process(made);
    REQUIRE(made[9990] == 0.5F);
    REQUIRE(made[10050] < 0.45F); // of a constant so little is through by then
  }
  CHECK(taken > 10);
}

TEST_CASE("audio: a wish during a change waits, and the last one wins") {
  const auto sound = tone(rate, 1000, 0.1, 48000);
  audio::chain chain{audio::mono(rate), audio::peak(1_kHz, 0_dB)};
  auto made = sound;
  std::span<float> left(made);
  const auto go = [&](std::size_t frames) {
    const auto part = left.first(frames);
    left = left.subspan(frames);
    chain.process(part);
    return 20 * std::log10(signals::peak(part) / 0.1);
  };
  CHECK(chain.set(audio::peak(1_kHz, 6_dB)));
  go(100);
  CHECK(chain.set(audio::peak(1_kHz, -20_dB))); // never heard
  go(100);
  CHECK(chain.set(audio::peak(1_kHz, 12_dB)));
  // The first change goes on as if nobody had asked, 7 * 21.7 frames at a q of 0.7 and then
  // the fade; and the last one follows it.
  go(1000 - 200 + 100);
  CHECK(std::fabs(go(48) - 6) < 0.1);
  go(1300);
  CHECK(std::fabs(go(48) - 12) < 0.01);
  go(10000);
  CHECK(std::fabs(go(48) - 12) < 0.01);
}

TEST_CASE("audio: a wish that is taken back during a change is no change") {
  audio::chain chain{audio::mono(rate), audio::peak(1_kHz, 0_dB)},
      plain{audio::mono(rate), audio::peak(1_kHz, 0_dB)};
  const auto louder = audio::peak(1_kHz, 6_dB);
  CHECK(chain.set(louder));
  CHECK(plain.set(louder));
  auto a = tone(rate, 1000, 0.1, 100), b = a;
  chain.process(a);
  plain.process(b);
  CHECK(chain.set(audio::peak(1_kHz, -20_dB)));
  CHECK(chain.set(louder));
  a = b = tone(rate, 1000, 0.1, 48000);
  chain.process(a);
  plain.process(b);
  CHECK(a == b);
  // When the change is over, the setting that was there at first is a new one.
  CHECK(chain.set(audio::peak(1_kHz, 0_dB)));
  a = tone(rate, 1000, 0.1, 48000);
  chain.process(a);
  CHECK(std::fabs(signals::peak(std::span(a).last(480)) - 0.1) < 1e-6);
}

TEST_CASE("audio: a knob that is turned without a pause is heard all the time") {
  audio::chain chain{audio::mono(rate), audio::peak(1_kHz, 0_dB)};
  double db = 0;
  for (int n = 0; n < 1000; ++n) { // 0.02 dB more each millisecond
    db = 0.02 * n;
    CHECK(chain.set(audio::peak(1_kHz, audio::decibels(db))));
    auto block = tone(rate, 1000, 0.01, 48, 1, static_cast<std::size_t>(n) * 48);
    chain.process(block);
    if (n % 100 == 99) // 2 changes behind at most, of 1.1 dB together
      CHECK(20 * std::log10(signals::peak(block) / 0.01) > db - 1.2);
  }
}

TEST_CASE("audio: no change makes a step that the sound itself does not have") {
  const double hz = 200;
  const auto sound = tone(rate, hz, 0.25, 4 * 48000);
  audio::chain chain{audio::mono(rate), audio::peak(1_kHz, 0_dB), audio::gain(0_dB),
                     audio::compressor{.threshold = -120_dB, .ratio = 1}};
  auto made = sound;
  std::size_t n = 0;
  for (std::span<float> left(made); !left.empty(); ++n) {
    const auto part = left.first(std::min<std::size_t>(left.size(), 777));
    left = left.subspan(part.size());
    CHECK(chain.set(n % 2 ? audio::low_shelf(500_Hz, 6_dB) : audio::high_shelf(100_Hz, -20_dB)));
    CHECK(chain.set(audio::gain(n % 3 ? 0_dB : -20_dB)));
    CHECK(chain.set(audio::compressor{.threshold = -120_dB,
                                      .ratio = n % 5 ? 1. : 1.05,
                                      .attack = audio::duration(0),
                                      .release = audio::duration(0)}));
    chain.set_strength(n % 7 ? 1 : 0);
    chain.process(part);
  }
  // 6 dB louder is a step twice as large; a fade of 20 ms adds a five-hundredth of what it
  // goes through. A cut from 0.5 to 0.05 would be a step of 0.45.
  const double steady = signals::turn * hz / rate * 0.5;
  CHECK(signals::step(made) < steady + 4 * 0.5 / glide);
}

TEST_CASE("audio: a gain and a compressor's settings glide in 20 ms") {
  audio::chain chain{audio::mono(rate), audio::gain(0_dB)};
  std::vector<float> ones(3 * glide, 1);
  CHECK(chain.set(audio::gain(-20_dB)));
  chain.process(ones);
  CHECK(std::fabs(ones[0] - (1 - 0.9 / glide)) < 1e-6);
  CHECK(std::fabs(ones[glide / 2 - 1] - 0.55) < 1e-6);
  CHECK(ones[glide - 2] > 0.1F);
  CHECK(std::fabs(ones[glide - 1] - 0.1F) < 1e-7F);

  audio::chain other{audio::mono(rate), audio::compressor{.threshold = -120_dB,
                                                          .ratio = 1,
                                                          .knee = 0_dB,
                                                          .attack = audio::duration(0)}};
  ones.assign(3 * glide, 1);
  audio::compressor later{
      .threshold = -20_dB, .ratio = 2, .knee = 0_dB, .makeup = 4_dB, .attack = audio::duration(0)};
  CHECK(other.set(later));
  other.process(std::span(ones).first(glide / 2));
  const auto db = [&](std::size_t i) { return 20 * std::log10(static_cast<double>(ones[i])); };
  // From 0 dB to 4 - 10 dB, and half of the way in half of the time.
  CHECK(std::fabs(db(glide / 2 - 1) + 3) < 0.001);
  // What is set meanwhile waits until this change is over, and the last one wins.
  later.makeup = 30_dB;
  CHECK(other.set(later));
  later.makeup = 5_dB;
  CHECK(other.set(later));
  other.process(std::span(ones).subspan(glide / 2));
  CHECK(std::fabs(db(glide - 1) + 6) < 0.001);
  CHECK(std::fabs(db(glide + glide / 2 - 1) + 5.5) < 0.001);
  CHECK(std::fabs(db(3 * glide - 1) + 5) < 0.001);
}

TEST_CASE("audio: a compressor between two settings never cuts more than both") {
  audio::chain chain{audio::mono(rate), audio::compressor{.threshold = -120_dB,
                                                          .ratio = 1,
                                                          .knee = 0_dB,
                                                          .attack = audio::duration(0)}};
  std::vector<float> ones(3 * glide, 1);
  CHECK(chain.set(audio::compressor{
      .threshold = -20_dB, .ratio = 2, .knee = 0_dB, .attack = audio::duration(0)}));
  chain.process(ones);
  // From 0 dB to 10 less; a threshold of -70 with a ratio of 1.33 would cut 17.5.
  for (std::size_t i = 1; i < ones.size(); ++i)
    REQUIRE(ones[i] <= ones[i - 1]);
  CHECK(std::fabs(20 * std::log10(static_cast<double>(ones.back())) + 10) < 0.001);
}

TEST_CASE("audio: a refused setting changes nothing, and the old one is still asked for") {
  audio::chain chain{audio::mono(rate), audio::peak(1_kHz, 6_dB), audio::gain(-6_dB)},
      plain{audio::mono(rate), audio::peak(1_kHz, 6_dB), audio::gain(-6_dB)};
  const auto no = chain.set(audio::peak(24_kHz, 6_dB));
  REQUIRE(!no);
  CHECK(no.error() == audio::error::pitch);
  CHECK(!chain.set(audio::gain(200_dB)));
  CHECK(chain.set(audio::peak(1_kHz, 6_dB))); // the same: no change begins
  CHECK(chain.set(audio::gain(-6_dB)));
  auto a = tone(rate, 1000, 0.1, 4800), b = a;
  chain.process(a);
  plain.process(b);
  CHECK(a == b);
}

TEST_CASE("audio: with two effects of a type, a place names the one that changes") {
  audio::chain chain{audio::mono(rate), audio::peak(1_kHz, 0_dB), audio::gain(0_dB),
                     audio::gain(0_dB)};
  CHECK(chain.set<2>(audio::gain(-20_dB)));
  CHECK(chain.set<1>(audio::gain(-6_dB)));
  CHECK(chain.set<1>(audio::gain(6_dB)));
  std::vector<float> ones(2 * glide, 1);
  chain.process(ones);
  CHECK(std::fabs(20 * std::log10(static_cast<double>(ones.back())) + 14) < 1e-4);
}
