#include <array>
#include <cmath>
#include <limits>
#include <vtr/audio_dynamics/band.hpp>
#include <vtr/testing/error_texts.hpp>
#include <vtr/testing/testing.hpp>
using namespace vtr::audio_dynamics;

TEST_CASE("dynamics: each error has a text of its own") {
  CHECK_EQ(vtr::testing::error_text_fault(error::invalid_parameter, error::overflow), "");
}
TEST_CASE("dynamics: a workspace is as large as requirements says, and only a lasting one binds") {
  workspace<3, 2> memory;
  const auto need = requirements(3, 2);
  REQUIRE(need);
  const workspace_view view = memory;
  CHECK_EQ(view.band_states.size(), need->band_states);
  CHECK_EQ(view.controls.size(), need->groups);
  CHECK_EQ(view.links.size(), need->link_groups);
  CHECK_EQ(view.bands.size(), need->band_scratch);
  CHECK_EQ(view.energy.size(), need->energy_scratch);
  const auto plan = prepare(48000, {{.amount = 1}});
  REQUIRE(plan);
  const std::array<std::size_t, 3> map{0, 1, 0};
  processor node;
  CHECK(node.bind(*plan, {3, 2, map}, memory));
  CHECK(!std::is_convertible_v<workspace<1>, workspace_view>);
}

struct fixture {
  std::array<vtr::signal_filter::section_state, 2> band{};
  std::array<group_state, 2> groups{};
  std::array<group_geometry, 2> links{};
  std::array<double, 2> b{}, e{};
  processor node;
  void bind(const prepared& p, std::size_t channels = 2, std::size_t count = 1,
            std::span<const std::size_t> map = {}) {
    REQUIRE(node.bind(p, {channels, count, map},
                      {std::span(band).first(channels), std::span(groups).first(count),
                       std::span(links).first(count), std::span(b).first(channels),
                       std::span(e).first(count)}));
  }
};
TEST_CASE("dynamics: default bypass tracks changed input and reenables against warm reference") {
  for (double rate : {10000., 11111.25, 48000., 192000.}) {
    config c;
    c.amount = .8;
    auto p = prepare(rate, c);
    c.amount = 1;
    auto warm = prepare(rate, c);
    REQUIRE(p && warm);
    fixture f, reference;
    f.bind(*p, 1);
    reference.bind(*warm, 1);
    vtr::signal_filter::section_state bp{};
    double worst = 0;
    for (std::size_t n = 0; n < static_cast<std::size_t>(rate * 1.1); ++n) {
      if (n == static_cast<std::size_t>(.2 * rate))
        REQUIRE(f.node.set_controls({0, .75}));
      if (n == static_cast<std::size_t>(.9 * rate))
        REQUIRE(f.node.set_controls({1, .75}));
      const double t = static_cast<double>(n) / rate;
      const float sample =
          static_cast<float>(t < .5 ? .7 * std::sin(2 * 3.14159265358979323846 * 120 * t)
                                    : .105 * std::sin(2 * 3.14159265358979323846 * 370 * t + 1.2));
      std::array<double, 1> x{sample}, r{sample};
      REQUIRE(f.node.process(x));
      REQUIRE(reference.node.process(r));
      const auto next = vtr::signal_filter::evaluate(p->coefficients(), bp, sample);
      bp = next.next;
      if (f.node.current_controls().amount == 0)
        CHECK(x[0] == sample);
      if (n >= static_cast<std::size_t>(.9 * rate)) {
        const double db = f.node.current_controls().amount *
                          (reference.groups[0].sustain_db + reference.groups[0].relief_db);
        const double expected = sample + (std::pow(10., db / 20) - 1) * next.output;
        worst = std::max(worst, std::abs(x[0] - expected));
      }
    }
    CHECK(worst <= 2e-6);
  }
}
TEST_CASE("dynamics: preparation validates all controls and fractional sample rates") {
  for (double r : {10000., 11111.25, 44100., 48000., 96000., 192000.}) {
    auto p = prepare(r);
    REQUIRE(p);
    CHECK(vtr::signal_filter::validate(p->coefficients()).has_value());
  }
  const auto nan = std::numeric_limits<double>::quiet_NaN();
  for (unsigned i = 0; i < 14; ++i) {
    config c;
    switch (i) {
    case 0:
      c.frequency_hz = 0;
      break;
    case 1:
      c.q = 0;
      break;
    case 2:
      c.amount = 2;
      break;
    case 3:
      c.punch_preserve = -1;
      break;
    case 4:
      c.fast_seconds = 0;
      break;
    case 5:
      c.body_seconds = .001;
      break;
    case 6:
      c.engage_seconds = 0;
      break;
    case 7:
      c.recover_seconds = 0;
      break;
    case 8:
      c.onset_db = -1;
      break;
    case 9:
      c.onset_width_db = 0;
      break;
    case 10:
      c.floor_db = -601;
      break;
    case 11:
      c.curve.range_db = 121;
      break;
    case 12:
      c.curve.threshold_db = nan;
      break;
    default:
      c.curve.knee_db = 121;
    }
    CHECK(!prepare(48000, c));
  }
  CHECK(!prepare(0));
  CHECK(!prepare(nan));
}
TEST_CASE("dynamics: caller storage groups aliases and failed rebind are checked") {
  config cfg;
  cfg.amount = 1;
  auto p = prepare(48000, cfg);
  REQUIRE(p);
  fixture f;
  f.bind(*p);
  std::array<double, 2> frame{.2, -.2};
  REQUIRE(f.node.process(frame));
  const auto old_band = f.band;
  const auto old_groups = f.groups;
  CHECK(!requirements(0));
  CHECK(!requirements(2, 3));
  CHECK(!requirements(std::numeric_limits<std::size_t>::max()));
  CHECK(!f.node.bind(*p, {2}, {{}, std::span(f.groups).first(1), f.links, f.b, f.e}));
  CHECK(!f.node.bind(*p, {2, 2},
                     {f.band, f.groups, f.links, f.b, f.e})); // Multiple groups require a map.
  std::array<std::size_t, 2> bad{0, 2};
  CHECK(!f.node.bind(*p, {2, 2, bad}, {f.band, f.groups, f.links, f.b, f.e}));
  CHECK(!f.node.bind(*p, {2}, {f.band, std::span(f.groups).first(1), f.links, f.b, f.b}));
  CHECK(f.band == old_band && f.groups == old_groups);
  REQUIRE(f.node.process(frame));
  CHECK(std::isfinite(frame[0]) && std::isfinite(frame[1]));
}
TEST_CASE("dynamics: bounded sustained cut matches center gain and anti phase stereo linking") {
  config c;
  c.amount = 1;
  c.punch_preserve = 0;
  c.curve = {-60, 10, 0, 6};
  auto p = prepare(48000, c);
  REQUIRE(p);
  fixture stereo, mono;
  stereo.bind(*p);
  mono.bind(*p, 1);
  long double in_energy = 0, out_energy = 0;
  for (unsigned n = 0; n < 96000; ++n) {
    const double x = .5 * std::sin(2 * 3.14159265358979323846 * 120 * n / 48000);
    std::array<double, 2> frame{x, -x};
    std::array<double, 1> single{x};
    REQUIRE(stereo.node.process(frame));
    REQUIRE(mono.node.process(single));
    CHECK(frame[0] == single[0] && frame[1] == -frame[0]);
    if (n >= 72000) {
      in_energy += x * x;
      out_energy += frame[0] * frame[0];
    }
  }
  CHECK(std::abs(10 * std::log10(out_energy / in_energy) + 6) < .001L);
  CHECK(std::abs(stereo.groups[0].gain_db + 6) < 1e-8);
  CHECK(stereo.groups[0].fast == mono.groups[0].fast &&
        stereo.groups[0].body == mono.groups[0].body);
}
TEST_CASE("dynamics: onset relief preserves more initial attack and converges on held bass") {
  config c;
  c.amount = 1;
  c.punch_preserve = 0;
  c.curve = {-40, 10, 0, 6};
  c.fast_seconds = .005;
  c.body_seconds = .12;
  c.engage_seconds = .01;
  c.recover_seconds = .005;
  c.onset_db = 1;
  c.onset_width_db = 3;
  auto a = prepare(48000, c);
  c.punch_preserve = 1;
  auto b = prepare(48000, c);
  REQUIRE(a && b);
  fixture plain, punch;
  plain.bind(*a, 1);
  punch.bind(*b, 1);
  double gain_a = 0, gain_b = 0;
  for (unsigned n = 0; n < 48000; ++n) {
    std::array<double, 1> x{.5 * std::sin(2 * 3.14159265358979323846 * 120 * n / 48000)}, y = x;
    REQUIRE(plain.node.process(x));
    REQUIRE(punch.node.process(y));
    if (n == 959) {
      gain_a = plain.groups[0].gain_db;
      gain_b = punch.groups[0].gain_db;
    }
  }
  CHECK(gain_b > gain_a + 1);
  CHECK(std::abs(plain.groups[0].gain_db - punch.groups[0].gain_db) < .02);
}
TEST_CASE("dynamics: explicit groups isolate quiet channels and reset clears histories") {
  config c;
  c.amount = 1;
  c.punch_preserve = 0;
  c.curve = {-40, 10, 0, 6};
  auto p = prepare(48000, c);
  REQUIRE(p);
  fixture f;
  std::array<std::size_t, 2> map{0, 1};
  f.bind(*p, 2, 2, map);
  for (unsigned n = 0; n < 48000; ++n) {
    std::array<double, 2> x{.5 * std::sin(2 * 3.14159265358979323846 * 120 * n / 48000), 1e-8};
    REQUIRE(f.node.process(x));
    CHECK(x[1] == 1e-8);
  }
  CHECK(f.groups[0].gain_db < -5.9 && f.groups[1].gain_db == 0);
  f.node.reset();
  CHECK(f.band[0] == vtr::signal_filter::section_state{} && f.groups[0].gain_db == 0 &&
        f.groups[0].body.value == 0);
  std::array<double, 2> zero{};
  REQUIRE(f.node.process(zero));
  CHECK(zero == std::array<double, 2>{});
}
TEST_CASE("dynamics: frame atomic faults stay sticky and zero amount skips wet arithmetic") {
  config c;
  c.amount = 1;
  auto p = prepare(48000, c);
  REQUIRE(p);
  fixture f;
  f.bind(*p);
  const auto before = f.band;
  std::array<double, 2> x{.25, std::numeric_limits<double>::infinity()};
  CHECK(!f.node.process(x));
  CHECK(f.band == before && f.node.last_fault().code == error::nonfinite_input);
  x = {.25, .5};
  CHECK(!f.node.process(x));
  CHECK(x == std::array<double, 2>{.25, .5});
  f.node.reset();
  x = {.25, 1e300};
  CHECK(!f.node.process(x));
  CHECK(x[0] == .25 && x[1] == 1e300 && f.node.last_fault().code == error::overflow &&
        f.node.last_fault().channel == 1);
  f.node.reset();
  CHECK(!f.node.process(f.b));
  CHECK(f.node.last_fault().code == error::alias);
  f.node.reset();
  f.groups[0].gain_db = std::numeric_limits<double>::quiet_NaN();
  x = {.1, .2};
  CHECK(!f.node.process(x));
  c.amount = 0;
  c.bypass = bypass_mode::freeze;
  auto off = prepare(48000, c);
  REQUIRE(off);
  f.bind(*off);
  f.band[0].z1 = std::numeric_limits<double>::max();
  x = {2, 3};
  REQUIRE(f.node.process(x));
  CHECK(x == std::array<double, 2>{2, 3} && f.band[0].z1 == std::numeric_limits<double>::max());
  f.node.unbind();
  CHECK(!f.node.process(x));
}
