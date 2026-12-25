// Loudness against the EBU's test signals (Tech 3341, November 2023, table 1) and the tables
// of ITU-R BS.1770-6 (December 2026).
#include <array>
#include <cmath>
#include <complex>
#include <limits>
#include <numbers>
#include <vector>
#include <vtr/audio_meter/loudness.hpp>
#include <vtr/testing/testing.hpp>
using namespace vtr::audio_meter;

namespace {
struct tone {
  double seconds, dbfs; // the peak in each channel; minus infinity is silence
};
constexpr double none = -std::numeric_limits<double>::infinity();

// Tones of 1000 Hz one after the other, the same in both channels.
std::vector<float> tones(double rate, std::span<const tone> parts, double hz = 1000) {
  std::vector<float> made;
  double end = 0;
  for (const auto& [seconds, dbfs] : parts) {
    end += seconds;
    const double size = std::pow(10, dbfs / 20);
    while (static_cast<double>(made.size() / 2) < end * rate - 0.5) {
      const double at = static_cast<double>(made.size() / 2) / rate;
      const auto sample = static_cast<float>(size * std::sin(2 * std::numbers::pi * hz * at));
      made.insert(made.end(), {sample, sample});
    }
  }
  return made;
}
double integrated_of(double rate, std::span<const float> sound) {
  loudness heard(stereo(rate));
  heard.process(sound);
  const auto whole = heard.integrated();
  return whole ? whole->value : 0;
}
bool near(double value, double wanted, double by = 0.1) { return std::fabs(value - wanted) <= by; }

// The largest and the smallest reading, one for each hundredth of a second.
struct range {
  double least = 1000, most = -1000;
  void take(std::optional<lufs> now) {
    if (now) {
      least = std::min(least, now->value);
      most = std::max(most, now->value);
    }
  }
};
template <class Read>
range read_range(double rate, std::span<const float> sound, double after, Read&& read) {
  loudness heard(stereo(rate));
  range made;
  const auto step = static_cast<std::size_t>(rate / 100);
  for (std::size_t at = 0; at + step <= sound.size() / 2; at += step) {
    heard.process(sound.subspan(2 * at, 2 * step));
    if (static_cast<double>(at + step) >= after * rate - 0.5)
      made.take(read(heard));
  }
  return made;
}
constexpr auto momentary = [](const auto& heard) { return heard.momentary(); };
constexpr auto short_term = [](const auto& heard) { return heard.short_term(); };

// Under an emulator (CMakeLists.txt) `long double` is worked out by a program within a program,
// and the test takes two minutes. There the gates' reference is in `double`, whose rounding is
// far below the 0.005 dB asked for, and the EBU's moving signals begin at every fifth place.
#ifdef AUDIO_METER_TESTS_EMULATED
using exact = double;
constexpr int next_start = 5;
#else
using exact = long double;
constexpr int next_start = 1;
#endif

using quad = std::complex<long double>;
long double response_db(const detail::section& s, long double hz, long double rate) {
  const quad z = std::polar(1.0L, -2 * std::numbers::pi_v<long double> * hz / rate);
  const quad over = quad(s.b0) + quad(s.b1) * z + quad(s.b2) * z * z;
  const quad under = quad(1) + quad(s.a1) * z + quad(s.a2) * z * z;
  return 20 * std::log10(std::abs(over / under));
}
} // namespace

TEST_CASE("loudness: the EBU's signals 1 to 5 read what its table says, at two rates") {
  for (const double rate : {48000.0, 44100.0}) {
    const std::array first{tone{20, -23}}, second{tone{20, -33}};
    const std::array third{tone{10, -36}, tone{60, -23}, tone{10, -36}};
    const std::array fourth{tone{10, -72}, tone{10, -36}, tone{60, -23}, tone{10, -36},
                            tone{10, -72}};
    const std::array fifth{tone{20, -26}, tone{20.1, -20}, tone{20, -26}};
    CHECK(near(integrated_of(rate, tones(rate, first)), -23));
    CHECK(near(integrated_of(rate, tones(rate, second)), -33));
    CHECK(near(integrated_of(rate, tones(rate, third)), -23));
    CHECK(near(integrated_of(rate, tones(rate, fourth)), -23));
    CHECK(near(integrated_of(rate, tones(rate, fifth)), -23));
    const auto now = read_range(rate, tones(rate, first), 1, momentary);
    const auto slow = read_range(rate, tones(rate, first), 3, short_term);
    CHECK(near(now.least, -23) && near(now.most, -23));
    CHECK(near(slow.least, -23) && near(slow.most, -23));
  }
}

TEST_CASE("loudness: the EBU's signal 6 weighs the sides, and the bass effects do not count") {
  const std::array one{tone{20, 0}};
  const auto sine = tones(48000, one);
  const std::array<double, 6> dbfs{-28, -28, -24, 0, -30, -30};
  std::vector<float> sound;
  for (std::size_t i = 0; i < sine.size(); i += 2)
    for (const double level : dbfs)
      sound.push_back(static_cast<float>(sine[i] * std::pow(10, level / 20)));
  loudness heard(surround_5_1(48000));
  heard.process(sound);
  REQUIRE(heard.integrated());
  CHECK(near(heard.integrated()->value, -23));
  // The rear pair of 7.1 weighs 1, and the pair at the sides 1.41.
  const auto weights = surround_7_1(48000).weights;
  CHECK((weights == std::array<double, 8>{1, 1, 1, 0, 1, 1, 1.41, 1.41}));
}

TEST_CASE("loudness: the EBU's signals 9 and 12 stand still in the slow and the fast reading") {
  for (const double rate : {48000.0, 44100.0}) {
    std::vector<tone> ninth, twelfth;
    for (int i = 0; i < 5; ++i)
      ninth.insert(ninth.end(), {{1.34, -20}, {1.66, -30}});
    for (int i = 0; i < 25; ++i)
      twelfth.insert(twelfth.end(), {{0.18, -20}, {0.22, -30}});
    const auto slow = read_range(rate, tones(rate, ninth), 3, short_term);
    CHECK(near(slow.least, -23) && near(slow.most, -23));
    const auto now = read_range(rate, tones(rate, twelfth), 1, momentary);
    CHECK(near(now.least, -23) && near(now.most, -23));
  }
}

TEST_CASE("loudness: the EBU's signals 10, 11, 13 and 14 peak alike wherever they begin") {
  for (const double rate : {48000.0, 44100.0})
    for (int i = 0; i < 20; i += next_start) {
      const double late = i * 0.15, soon = i * 0.02, level = -38.0 + i;
      const std::array tenth{tone{late, none}, tone{3, -23}, tone{1, none}};
      const std::array eleventh{tone{late, none}, tone{3, level}, tone{3 - late, none}};
      const std::array thirteenth{tone{soon, none}, tone{0.4, -23}, tone{1, none}};
      const std::array fourteenth{tone{soon, none}, tone{0.4, level}, tone{0.4 - soon, none}};
      CHECK(near(read_range(rate, tones(rate, tenth), 0, short_term).most, -23));
      CHECK(near(read_range(rate, tones(rate, eleventh), 0, short_term).most, level));
      CHECK(near(read_range(rate, tones(rate, thirteenth), 0, momentary).most, -23));
      CHECK(near(read_range(rate, tones(rate, fourteenth), 0, momentary).most, level));
    }
}

TEST_CASE("loudness: one channel measures 3 dB less than the same sound in both") {
  const std::array one{tone{2, 0}};
  const auto both = tones(48000, one, 997);
  std::vector<float> left(both.size() / 2);
  for (std::size_t i = 0; i < left.size(); ++i)
    left[i] = both[2 * i];
  loudness heard(mono(48000));
  heard.process(left);
  REQUIRE(heard.integrated());
  CHECK(near(heard.integrated()->value, -3.01, 0.01)); // the standard's own example
  CHECK(near(integrated_of(48000, both), 0, 0.01));
}

TEST_CASE("weighting: at 48 kHz the filters are the standard's tables, by our formulas too") {
  const auto head = detail::head_at(48000), bass = detail::bass_at(48000);
  for (const auto& [ours, table] :
       {std::pair{head, detail::table_head}, std::pair{bass, detail::table_bass}}) {
    CHECK(near(ours.b0, table.b0, 1e-7) && near(ours.b1, table.b1, 1e-7));
    CHECK(near(ours.b2, table.b2, 1e-7) && near(ours.a1, table.a1, 1e-7));
    CHECK(near(ours.a2, table.a2, 1e-7));
  }
}

TEST_CASE("weighting: at 96 kHz it answers as the standard's tables 4 and 5 do") {
  const detail::section head{1.55978397166762, -2.92661847363708, 1.37813638333508,
                             -1.84454902516884, 0.855850906534456};
  const detail::section bass{1.00249278122733, -2.00498556245465, 1.00249278122733,
                             -1.99501752926450, 0.995023743619322};
  for (long double hz = 10; hz < 24000; hz *= 1.05L) {
    CHECK(std::fabs(response_db(detail::head_at(96000), hz, 96000) - response_db(head, hz, 96000)) <
          0.001L);
    CHECK(std::fabs(response_db(detail::bass_at(96000), hz, 96000) - response_db(bass, hz, 96000)) <
          0.001L);
  }
}

TEST_CASE("weighting: every rate hears each pitch as 48 kHz does") {
  const struct {
    double rate;
    long double within;
  } rates[]{{8000, 0.014L},    {11025, 0.007L},  {16000, 0.002L},  {22050, 0.0006L},
            {32000, 0.0002L},  {44100, 0.0001L}, {48001, 0.0001L}, {88200, 0.0001L},
            {176400, 0.0001L}, {192000, 0.0001L}};
  for (const auto& [rate, within] : rates) {
    const auto head = detail::head_at(rate), bass = detail::bass_at(rate);
    long double worst = 0;
    for (long double hz = 20; hz < 0.499L * rate && hz < 23000; hz *= 1.02L)
      worst = std::max(worst, std::fabs(response_db(head, hz, rate) + response_db(bass, hz, rate) -
                                        response_db(detail::table_head, hz, 48000) -
                                        response_db(detail::table_bass, hz, 48000)));
    CHECK(worst <= within);
    CHECK(head.a2 < 1 && std::fabs(head.a1) < 1 + head.a2); // it does not grow without end
  }
}

TEST_CASE("weighting: the low-pass at 96 kHz is the standard's table 6") {
  CHECK_EQ(detail::low_pass_half(96000), 150u);
  CHECK_EQ(detail::low_pass_half(48000), 0u);
  CHECK_EQ(detail::low_pass_half(192000), 300u);
  const struct {
    std::size_t tap; // counted from 1, the middle being 151
    double value;
  } table[]{{151, 5.00000000000000e-1},  {150, 3.18229014960283e-1}, {149, 1.94710583515101e-17},
            {148, -1.05860907860901e-1}, {146, 6.32587505127977e-2}, {126, 1.08513310080484e-2},
            {100, -3.16204634368037e-3}, {64, -4.44565919905215e-4}, {40, -7.06046993249286e-5},
            {20, -7.68362082670788e-6},  {4, -2.52003314532789e-7},  {2, 1.41447758042008e-7},
            {1, 1.62179710445287e-21}};
  for (const auto& [tap, value] : table)
    CHECK(near(detail::low_pass_tap(151 - tap, 150, 96000), value, 1e-15));
}

TEST_CASE("loudness: what is above 24 kHz does not count, at every higher rate") {
  const std::array loud{tone{1, 0}};
  // A full tone in both channels has the power 1.
  const auto high = static_cast<double>(-0.691L + response_db(detail::table_head, 20000, 48000) +
                                        response_db(detail::table_bass, 20000, 48000));
  for (const double rate : {88200.0, 96000.0, 176400.0, 192000.0}) {
    // Past the click of its beginning, a full tone at 26 kHz is below -70 LUFS.
    CHECK(read_range(rate, tones(rate, loud, 26000), 0.5, momentary).most < -70);
    CHECK(near(integrated_of(rate, tones(rate, loud, 20000)), high, 0.01));
  }
  CHECK(near(integrated_of(48000, tones(48000, loud, 20000)), high, 0.01));
}

TEST_CASE("loudness: above 48 kHz it is that of a program with each tap for each sample") {
  for (const double rate : {88200.0, 96000.0, 192000.0}) {
    const std::size_t half = detail::low_pass_half(rate);
    const auto frames = static_cast<std::size_t>(0.4 * rate + 0.5);
    std::vector<float> noise(half * 2 + frames); // silence, as far as the low-pass reaches
    std::uint32_t random = 1;
    for (std::size_t i = 2 * half; i < noise.size(); ++i) {
      random = random * 1664525 + 1013904223;
      noise[i] = static_cast<float>(random >> 8) / (1 << 23) - 1;
    }
    std::vector<double> taps(2 * half + 1);
    for (std::size_t i = 0; i < taps.size(); ++i)
      taps[i] = detail::low_pass_tap(i < half ? half - i : i - half, half, rate);
    const auto head = detail::head_at(rate), bass = detail::bass_at(rate);
    vtr::signal_filter::section_state in_head{}, in_bass{};
    double power = 0;
    for (std::size_t i = 0; i < frames; ++i) {
      double low = 0;
      for (std::size_t tap = 0; tap < taps.size(); ++tap)
        low += taps[tap] * static_cast<double>(noise[i + tap]);
      const auto one = vtr::signal_filter::evaluate(head, in_head, low);
      const auto two = vtr::signal_filter::evaluate(bass, in_bass, one.output);
      in_head = one.next;
      in_bass = two.next;
      power += two.output * two.output;
    }
    loudness heard(mono(rate));
    heard.process(std::span(noise).subspan(2 * half));
    REQUIRE(heard.momentary());
    const double wanted = -0.691 + 10 * std::log10(power / static_cast<double>(frames));
    CHECK(near(heard.momentary()->value, wanted, 1e-9));
  }
}

TEST_CASE("loudness: both gates are those of a program that keeps every block") {
  // Noise whose level wanders over 60 dB, so that blocks lie on both sides of both gates.
  std::vector<float> sound;
  std::uint32_t random = 1;
  for (int i = 0; i < 48000 * 60; ++i) {
    random = random * 1664525 + 1013904223;
    const double white = static_cast<double>(random >> 8) / (1 << 23) - 1;
    const double level = -45 + 30 * std::sin(i / 48000.0) + 10 * std::sin(i / 7000.0);
    const auto sample = static_cast<float>(white * std::pow(10, level / 20));
    sound.insert(sound.end(), {sample, sample * 0.5f});
  }
  // The reference: the filters in a wider type, and each block of 0.4 seconds.
  std::vector<exact> squares(sound.size() / 2);
  for (std::size_t channel = 0; channel < 2; ++channel) {
    exact x = 0, h1 = 0, h2 = 0, b1 = 0, b2 = 0;
    const auto &head = detail::table_head, &bass = detail::table_bass;
    for (std::size_t i = 0; i < squares.size(); ++i) {
      x = static_cast<exact>(sound[2 * i + channel]);
      const exact y = head.b0 * x + h1;
      h1 = head.b1 * x - head.a1 * y + h2;
      h2 = head.b2 * x - head.a2 * y;
      const exact z = bass.b0 * y + b1;
      b1 = bass.b1 * y - bass.a1 * z + b2;
      b2 = bass.b2 * y - bass.a2 * z;
      squares[i] += z * z;
    }
  }
  std::vector<long double> blocks;
  for (std::size_t from = 0; from + 19200 <= squares.size(); from += 4800) {
    exact sum = 0;
    for (std::size_t i = from; i < from + 19200; ++i)
      sum += squares[i];
    blocks.push_back(sum / 19200);
  }
  const auto lufs_of = [](long double power) { return -0.691L + 10 * std::log10(power); };
  const auto mean_above = [&](long double gate, std::size_t& left_out) {
    long double sum = 0;
    std::size_t count = 0;
    for (const auto block : blocks)
      if (lufs_of(block) > gate) {
        sum += block;
        ++count;
      }
    left_out = blocks.size() - count;
    return lufs_of(sum / static_cast<long double>(count));
  };
  std::size_t silent = 0, below = 0;
  const auto wanted = mean_above(mean_above(-70, silent) - 10, below);
  REQUIRE(silent > 20);         // the absolute gate takes some,
  REQUIRE(below > silent + 20); // the relative one more,
  REQUIRE(blocks.size() > below + 100);
  std::size_t ignored = 0;
  REQUIRE(std::fabs(wanted - mean_above(-70, ignored)) > 0.5L); // and that is heard
  CHECK(std::fabs(integrated_of(48000, sound) - wanted) < 0.005L);
}

TEST_CASE("loudness: there is no answer before enough was heard, or when it is too quiet") {
  loudness heard(stereo(48000));
  const std::array loud{tone{4, -20}};
  const auto sound = tones(48000, loud);
  const std::span<const float> all(sound);
  heard.process(all.first(2 * 19199));
  CHECK(!heard.momentary() && !heard.integrated() && !heard.short_term());
  heard.process(all.subspan(2 * 19199, 2));
  CHECK(heard.momentary() && heard.integrated() && !heard.short_term());
  heard.process(all.subspan(2 * 19200, 2 * (144000 - 19201)));
  CHECK(!heard.short_term());
  heard.process(all.subspan(2 * 143999, 2));
  CHECK(heard.short_term().has_value());

  heard.reset();
  CHECK(!heard.momentary() && !heard.integrated() && !heard.short_term());
  const std::vector<float> silence(2 * 48000);
  heard.process(silence);
  REQUIRE(heard.momentary());
  CHECK_EQ(heard.momentary()->value, quietest);
  CHECK(!heard.integrated());

  // -70 LUFS is the limit, and not above it.
  const std::array under{tone{1, -70.1}}, over{tone{1, -69.9}};
  loudness faint(stereo(48000));
  faint.process(tones(48000, under));
  CHECK(!faint.integrated());
  faint.reset();
  faint.process(tones(48000, over));
  REQUIRE(faint.integrated());
  CHECK(near(faint.integrated()->value, -69.9));
}

TEST_CASE("loudness: the same sound in any pieces gives the same bits") {
  for (const double rate : {48000.0, 22050.0, 11025.0, 96000.0}) {
    std::vector<tone> parts;
    for (int i = 0; i < 9; ++i)
      parts.push_back({0.37, -40.0 + 4 * i});
    const auto sound = tones(rate, parts, 440);
    loudness whole(stereo(rate));
    whole.process(sound);
    REQUIRE(whole.momentary() && whole.short_term() && whole.integrated());
    for (const std::size_t frames : {1u, 7u, 64u, 1000u}) {
      loudness pieces(stereo(rate));
      for (std::span<const float> left(sound); !left.empty();) {
        const auto piece = left.first(std::min(2 * frames, left.size()));
        pieces.process(piece);
        pieces.process({});
        left = left.subspan(piece.size());
      }
      CHECK(pieces.momentary() == whole.momentary());
      CHECK(pieces.short_term() == whole.short_term());
      CHECK(pieces.integrated() == whole.integrated());
    }
  }
}

TEST_CASE("loudness: a sample that is no number is silence, and counted") {
  const std::array part{tone{1, -20}};
  auto broken = tones(96000, part), silent = broken;
  std::size_t count = 0;
  for (std::size_t i = 5; i < broken.size(); i += 997) {
    broken[i] = i % 2 == 0 ? std::numeric_limits<float>::quiet_NaN()
                           : -std::numeric_limits<float>::infinity();
    silent[i] = 0;
    ++count;
  }
  loudness heard(stereo(96000)), wanted(stereo(96000));
  CHECK_EQ(heard.process(broken), count);
  CHECK_EQ(wanted.process(silent), 0u);
  REQUIRE(wanted.integrated());
  CHECK(heard.integrated() == wanted.integrated());
  // The largest samples there are leave a number.
  const std::vector<float> most(2 * 48000, std::numeric_limits<float>::max());
  heard.reset();
  CHECK_EQ(heard.process(most), 0u);
  REQUIRE(heard.integrated() && heard.momentary());
  CHECK(std::isfinite(heard.integrated()->value) && std::isfinite(heard.momentary()->value));
}

TEST_CASE("loudness: what it cannot measure is refused by name") {
  const auto refused = [](auto&& make, error why) {
    try {
      make();
    } catch (const vtr::invalid_argument& failure) {
      return failure.is(why);
    }
    return false;
  };
  const auto with = [&](double rate, unsigned channels, error why) {
    const auto told = loudness_refused({rate, channels});
    const auto value = loudness<8>::of({rate, channels});
    return refused([&] { loudness heard(layout<8>{rate, channels}); }, why) && told &&
           *told == why && !value && value.error() == why;
  };
  constexpr double nan = std::numeric_limits<double>::quiet_NaN();
  CHECK(with(7999, 2, error::invalid_rate) && with(192001, 2, error::invalid_rate));
  CHECK(with(nan, 2, error::invalid_rate));
  CHECK(with(48000, 0, error::invalid_channels) && with(48000, 3, error::unnamed_speakers));
  CHECK(refused([] { loudness heard(layout<1>{48000, 2}); }, error::too_many_channels));
  CHECK(refused([] { loudness<2, 48000> heard(stereo(48001)); }, error::invalid_rate));
  CHECK(refused([] { loudness heard(surround_5_1(7999)); }, error::invalid_rate));
  for (const double weight : {-0.1, nan, 101.0})
    CHECK(refused([&] { loudness heard(speakers<1>{48000, {weight}}); }, error::unnamed_speakers));
  for (const double rate : {8000.0, 192000.0})
    CHECK((loudness(stereo(rate)).form() == form{rate, 2}));
  CHECK((loudness(layout<8>{48000, 2}).form() == form{48000, 2}));
  const auto full = loudness<1>::of({48000, 2});
  REQUIRE(!full);
  CHECK(full.error() == error::too_many_channels);
  const auto fast = loudness<2, 48000>::of({48001, 2});
  REQUIRE(!fast);
  CHECK(fast.error() == error::invalid_rate);
}

TEST_CASE("loudness: the one that `of` gives measures as the constructor's does") {
  for (const double rate : {44100.0, 48000.0, 96000.0}) {
    loudness one(stereo(rate));
    auto two = loudness<2>::of({rate, 2});
    REQUIRE(two);
    CHECK((two->form() == form{rate, 2}));
    std::vector<float> sound(static_cast<std::size_t>(rate) * 2);
    for (std::size_t i = 0; i < sound.size(); ++i)
      sound[i] = i / 200 % 2 ? 0.5f : -0.25f;
    (void)one.process(sound);
    (void)two->process(sound);
    REQUIRE(one.integrated() && two->integrated());
    CHECK_EQ(one.integrated()->value, two->integrated()->value);
  }
}

TEST_CASE("loudness: its memory is what the header says, and less without the high rates") {
  using small = loudness<2, 48000>;
  CHECK(sizeof(loudness<2>) < 26.5 * 1024 && sizeof(small) < 20 * 1024);
  CHECK(sizeof(loudness<2>) - sizeof(small) > 7 * 1024);
  static_assert(noexcept(std::declval<small&>().process({})) &&
                noexcept(std::declval<small&>().integrated()) &&
                noexcept(std::declval<small&>().momentary()));
  // It measures the same.
  const std::array part{tone{1, -20}};
  const auto sound = tones(48000, part);
  small one(stereo(48000));
  one.process(sound);
  REQUIRE(one.integrated());
  CHECK_EQ(one.integrated()->value, integrated_of(48000, sound));
}
