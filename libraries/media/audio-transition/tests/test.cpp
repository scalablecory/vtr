#include <array>
#include <cmath>
#include <limits>
#include <vtr/audio_process/serial.hpp>
#include <vtr/audio_transition/processor.hpp>
#include <vtr/contour/dynamics.hpp>
#include <vtr/testing/error_texts.hpp>
#include <vtr/testing/testing.hpp>
namespace at = vtr::audio_transition;
namespace ap = vtr::audio_process;

TEST_CASE("transition: each error has a text of its own") {
  CHECK_EQ(vtr::testing::error_text_fault(at::error::unbound, at::error::output_overflow), "");
}

struct region_stage {
  const void* data = nullptr;
  std::size_t bytes = 0;
  bool exclusive = true;
  bool valid(std::size_t) const { return true; }
  bool ready(std::size_t) const { return true; }
  bool aliases(const void* p, std::size_t n) const {
    return vtr::memory_overlaps(p, n, data, bytes);
  }
  bool conflicts_region(const void* p, std::size_t n, bool incoming_exclusive) const {
    return (exclusive || incoming_exclusive) && aliases(p, n);
  }
  bool conflicts(const region_stage& other) const {
    return (exclusive || other.exclusive) && other.aliases(data, bytes);
  }
  bool same_configuration(const region_stage&) const { return false; }
  void reset() {}
  std::expected<void, ap::fault> process(std::span<double>) { return {}; }
};
TEST_CASE(
    "transition: root readonly coefficients conflict with nested writable regions symmetrically") {
  using bank = ap::basic_cascade<region_stage, double>;
  std::array<ap::section_coefficients, 1> co_a{}, co_b{};
  std::array<ap::section_state, 1> state_a{}, state_b{};
  std::array<double, 1> scratch_a{}, scratch_b{}, source{}, target{};
  bank a, b;
  REQUIRE(a.bind(co_a, 1, {state_a, scratch_a}));
  REQUIRE(b.bind(co_b, 1, {state_b, scratch_b}, 1, 1, {co_a.data(), sizeof(co_a), true}));
  CHECK(a.conflicts(b) && b.conflicts(a));
  at::processor<bank> stream;
  REQUIRE(stream.bind(a, 1, {source, target}));
  const auto r = stream.transition_to(b);
  REQUIRE(!r);
  CHECK(r.error() == at::error::alias);
  stream.unbind();
  REQUIRE(b.bind(co_b, 1, {state_b, scratch_b}, 1, 1, {co_a.data(), sizeof(co_a), false}));
  CHECK(!a.conflicts(b) && !b.conflicts(a));
}
struct fixture {
  std::array<ap::section_coefficients, 1> co{};
  std::array<ap::section_state, 2> state{};
  std::array<double, 2> scratch{};
  ap::basic_cascade<ap::no_stage, double> bank;
  void bind(double gain, std::size_t channels = 1) {
    co[0] = {gain, 0, 0, 0, 0};
    REQUIRE(bank.bind(co, channels, {state, scratch}));
  }
};
using transition = at::processor<decltype(fixture::bank)>;
TEST_CASE("transition: finite double headroom can cancel before final float32 publication") {
  fixture a, b;
  a.bind(2);
  b.bind(-2);
  std::array<double, 1> source{}, target{};
  transition stream;
  REQUIRE(stream.bind(a.bank, 1, {source, target}));
  REQUIRE(stream.transition_to(b.bank, {3, 0}));
  const std::array<float, 3> input{1, std::numeric_limits<float>::max(), 1};
  std::array<float, 3> output{};
  const auto r = stream.process(input, output);
  CHECK(r.produced == 3 && r.consumed == 3 && output == std::array<float, 3>{2, 0, -2});
  CHECK(stream.active_bank() == &b.bank);
}
struct dynamic_fixture {
  std::array<ap::section_state, 2> states{};
  std::array<vtr::audio_dynamics::group_state, 1> groups{};
  std::array<vtr::audio_dynamics::group_geometry, 1> links{};
  std::array<double, 2> bands{};
  std::array<double, 1> energy{};
  vtr::audio_dynamics::processor node;
  void bind(const vtr::audio_dynamics::prepared& p) {
    REQUIRE(node.bind(p, {2}, {states, groups, links, bands, energy}));
  }
};
TEST_CASE("transition: true two-level serial validation preserves later-child collision and "
          "runtime cause") {
  namespace ad = vtr::audio_dynamics;
  ad::config cfg;
  cfg.amount = 1;
  auto plan = ad::prepare(48000, cfg);
  REQUIRE(plan);
  dynamic_fixture a, b, c, d;
  a.bind(*plan);
  b.bind(*plan);
  c.bind(*plan);
  d.bind(*plan);
  using leaf = vtr::contour::dynamics_stage;
  using inner = ap::serial_stage<leaf, 2>;
  using outer = ap::serial_stage<inner, 2>;
  outer good(std::array<inner, 2>{inner(std::array<leaf, 2>{{{&a.node}, {&b.node}}}),
                                  inner(std::array<leaf, 2>{{{&c.node}, {&d.node}}})});
  REQUIRE(good.validate(2));
  CHECK(good.ready(2));
  outer bad(std::array<inner, 2>{inner(std::array<leaf, 2>{{{&a.node}, {&b.node}}}),
                                 inner(std::array<leaf, 2>{{{&c.node}, {&b.node}}})});
  const auto rejected = bad.validate(2);
  REQUIRE(!rejected);
  CHECK(rejected.error().stage == 1 && rejected.error().cause.stage == 1 &&
        rejected.error().cause.cause.code == ad::error::alias);
  using bank = ap::basic_cascade<outer, double>;
  bank filter;
  std::array<double, 2> work{}, output{7, 7};
  REQUIRE(filter.bind({}, 2, {{}, work}, 1, 1, good));
  d.groups[0].body.value = -1;
  const std::array<float, 2> input{.25f, .5f};
  const auto failed = filter.process(input, output);
  REQUIRE(failed.stage_detail);
  CHECK(failed.produced == 0 && output == std::array<double, 2>{7, 7});
  CHECK(failed.stage_detail->stage == 1 && failed.stage_detail->cause.stage == 1 &&
        failed.stage_detail->cause.cause.code == ad::error::invalid_state);
}
TEST_CASE("transition: nested dynamics readiness live equivalence and later-child alias rights") {
  namespace ad = vtr::audio_dynamics;
  ad::config cfg;
  cfg.amount = .8;
  auto p = ad::prepare(48000, cfg);
  REQUIRE(p);
  dynamic_fixture a1, a2, b1, b2;
  a1.bind(*p);
  a2.bind(*p);
  b1.bind(*p);
  b2.bind(*p);
  using stage = ap::serial_stage<vtr::contour::dynamics_stage, 2>;
  using bank = ap::basic_cascade<stage, double>;
  std::array<double, 2> a_scratch{}, b_scratch{}, source{}, target{};
  const std::array<ap::section_coefficients, 1> coefficients{};
  std::array<ap::section_state, 2> a_state{}, b_state{};
  bank a, b;
  REQUIRE(a.bind(coefficients, 2, {a_state, a_scratch}, 1, 1, stage({{{&a1.node}, {&a2.node}}})));
  REQUIRE(b.bind(coefficients, 2, {b_state, b_scratch}, 1, 1, stage({{{&b1.node}, {&b2.node}}})));
  CHECK(a.ready() && b.ready() && !a.conflicts(b) && a.same_configuration(b));
  at::processor<bank> stream;
  REQUIRE(stream.bind(a, 2, {source, target}));
  REQUIRE(stream.transition_to(b));
  CHECK(stream.target_bank() == nullptr);
  REQUIRE(b2.node.set_controls({.2, .75}));
  CHECK(!a.same_configuration(b));
  b2.states[1].z1 = std::numeric_limits<double>::infinity();
  CHECK(!b.ready());
  const auto admission = stream.transition_to(b);
  REQUIRE(!admission);
  CHECK(admission.error() == at::error::not_ready);
  stream.unbind();
  b.reset();
  // A root readonly region versus the later child's writable state is a conflict.
  CHECK(b.conflicts_region(b2.states.data(), sizeof(b2.states), false));
  CHECK(!b.conflicts_region(&*p, sizeof(*p), false));
}
TEST_CASE("transition: excited Contour banks match independently advanced double references") {
  for (double rate : {10000., 48000., 192000.}) {
    const auto a_plan = vtr::contour::prepare(rate, {.1, .1}),
               b_plan = vtr::contour::prepare(rate, {.9, .4});
    REQUIRE(a_plan && b_plan);
    using bank = ap::basic_cascade<ap::no_stage, double>;
    bank a, b, ar, br;
    std::array<ap::section_state, 8> sa{}, sb{}, sar{}, sbr{};
    std::array<double, 2> wa{}, wb{}, war{}, wbr{}, source{}, target{}, refa{}, refb{};
    REQUIRE(a.bind(*a_plan, 2, {sa, wa}));
    REQUIRE(b.bind(*b_plan, 2, {sb, wb}));
    REQUIRE(ar.bind(*a_plan, 2, {sar, war}));
    REQUIRE(br.bind(*b_plan, 2, {sbr, wbr}));
    std::array<float, 2> input{}, output{};
    for (unsigned n = 0; n < 2048; ++n) {
      input = {static_cast<float>(.4 * std::sin(2 * 3.14159265358979323846 * 70 * n / rate)), .1f};
      REQUIRE(a.process(input, source).produced == 1);
      REQUIRE(ar.process(input, refa).produced == 1);
      REQUIRE(b.process(input, target).produced == 1);
      REQUIRE(br.process(input, refb).produced == 1);
    }
    at::processor<bank> stream;
    REQUIRE(stream.bind(a, 2, {source, target}));
    REQUIRE(stream.transition_to(b, {101, 17}));
    for (unsigned n = 0; n < 118; ++n) {
      input = {
          static_cast<float>(.4 * std::sin(2 * 3.14159265358979323846 * 70 * (n + 2048) / rate)),
          .1f};
      REQUIRE(ar.process(input, refa).produced == 1);
      REQUIRE(br.process(input, refb).produced == 1);
      REQUIRE(stream.process(input, output).produced == 1);
      const double w = n <= 17 ? 0 : (n == 117 ? 1 : static_cast<double>(n - 17) / 100);
      for (unsigned c = 0; c < 2; ++c) {
        const auto expected = static_cast<float>(
            w == 0 ? refa[c] : (w == 1 ? refb[c] : (1 - w) * refa[c] + w * refb[c]));
        CHECK(output[c] == expected);
      }
    }
    CHECK(sa == sar && sb == sbr && stream.active_bank() == &b);
  }
}
TEST_CASE("transition: warmup and fade publish exact endpoints and commit active bank last") {
  fixture a, b;
  a.bind(1);
  b.bind(3);
  std::array<double, 1> s{}, t{};
  transition stream;
  REQUIRE(stream.bind(a.bank, 1, {s, t}));
  auto r = stream.transition_to(b.bank, {5, 2});
  REQUIRE(r);
  CHECK(*r == at::admission::accepted);
  const std::array<float, 1> input{.25f};
  std::array<float, 1> output{};
  for (float expected : {.25f, .25f, .25f, .375f, .5f, .625f, .75f}) {
    CHECK(stream.active_bank() == &a.bank);
    REQUIRE(stream.process(input, output).produced == 1);
    CHECK(output[0] == expected);
  }
  CHECK(stream.active_bank() == &b.bank && stream.target_bank() == nullptr &&
        stream.lifecycle() == at::phase::idle);
  REQUIRE(stream.process(input, output).produced == 1);
  CHECK(output[0] == .75f);
}
TEST_CASE("transition: equivalent admission preserves excited source candidate and plan lifetime") {
  fixture a, b;
  a.bind(1);
  b.bind(1);
  a.state[0] = {.1, .2};
  b.state[0] = {.3, .4};
  const auto before_a = a.state, before_b = b.state;
  std::array<double, 1> s{}, t{};
  transition stream;
  REQUIRE(stream.bind(a.bank, 1, {s, t}));
  CHECK(a.state == before_a);
  const auto r = stream.transition_to(b.bank, {4, 8});
  REQUIRE(r);
  CHECK(*r == at::admission::unchanged && stream.active_bank() == &a.bank &&
        stream.target_bank() == nullptr);
  CHECK(a.state == before_a && b.state == before_b);
  stream.unbind();
  CHECK(a.state == before_a && b.state == before_b);
}
TEST_CASE(
    "transition: cancellation retains target until exact source endpoint and rejects repeats") {
  fixture a, b;
  a.bind(1);
  b.bind(3);
  std::array<double, 1> s{}, t{};
  transition stream;
  REQUIRE(stream.bind(a.bank, 1, {s, t}));
  REQUIRE(stream.transition_to(b.bank, {5, 2}));
  REQUIRE(stream.cancel());
  CHECK(stream.target_bank() == nullptr);
  REQUIRE(stream.transition_to(b.bank, {5, 0}));
  const std::array<float, 1> in{.25f};
  std::array<float, 1> out{};
  REQUIRE(stream.process(in, out).produced == 1);
  CHECK(out[0] == .25f);
  REQUIRE(stream.process(in, out).produced == 1);
  CHECK(out[0] == .375f);
  CHECK(!stream.cancel(1));
  REQUIRE(stream.cancel(3));
  CHECK(!stream.cancel(3));
  for (float expected : {.375f, .3125f, .25f}) {
    CHECK(stream.target_bank() == &b.bank);
    REQUIRE(stream.process(in, out).produced == 1);
    CHECK(out[0] == expected);
  }
  CHECK(stream.target_bank() == nullptr && stream.active_bank() == &a.bank);
}
TEST_CASE("transition: window budget and output backpressure preserve state and trajectory") {
  std::array<float, 64> input{}, whole{}, split{};
  input.fill(.25f);
  fixture a, b, c, d;
  a.bind(1);
  b.bind(3);
  c.bind(1);
  d.bind(3);
  std::array<double, 1> as{}, bs{}, cs{}, ds{};
  transition first, second;
  REQUIRE(first.bind(a.bank, 1, {as, bs}));
  REQUIRE(second.bind(c.bank, 1, {cs, ds}));
  REQUIRE(first.transition_to(b.bank, {17, 3}));
  REQUIRE(second.transition_to(d.bank, {17, 3}));
  REQUIRE(first.process(input, whole).produced == 64);
  std::size_t at = 0;
  while (at < input.size()) {
    const auto weight = second.target_weight();
    CHECK(second.process(std::span(input).subspan(at), {}).why == ap::reason::need_output);
    CHECK(second.target_weight() == weight);
    const auto r =
        second.process(std::span(input).subspan(at, std::min<std::size_t>(7, 64 - at)),
                       std::span(split).subspan(at, std::min<std::size_t>(3, 64 - at)), 2);
    REQUIRE(r.produced > 0);
    CHECK(r.consumed == r.produced);
    at += r.produced;
  }
  CHECK(whole == split && a.state == c.state && b.state == d.state);
}
TEST_CASE(
    "transition: rejected admission is atomic and aliases counters and failed banks are checked") {
  fixture a, b, c;
  a.bind(1);
  b.bind(3);
  c.bind(2, 2);
  std::array<double, 1> s{}, t{};
  transition stream;
  CHECK(!at::requirements(0));
  CHECK(!at::requirements(std::numeric_limits<std::size_t>::max()));
  CHECK(!stream.bind(a.bank, 1, {s, s}));
  REQUIRE(stream.bind(a.bank, 1, {s, t}));
  CHECK(!stream.transition_to(c.bank));
  CHECK(!stream.transition_to(b.bank, {1, 0}));
  CHECK(!stream.transition_to(b.bank, {2, std::numeric_limits<std::size_t>::max()}));
  CHECK(stream.active_bank() == &a.bank && stream.target_bank() == nullptr);
  b.state[0].z1 = std::numeric_limits<double>::infinity();
  CHECK(!stream.transition_to(b.bank));
  b.bank.reset();
  REQUIRE(stream.transition_to(b.bank, {3, 0}));
  CHECK(!stream.transition_to(c.bank));
  const auto states = a.state;
  CHECK(!stream.bind(c.bank, 2, {s, t}));
  CHECK(a.state == states);
  stream.reset();
  CHECK(stream.target_bank() == nullptr && stream.active_bank() == &a.bank &&
        a.state[0] == ap::section_state{});
}
TEST_CASE("transition: float publication failures are atomic sticky and preserve borrowed banks") {
  fixture a, b;
  a.bind(2, 2);
  b.bind(3, 2);
  std::array<double, 2> s{}, t{};
  transition stream;
  REQUIRE(stream.bind(a.bank, 2, {s, t}));
  REQUIRE(stream.transition_to(b.bank, {4, 0}));
  std::array<float, 2> input{.25f, std::numeric_limits<float>::max()}, output{7, 7};
  const auto r = stream.process(input, output);
  CHECK(r.why == ap::reason::failed && r.consumed == 1 && r.produced == 0 &&
        output == std::array<float, 2>{7, 7});
  REQUIRE(r.detail);
  CHECK(r.detail->code == at::error::output_overflow);
  CHECK(stream.target_bank() == &b.bank && !stream.cancel());
  CHECK(stream.process({}, {}).why == ap::reason::failed);
  stream.reset();
  input = {.25f, std::numeric_limits<float>::quiet_NaN()};
  const auto before = a.state;
  const auto invalid = stream.process(input, output);
  CHECK(invalid.consumed == 0 && invalid.produced == 0 && a.state == before);
  stream.reset();
  CHECK(stream.process({reinterpret_cast<const float*>(s.data()), 2}, output).why ==
        ap::reason::failed);
}
