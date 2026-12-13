#include <array>
#include <limits>
#include <type_traits>
#include <vtr/audio_process/serial.hpp>
#include <vtr/contour/dynamics.hpp>
#include <vtr/testing/testing.hpp>
using namespace vtr;
namespace {
struct band_storage {
  std::array<signal_filter::section_state, 2> band{};
  std::array<audio_dynamics::group_state, 1> control{};
  std::array<audio_dynamics::group_geometry, 1> geometry{};
  std::array<double, 2> bands{};
  std::array<double, 1> energy{};
  audio_dynamics::processor node;
  audio_dynamics::workspace_view work() { return {band, control, geometry, bands, energy}; }
  void bind(const audio_dynamics::prepared& p, std::span<const std::size_t> map = {}) {
    REQUIRE(node.bind(p, {2, 1, map}, work()));
  }
};
using wet = audio_process::serial_stage<contour::dynamics_stage, 2>;
wet stages(band_storage& a, band_storage& b) {
  return wet{std::array{contour::dynamics_stage{&a.node}, contour::dynamics_stage{&b.node}}};
}
audio_dynamics::config active() {
  audio_dynamics::config c;
  c.amount = .8;
  c.curve.threshold_db = -80;
  return c;
}
static_assert(!std::is_copy_constructible_v<audio_dynamics::processor>);
static_assert(!std::is_move_constructible_v<audio_dynamics::processor>);
static_assert(std::is_same_v<audio_process::cascade::binding_error, audio_process::error>);
static_assert(std::is_same_v<audio_process::cascade::progress_type, audio_process::progress>);
} // namespace
TEST_CASE("contour stages: shared immutable plan and map allowed while writable conflicts reject "
          "before reset") {
  auto plan = audio_dynamics::prepare(48000, active());
  REQUIRE(plan);
  std::array<std::size_t, 2> map{0, 0};
  band_storage a, b;
  a.bind(*plan, map);
  b.bind(*plan, map);
  std::array<double, 2> scratch{}, frame{.1, -.1};
  audio_process::basic_cascade<wet> filter;
  REQUIRE(filter.bind({}, 2, {{}, scratch}, 1, 1, stages(a, b)));
  filter.unbind();
  auto bad = b.work();
  bad.bands = a.bands;
  REQUIRE(b.node.bind(*plan, {2, 1, map}, bad));
  REQUIRE(a.node.process(frame));
  const auto before = a.band;
  auto r = filter.bind({}, 2, {{}, scratch}, 1, 1, stages(a, b));
  REQUIRE(!r && r.error().stage_detail);
  CHECK(r.error().stage_detail->stage == 1 &&
        r.error().stage_detail->cause.code == audio_dynamics::error::alias);
  CHECK(a.band == before);
  CHECK(a.node.conflicts(a.node));
}
TEST_CASE("contour stages: second unbound stage preserves bind cause and prior histories") {
  auto plan = audio_dynamics::prepare(48000, active());
  REQUIRE(plan);
  band_storage a, b;
  a.bind(*plan);
  std::array<double, 2> frame{.1, -.1}, scratch{};
  REQUIRE(a.node.process(frame));
  const auto before = a.band;
  audio_process::basic_cascade<wet> filter;
  auto r = filter.bind({}, 2, {{}, scratch}, 1, 1, stages(a, b));
  REQUIRE(!r && r.error().stage_detail);
  CHECK(r.error().stage_detail->stage == 1 &&
        r.error().stage_detail->cause.code == audio_dynamics::error::unbound);
  CHECK(a.band == before);
}
TEST_CASE("contour stages: read only map conflicts with another stages writable scratch") {
  auto plan = audio_dynamics::prepare(48000, active());
  REQUIRE(plan);
  std::array<std::size_t, 2> map{0, 0};
  band_storage a, b;
  a.bind(*plan, map);
  auto bad = b.work();
  // A deliberately invalid cross-access view, rejected before any double
  // access. The actual map objects remain size_t objects and are not written.
  bad.bands = {reinterpret_cast<double*>(map.data()), 2};
  REQUIRE(b.node.bind(*plan, {2}, bad));
  std::array<double, 2> scratch{};
  audio_process::basic_cascade<wet> filter;
  const auto result = filter.bind({}, 2, {{}, scratch}, 1, 1, stages(a, b));
  REQUIRE(!result && result.error().stage_detail);
  CHECK(result.error().stage_detail->stage == 1 &&
        result.error().stage_detail->cause.code == audio_dynamics::error::alias);
  CHECK(map == std::array<std::size_t, 2>{0, 0});
}
TEST_CASE(
    "contour stages: runtime fault details are atomic sticky and absent on unrelated base errors") {
  auto plan = audio_dynamics::prepare(48000, active());
  REQUIRE(plan);
  band_storage a, b;
  a.bind(*plan);
  b.bind(*plan);
  std::array<double, 2> scratch{};
  audio_process::basic_cascade<wet> filter;
  REQUIRE(filter.bind({}, 2, {{}, scratch}, 1, 1, stages(a, b)));
  b.band[1].z1 = std::numeric_limits<double>::quiet_NaN(); // Deliberate state fault injection.
  const auto before = a.band;
  std::array<float, 2> input{.25, .5}, output{7, 7};
  auto r = filter.process(input, output);
  REQUIRE(r.stage_detail);
  CHECK(r.consumed == 1 && r.produced == 0 && output == std::array<float, 2>{7, 7} &&
        a.band != before);
  CHECK(r.stage_detail->stage == 1 &&
        r.stage_detail->cause.code == audio_dynamics::error::invalid_state &&
        r.stage_detail->cause.channel == 1 && r.stage_detail->cause.group == 0);
  auto sticky = filter.process({}, {});
  REQUIRE(sticky.stage_detail);
  CHECK(sticky.stage_detail->stage == 1 && sticky.stage_detail->cause.channel == 1);
  filter.reset();
  REQUIRE(filter.bind({}, 2, {{}, scratch}, 1, std::numeric_limits<double>::max(), stages(a, b)));
  r = filter.process(input, output);
  CHECK(r.detail.code == audio_process::error::output_overflow && !r.stage_detail);
  CHECK(!filter.process({}, {}).stage_detail);
}
TEST_CASE("contour stages: runtime stage owned alias carries cause and index without admission") {
  auto plan = audio_dynamics::prepare(48000, active());
  REQUIRE(plan);
  band_storage a, b;
  a.bind(*plan);
  b.bind(*plan);
  std::array<double, 2> scratch{};
  audio_process::basic_cascade<wet> filter;
  REQUIRE(filter.bind({}, 2, {{}, scratch}, 1, 1, stages(a, b)));
  for (std::size_t index = 0; index < 2; ++index)
    for (bool write : {false, true}) {
      filter.reset();
      auto& owner = index == 0 ? a : b;
      const std::span<float> alias{reinterpret_cast<float*>(owner.bands.data()), 2};
      std::array<float, 2> output{7, 7};
      const auto before_a = a.band, before_b = b.band;
      const auto r = write ? filter.process(output, alias) : filter.process(alias, output);
      CHECK(r.detail.code == audio_process::error::alias && r.consumed == 0 && r.produced == 0);
      REQUIRE(r.stage_detail);
      CHECK(r.stage_detail->stage == index &&
            r.stage_detail->cause.code == audio_dynamics::error::alias);
      CHECK(output == std::array<float, 2>{7, 7} && a.band == before_a && b.band == before_b);
      const auto sticky = filter.process({}, {});
      REQUIRE(sticky.stage_detail);
      CHECK(sticky.stage_detail->stage == index &&
            sticky.stage_detail->cause.code == audio_dynamics::error::alias);
    }
}
TEST_CASE("contour stages: live ramps pause under backpressure and zero budget and reset targets "
          "together") {
  auto cfg = active();
  cfg.control_seconds = .001;
  auto plan = audio_dynamics::prepare(10000, cfg);
  REQUIRE(plan);
  band_storage a, b;
  a.bind(*plan);
  b.bind(*plan);
  std::array<double, 2> scratch{};
  audio_process::basic_cascade<wet> filter;
  REQUIRE(filter.bind({}, 2, {{}, scratch}, 1, 1, stages(a, b)));
  REQUIRE(a.node.set_controls({.2, .1}));
  std::array<float, 2> input{.25, .5}, output{};
  CHECK(filter.process(input, output, 0).produced == 0 && a.node.ramp_remaining() == 10);
  CHECK(filter.process(input, {}, 10).produced == 0 && a.node.ramp_remaining() == 10);
  REQUIRE(filter.process(input, output, 1).produced == 1);
  CHECK(a.node.ramp_remaining() == 9);
  CHECK(a.node.current_controls().amount < cfg.amount);
  const auto excited = a.band;
  REQUIRE(a.node.set_controls({.4, .3}));
  CHECK(a.band == excited && a.node.ramp_remaining() == 10);
  filter.reset();
  CHECK(a.node.ramp_remaining() == 0 &&
        a.node.current_controls() == audio_dynamics::controls{cfg.amount, cfg.punch_preserve});
  CHECK(a.node.target_controls() == a.node.current_controls());
}
TEST_CASE(
    "contour stages: two bands preserve binary64 frame wiring through mix and moving windows") {
  auto c = active();
  auto low = audio_dynamics::prepare(11111.25, c);
  c.frequency_hz = 240;
  auto high = audio_dynamics::prepare(11111.25, c);
  REQUIRE(low && high);
  band_storage a, b, reference_a, reference_b;
  a.bind(*low);
  b.bind(*high);
  reference_a.bind(*low);
  reference_b.bind(*high);
  std::array<double, 2> scratch{};
  audio_process::basic_cascade<wet> filter;
  REQUIRE(filter.bind({}, 2, {{}, scratch}, .7, .8, stages(a, b)));
  std::array<float, 1024> input{}, output{}, expected{};
  for (std::size_t n = 0; n < input.size(); ++n)
    input[n] = static_cast<float>(static_cast<int>(n * 73 % 257) - 128) / 256;
  for (std::size_t n = 0; n < input.size() / 2; ++n) {
    std::array<double, 2> frame{input[2 * n], input[2 * n + 1]};
    REQUIRE(reference_a.node.process(frame));
    REQUIRE(reference_b.node.process(frame));
    for (std::size_t channel = 0; channel < 2; ++channel)
      expected[2 * n + channel] =
          static_cast<float>(((1 - .7) * input[2 * n + channel] + .7 * frame[channel]) * .8);
  }
  std::size_t at = 0;
  for (std::size_t call = 0; at < input.size() / 2 && call < 2000; ++call) {
    const auto count = std::min(input.size() / 2 - at, 1 + call % 17),
               out = std::min(input.size() / 2 - at, call % 11);
    auto r = filter.process(std::span(input).subspan(at * 2, count * 2),
                            std::span(output).subspan(at * 2, out * 2), call % 7);
    REQUIRE(r.why != audio_process::reason::failed);
    CHECK(!r.stage_detail);
    at += r.produced;
  }
  CHECK(at == input.size() / 2 && output == expected);
  CHECK(a.band == reference_a.band && b.band == reference_b.band);
  CHECK(a.control == reference_a.control && b.control == reference_b.control);
}
