#include "../../tests/audio-model/reference.hpp"
#include "app.hpp"
#include "config.hpp"
#include <cmath>
#include <cstring>
#include <limits>
#include <vector>
#include <vtr/audio_process/serial.hpp>
#include <vtr/testing/testing.hpp>
struct memory_source {
  std::span<const std::byte> bytes;
  std::size_t maximum = 17;
  bool fail = false;
  std::size_t calls = 0;
  std::expected<std::size_t, int> read(std::span<std::byte> out) {
    REQUIRE(++calls <= 10000); // A broken retry fails rather than hanging.
    if (fail)
      return std::unexpected(1);
    const auto n = std::min({out.size(), bytes.size(), maximum});
    std::copy_n(bytes.begin(), n, out.begin());
    bytes = bytes.subspan(n);
    return n;
  }
};
struct memory_sink {
  std::vector<std::byte> bytes;
  std::size_t maximum = 13;
  bool fail = false, zero = false;
  std::size_t calls = 0;
  std::expected<std::size_t, int> write(std::span<const std::byte> input) {
    REQUIRE(++calls <= 10000);
    if (fail)
      return std::unexpected(1);
    if (zero)
      return 0;
    const auto n = std::min(input.size(), maximum);
    bytes.insert(bytes.end(), input.begin(), input.begin() + static_cast<std::ptrdiff_t>(n));
    return n;
  }
};
TEST_CASE("contour-wav: recursive failure adaptation preserves leaf and outer diagnostic index") {
  using inner = vtr::audio_process::serial_stage<vtr::contour::dynamics_stage, 2>;
  using outer = vtr::audio_process::serial_stage<inner, 2>;
  const outer::fault_detail detail{1, {1, {vtr::audio_dynamics::error::invalid_state, 1, 0}}};
  wav_app::failure failure{wav_app::error::process};
  wav_app::attach(failure, detail);
  REQUIRE(failure.dynamics);
  CHECK(failure.dynamics->code == vtr::audio_dynamics::error::invalid_state);
  CHECK(failure.dynamics->channel == 1 && failure.stage == 1);
}
TEST_CASE("contour-wav: config accepts repeated bands and rejects every ambiguous setting") {
  std::array<wav_app::band, 4> bands{};
  auto c = wav_app::parse(
      "strength=.3\nband=80,.7,3\nband=3000,1,-2\noutput=pcm16\nclipping=hard\n", bands);
  REQUIRE(c);
  CHECK(c->bands.size() == 2 && c->strength == .3 &&
        c->output == vtr::audio_sample::format::pcm_s16);
  for (auto s :
       {"strength=nan", "strength=2", "bass=-1", "treble=inf", "typo=1", "strength=.1\nstrength=.2",
        "band=1,0,3", "band=1,1,3,4", "output=mp3", "clipping=soft", "tail_frames=-1",
        "gain_db=1000", "gain_db=+-3", "band=100,.7,+-3", "strength=+-0"})
    CHECK(!wav_app::parse(s, bands));
  CHECK(!wav_app::parse("band=100,1,2", {}));
  CHECK(!wav_app::parse(std::string_view("bass=0\0", 7), bands));
  auto plus = wav_app::parse("gain_db=+3\nstrength=+1e-3\nband=+100,+.7,+3\n", bands);
  REQUIRE(plus);
  CHECK(plus->gain_db == 3 && plus->strength == .001 && plus->bands[0].db == 3);
}
TEST_CASE("contour-wav: knobs in decibels give the enhancer's filters and no second pair") {
  const auto c = wav_app::parse("bass_db = -3.5\ntreble_db=2\nstrength=.5\n", {});
  REQUIRE(c);
  REQUIRE(c->listener);
  CHECK(c->listener->bass_db == -3.5 && c->listener->treble_db == 2 && c->strength == .5);
  // One of the two alone leaves the other where the enhancer has it.
  const auto alone = wav_app::parse("treble_db=1", {});
  REQUIRE(alone && alone->listener);
  CHECK(alone->listener->bass_db == vtr::contour::enhancer{}.bass_db);
  CHECK(alone->listener->treble_db == 1);
  const auto resistances = wav_app::parse("bass=.5", {});
  REQUIRE(resistances);
  CHECK(!resistances->listener);
  for (auto s : {"bass_db=nan", "treble_db=inf", "bass_db=", "bass_db=1\nbass_db=1",
                 "treble_db=1\ntreble_db=1", "bass_db=1\nbass=0", "treble=0\nbass_db=1",
                 "treble=0\ntreble_db=1", "bass=0\ntreble_db=1"})
    CHECK(!wav_app::parse(s, {}));

  const vtr::wav::description format{vtr::wav::format::pcm_s16, 2, 48000};
  std::array<vtr::signal_filter::section_coefficients, 4> made{};
  REQUIRE(wav_app::prepare(format, *c, made));
  const auto wanted = vtr::contour::filters_for(48000, *c->listener);
  REQUIRE(wanted);
  for (std::size_t i = 0; i < made.size(); ++i)
    CHECK(made[i].b0 == (*wanted)[i].b0 && made[i].a1 == (*wanted)[i].a1 &&
          made[i].a2 == (*wanted)[i].a2);
  const auto slow = wav_app::prepare({vtr::wav::format::pcm_s16, 2, 9999}, *c, made);
  REQUIRE(!slow);
  CHECK(slow.error().code == wav_app::error::unsupported_rate);
}
TEST_CASE("contour-wav: hold is the enhancer's own band, and not beside another setting of it") {
  const auto held = wav_app::parse("hold = on", {}), free = wav_app::parse("hold = off", {});
  REQUIRE(held && free);
  CHECK(held->dynamics == vtr::audio::config_of(vtr::contour::held_bass()));
  CHECK(wav_app::dynamics_enabled(*held) && !wav_app::dynamics_enabled(*free));
  CHECK(wav_app::parse("hold=off\ndynamics_amount=1", {}));
  for (auto s : {"hold=yes", "hold=on\nhold=on", "hold=off\nbass=1", "hold=on\ndynamics_amount=1",
                 "dynamics_floor_db=-90\nhold=on"})
    CHECK(!wav_app::parse(s, {}));
}
TEST_CASE("contour-wav: dynamics config validates units duplicates and coupled limits") {
  auto c = wav_app::parse(
      "dynamics_amount=.75\ndynamics_frequency_hz=90\ndynamics_q=1.1\n"
      "dynamics_threshold_db=-30\ndynamics_ratio=4\ndynamics_knee_db=3\ndynamics_range_db=4\n"
      "dynamics_punch=.5\ndynamics_fast_ms=10\ndynamics_body_ms=100\ndynamics_engage_ms=25\n"
      "dynamics_recover_ms=200\ndynamics_relief_rise_ms=7\ndynamics_relief_fall_ms=40\ndynamics_"
      "control_ms=15\n"
      "dynamics_onset_db=2\ndynamics_onset_width_db=5\ndynamics_floor_db=-"
      "100\n",
      {});
  REQUIRE(c);
  const auto& d = c->dynamics;
  CHECK(d.amount == .75 && d.frequency_hz == 90 && d.q == 1.1 && d.punch_preserve == .5);
  CHECK(d.curve.threshold_db == -30 && d.curve.ratio == 4 && d.curve.knee_db == 3 &&
        d.curve.range_db == 4);
  CHECK(d.fast_seconds == .01 && d.body_seconds == .1 && d.engage_seconds == .025 &&
        d.recover_seconds == .2);
  CHECK(d.onset_db == 2 && d.onset_width_db == 5 && d.floor_db == -100);
  CHECK(d.relief_rise_seconds == .007 && d.relief_fall_seconds == .04 && d.control_seconds == .015);
  for (auto bad :
       {"dynamics_amount=2", "dynamics_punch=-1", "dynamics_fast_ms=0", "dynamics_body_ms=1",
        "dynamics_frequency_hz=nan", "dynamics_ratio=.5", "dynamics_range_db=121",
        "dynamics_typo=1", "dynamics_amount=.5\ndynamics_amount=.7", "dynamics_engage_ms=+-3"})
    CHECK(!wav_app::parse(bad, {}));
  c->dynamics.frequency_hz = 30000;
  std::array<vtr::signal_filter::section_coefficients, 4> co{};
  CHECK(!wav_app::prepare({vtr::wav::format::pcm_s16, 2, 48000}, *c, co));
}
TEST_CASE("contour-wav: selected dynamics requires storage while zero strength needs none") {
  using namespace vtr;
  std::array<std::byte, 48> file{};
  REQUIRE(wav::write_header({wav::format::pcm_s16, 2, 48000}, 1, file));
  memory_source source{file};
  auto h = wav_app::inspect(source);
  REQUIRE(h);
  wav_app::settings cfg;
  cfg.dynamics.amount = 1;
  std::array<signal_filter::section_coefficients, 4> co{};
  REQUIRE(wav_app::prepare(h->info(), cfg, co));
  std::array<signal_filter::section_state, 8> states{};
  std::array<double, 2> scratch{};
  std::array<float, 512> samples{};
  std::array<std::byte, 4096> bytes{};
  wav_app::workspace work{states, scratch, samples, bytes};
  memory_sink sink;
  CHECK(!wav_app::render(source, sink, *h, cfg, co, work));
  CHECK(sink.bytes.empty());
  std::array<signal_filter::section_state, 2> ds{};
  std::array<audio_dynamics::group_state, 1> gs{};
  std::array<audio_dynamics::group_geometry, 1> links{};
  std::array<double, 2> band{};
  work.dynamics_states = ds;
  work.dynamics_groups = gs;
  work.dynamics_bands = band;
  CHECK(!wav_app::render(source, sink, *h, cfg, co, work));
  CHECK(sink.bytes.empty());
  std::array<double, 1> energy{};
  work.dynamics_energy = energy;
  work.dynamics_links = links;
  work.dynamics_bands = scratch; // The node must not borrow the cascade's frame scratch.
  const auto alias = wav_app::render(source, sink, *h, cfg, co, work);
  REQUIRE(!alias);
  CHECK(alias.error().source == wav_app::origin::filter_bind);
  REQUIRE(alias.error().dynamics);
  CHECK(alias.error().dynamics->code == audio_dynamics::error::alias);
  CHECK(sink.bytes.empty());
  cfg.strength = 0;
  REQUIRE(wav_app::render(source, sink, *h, cfg, co, work));
  CHECK(!sink.bytes.empty());
}
TEST_CASE("contour-wav: dynamics composition matches independent long double frame reference") {
  using namespace vtr;
  constexpr std::size_t frames = 1024, tail = 32, channels = 2;
  std::array<float, frames * channels> input{};
  for (std::size_t i = 0; i < frames; ++i) {
    input[2 * i] = static_cast<float>(static_cast<int>(i * 73 % 257) - 128) / 256;
    input[2 * i + 1] = -input[2 * i];
  }
  std::vector<std::byte> file(44 + input.size() * 2);
  REQUIRE(wav::write_header({wav::format::pcm_s16, 2, 48000}, frames, file));
  REQUIRE(audio_sample::encode(wav::format::pcm_s16, input, std::span(file).subspan(44)));
  memory_source source{file};
  auto header = wav_app::inspect(source);
  REQUIRE(header);
  wav_app::settings cfg;
  cfg.strength = .6;
  cfg.gain_db = -3;
  cfg.tail_frames = tail;
  cfg.dynamics.amount = .8;
  cfg.dynamics.punch_preserve = .5;
  cfg.dynamics.curve = {-80, 3, 0, 3};
  std::array<signal_filter::section_coefficients, 4> co{};
  REQUIRE(wav_app::prepare(header->info(), cfg, co));
  std::array<signal_filter::section_state, 8> states{};
  std::array<double, 2> scratch{};
  std::array<float, 512> samples{};
  std::array<std::byte, 4096> bytes{};
  std::array<signal_filter::section_state, 2> dband{};
  std::array<audio_dynamics::group_state, 1> groups{};
  std::array<audio_dynamics::group_geometry, 1> links{};
  std::array<double, 2> bands{};
  std::array<double, 1> energy{};
  memory_sink sink;
  REQUIRE(wav_app::render(source, sink, *header, cfg, co,
                          {states, scratch, samples, bytes, dband, groups, bands, energy, links}));
  memory_source output{sink.bytes};
  auto out_header = wav_app::inspect(output);
  REQUIRE(out_header);
  std::array<float, (frames + tail) * channels> actual{};
  REQUIRE(
      audio_sample::decode(wav::format::float32, output.bytes.first(actual.size() * 4), actual));
  // Independent DF2 recurrence and long-double design/control arithmetic.
  std::array<std::array<long double, 2>, 8> z{};
  std::array<std::array<long double, 2>, 2> bz{};
  const long double omega = 96000.L * std::tan(std::acos(-1.L) * cfg.dynamics.frequency_hz / 48000);
  const long double gamma = omega / static_cast<long double>(cfg.dynamics.q), k = 96000;
  const long double den = omega * omega + gamma * k + k * k;
  const std::array<long double, 5> bc{gamma * k / den, 0, -gamma * k / den,
                                      2 * (omega * omega - k * k) / den,
                                      (omega * omega - gamma * k + k * k) / den};
  auto step = [](auto coeff, std::array<long double, 2>& s, long double x) {
    const long double out = coeff[0] * x + s[0];
    s = {coeff[1] * x + s[1] - coeff[3] * out, coeff[2] * x - coeff[4] * out};
    return out;
  };
  long double fast = 0, body = 0, gain_db = 0, sustain_db = 0, relief_db = 0;
  const long double af =
      std::exp(-1.L / (48000 * static_cast<long double>(cfg.dynamics.fast_seconds)));
  const long double ab =
      std::exp(-1.L / (48000 * static_cast<long double>(cfg.dynamics.body_seconds)));
  const long double ae =
      std::exp(-1.L / (48000 * static_cast<long double>(cfg.dynamics.engage_seconds)));
  const long double ar =
      std::exp(-1.L / (48000 * static_cast<long double>(cfg.dynamics.recover_seconds)));
  const long double rise = std::exp(-1.L / (48000 * static_cast<long double>(
                                                        cfg.dynamics.relief_rise_seconds))),
                    fall = std::exp(-1.L / (48000 * static_cast<long double>(
                                                        cfg.dynamics.relief_fall_seconds)));
  for (std::size_t i = 0; i < frames + tail; ++i) {
    std::array<long double, 2> v{}, b{}, dry{};
    for (std::size_t c = 0; c < 2; ++c) {
      dry[c] = i < frames ? input[2 * i + c] : 0;
      v[c] = dry[c];
      for (std::size_t s = 0; s < 4; ++s) {
        const auto t = co[s];
        v[c] = step(std::array<long double, 5>{t.b0, t.b1, t.b2, t.a1, t.a2}, z[c * 4 + s], v[c]);
      }
      b[c] = step(bc, bz[c], v[c]);
    }
    const long double p = (b[0] * b[0] + b[1] * b[1]) / 2;
    fast = af * fast + (1 - af) * p;
    body = ab * body + (1 - ab) * p;
    long double target = 0, onset = 0;
    if (body >= 1e-12L) {
      const auto level = 10 * std::log10(body);
      onset = std::clamp((10 * std::log10(std::max(fast, 1e-12L)) - level - 3) / 6, 0.L, 1.L);
      const auto cut = std::clamp((level + 80) * (1 - 1 / 3.L), 0.L, 3.L);
      target = -cut;
    }
    const auto a = target < sustain_db ? ae : ar;
    sustain_db = a * sustain_db + (1 - a) * target;
    const auto relief_target =
        -sustain_db * static_cast<long double>(cfg.dynamics.punch_preserve) * onset;
    const auto r = relief_target > relief_db ? rise : fall;
    relief_db = std::clamp(r * relief_db + (1 - r) * relief_target, 0.L, -sustain_db);
    gain_db = static_cast<long double>(cfg.dynamics.amount) * (sustain_db + relief_db);
    const auto gain = std::pow(10.L, gain_db / 20);
    for (std::size_t c = 0; c < 2; ++c) {
      const auto wet = v[c] + (gain - 1) * b[c];
      const auto expected = ((1 - static_cast<long double>(cfg.strength)) * dry[c] +
                             static_cast<long double>(cfg.strength) * wet) *
                            std::pow(10.L, static_cast<long double>(cfg.gain_db) / 20);
      CHECK(std::abs(static_cast<long double>(actual[2 * i + c]) - expected) < 2e-7L);
    }
  }
  CHECK(groups[0].gain_db < -.1); // Ensures the dynamic branch was exercised.
}
TEST_CASE("contour-wav: bounded partial IO composition matches independent 80 digit oracle") {
  for (const auto& fixture : zo_test_data::fixtures) {
    using namespace vtr;
    auto co = contour::prepare(fixture.rate);
    REQUIRE(co);
    std::array<signal_filter::section_state, 4> state{};
    std::array<double, 1> scratch{};
    audio_process::cascade processor;
    REQUIRE(processor.bind(*co, 1, {state, scratch}));
    // Fixture input is identical to the original contract-model input_at.
    std::array<float, 128> input{}, actual{};
    for (std::size_t i = 0; i < input.size(); ++i)
      input[i] = static_cast<float>((static_cast<int>(i * 73 % 257) - 128) / 256.);
    // Use actual fixture input formula below; oracle is intentionally shared data,
    // not a runtime call into Python or a designer self-comparison.
    for (std::size_t i = 0; i < input.size(); ++i)
      input[i] =
          i == 0 ? 1.f : static_cast<float>(static_cast<int>((i * 73 + 19) % 257) - 128) / 256.f;
    REQUIRE(processor.process(input, actual).produced == 128);
    for (std::size_t i = 0; i < input.size(); ++i)
      CHECK(std::abs(actual[i] + fixture.expected[i]) < 2e-6);
  }
}
TEST_CASE("contour-wav: PCM16 to float32 bypass partial IO and explicit tail") {
  using namespace vtr;
  std::array<float, 600> input{};
  for (std::size_t i = 0; i < input.size(); ++i)
    input[i] = static_cast<float>(static_cast<int>(i % 17) - 8) / 16;
  std::vector<std::byte> file(44 + input.size() * 2);
  REQUIRE(wav::write_header({audio_sample::format::pcm_s16, 2, 48000}, 300, file));
  REQUIRE(audio_sample::encode(audio_sample::format::pcm_s16, input, std::span(file).subspan(44)));
  memory_source source{file};
  auto header = wav_app::inspect(source);
  REQUIRE(header);
  wav_app::settings cfg;
  cfg.strength = 0;
  cfg.tail_frames = 3;
  std::array<signal_filter::section_coefficients, 4> co{};
  REQUIRE(wav_app::prepare(header->info(), cfg, co));
  std::array<signal_filter::section_state, 8> states{};
  std::array<double, 2> scratch{};
  std::array<float, 512> samples{};
  std::array<std::byte, 4096> bytes{};
  memory_sink sink;
  REQUIRE(wav_app::render(source, sink, *header, cfg, co, {states, scratch, samples, bytes}));
  memory_source encoded{sink.bytes};
  auto result = wav_app::inspect(encoded);
  REQUIRE(result);
  CHECK(result->info().encoding == audio_sample::format::float32 &&
        result->data_bytes() == 606 * 4);
  std::array<float, 606> decoded{};
  REQUIRE(audio_sample::decode(audio_sample::format::float32, encoded.bytes, decoded));
  CHECK(std::equal(input.begin(), input.end(), decoded.begin()));
  for (std::size_t i = 600; i < 606; ++i)
    CHECK(decoded[i] == 0);
}
TEST_CASE("contour-wav: permanent IO failure and exhausted workspaces terminate") {
  memory_source bad{{}, 17, true};
  CHECK(wav_app::inspect(bad).error() == wav_app::error::read);
  CHECK(bad.calls == 1);
  memory_source eof{{}};
  CHECK(wav_app::inspect(eof).error() == wav_app::error::truncated);
  CHECK(eof.calls == 1);
  memory_sink failing;
  failing.fail = true;
  const std::byte value{};
  CHECK(!wav_app::write_all(failing, std::span(&value, 1)));
  CHECK(failing.calls == 1);
  failing.fail = false;
  failing.zero = true;
  CHECK(!wav_app::write_all(failing, std::span(&value, 1)));
  CHECK(failing.calls == 2);
}

TEST_CASE("contour-wav: caller storage and render failures are reported without spinning") {
  using namespace vtr;
  std::array<std::byte, 46> file{};
  REQUIRE(wav::write_header({wav::format::pcm_s16, 1, 48000}, 1, file));
  memory_source source{file};
  auto r = wav_app::inspect(source);
  REQUIRE(r);
  wav_app::settings cfg;
  std::array<signal_filter::section_coefficients, 4> co{};
  CHECK(!wav_app::prepare(r->info(), cfg, std::span(co).first(3)));
  REQUIRE(wav_app::prepare(r->info(), cfg, co));
  memory_sink sink;
  CHECK(wav_app::render(source, sink, *r, cfg, co, {}).error() == wav_app::error::storage);
  CHECK(sink.bytes.empty());
  std::array<signal_filter::section_state, 4> state{};
  std::array<double, 1> scratch{};
  std::array<float, 256> samples{};
  std::array<std::byte, 2048> bytes{};
  wav_app::workspace work{state, scratch, samples, bytes};
  sink.fail = true;
  CHECK(wav_app::render(source, sink, *r, cfg, co, work).error() == wav_app::error::write);
  sink.fail = false;
  source.bytes = {};
  CHECK(wav_app::render(source, sink, *r, cfg, co, work).error() == wav_app::error::truncated);
  source.fail = true;
  CHECK(wav_app::render(source, sink, *r, cfg, co, work).error() == wav_app::error::read);
}

TEST_CASE("contour-wav: every extra band is independently prepared beyond two knobs") {
  std::array<wav_app::band, 17> bands{};
  for (std::size_t i = 0; i < bands.size(); ++i)
    bands[i] = {100 + 100 * static_cast<double>(i), .7, static_cast<double>(i) - 8};
  wav_app::settings cfg;
  cfg.bands = bands;
  std::array<vtr::signal_filter::section_coefficients, 22> co{};
  co.back().b0 = 123;
  const vtr::wav::description format{vtr::wav::format::pcm_s16, 2, 48000};
  CHECK(wav_app::prepare(format, cfg, std::span(co).first(20)).error() == wav_app::error::storage);
  auto count = wav_app::prepare(format, cfg, std::span(co).first(21));
  REQUIRE(count && *count == 21);
  for (std::size_t i = 0; i < bands.size(); ++i) {
    const auto b = bands[i];
    auto expected = vtr::filter_design::peaking(48000, b.frequency, b.q, b.db);
    REQUIRE(expected);
    const auto a = co[4 + i], e = *expected;
    const std::array actual{a.b0, a.b1, a.b2, a.a1, a.a2};
    const std::array reference{e.b0, e.b1, e.b2, e.a1, e.a2};
    // This tests band wiring; independent numerical accuracy lives in filter-design.
    // Contraction can round the inlined preparation paths differently by one ULP.
    for (std::size_t j = 0; j < actual.size(); ++j)
      CHECK(vtr::fmath::fabs(actual[j] - reference[j]) <=
            8 * std::numeric_limits<double>::epsilon() *
                std::max(1., vtr::fmath::fabs(reference[j])));
  }
  CHECK(co.back().b0 == 123);
}
