#include <array>
#include <cmath>
#include <limits>
#include <vtr/audio_process/cascade.hpp>
#include <vtr/testing/error_texts.hpp>
#include <vtr/testing/testing.hpp>
using namespace vtr::audio_process;

TEST_CASE("cascade: each error has a text of its own") {
  CHECK_EQ(vtr::testing::error_text_fault(error::unbound, error::stage_failure), "");
}

// Pay-for-use: the cascade without a stage holds its own fields and nothing for the
// stage or its detail.
struct stage_free_fields {
  std::span<const section_coefficients> coefficients;
  std::span<section_state> states;
  std::span<double> scratch;
  std::size_t channels;
  double strength, gain;
  phase lifecycle;
  fault failure;
};
static_assert(sizeof(cascade) == sizeof(stage_free_fields));
static_assert(alignof(cascade) == alignof(stage_free_fields));
static_assert(std::is_empty_v<fault_context<no_stage_detail>>); // so `progress` has no detail
TEST_CASE("audio-process: selected double publisher preserves finite headroom and array calls") {
  const std::array<section_coefficients, 1> co{{{2, 0, 0, 0, 0}}};
  std::array<section_state, 1> state{};
  std::array<double, 1> scratch{}, output{};
  basic_cascade<no_stage, double> bank;
  REQUIRE(bank.bind(co, 1, {state, scratch}));
  const std::array<float, 1> input{std::numeric_limits<float>::max()};
  auto r = bank.process(input, output);
  CHECK(r.produced == 1 && r.consumed == 1 && output[0] == 2. * input[0]);
  CHECK(bank.ready() && bank.channels() == 1);
  r = bank.process({reinterpret_cast<const float*>(output.data()), 1}, output);
  CHECK(r.why == reason::failed && r.detail.code == error::alias && r.consumed == 0);
  CHECK(!bank.ready());
  bank.reset();
  CHECK(bank.ready());
}
struct test_stage {
  std::size_t* calls = nullptr;
  bool residual = false, fail = false;
  bool valid(std::size_t c) const noexcept { return c == 1 && calls; }
  bool aliases(const void* p, std::size_t n) const noexcept {
    return vtr::memory_overlaps(p, n, calls, sizeof(*calls));
  }
  void reset() noexcept {
    if (calls)
      *calls = 0;
  }
  std::expected<void, fault> process(std::span<double> frame) noexcept {
    ++*calls;
    if (fail)
      return std::unexpected(fault{error::stage_failure});
    frame[0] = residual ? (frame[0] - 1) * 1073741824. : frame[0] * 3;
    return {};
  }
};
TEST_CASE(
    "audio-process: optional wet stage runs before blend and preserves binary64 intermediates") {
  std::array<section_coefficients, 1> co{{{1 + 0x1p-30, 0, 0, 0, 0}}};
  std::array<section_state, 1> state{};
  std::array<double, 1> work{};
  std::size_t calls = 0;
  basic_cascade<test_stage> f;
  REQUIRE(f.bind(co, 1, {state, work}, 1, 1, {&calls, true, false}));
  std::array<float, 1> in{1}, out{7};
  auto p = f.process(in, out);
  CHECK(p.produced == 1 && out[0] == 1 && calls == 1); // A float32 intermediate would produce zero.
  co[0].b0 = 2;
  REQUIRE(f.bind(co, 1, {state, work}, .5, .5, {&calls, false, false}));
  in[0] = .25f;
  REQUIRE(f.process(in, out).produced == 1);
  CHECK(out[0] == .4375f);
  CHECK(f.process(in, {}).why == reason::need_output && calls == 1);
}
TEST_CASE(
    "audio-process: optional stage failures are atomic sticky and bypassed at zero strength") {
  std::array<section_coefficients, 1> co{};
  std::array<section_state, 1> state{};
  std::array<double, 1> work{};
  std::size_t calls = 0;
  basic_cascade<test_stage> f;
  CHECK(!f.bind(co, 1, {state, work}, 1, 1, {}));
  REQUIRE(f.bind(co, 1, {state, work}, 1, 1, {&calls, false, true}));
  std::array<float, 1> in{2}, out{7};
  auto p = f.process(in, out);
  CHECK(p.consumed == 1 && p.produced == 0 && out[0] == 7 &&
        p.detail.code == error::stage_failure && calls == 1);
  CHECK(f.process(in, out).why == reason::failed && calls == 1);
  co[0].b0 = std::numeric_limits<double>::max();
  REQUIRE(f.bind(co, 1, {state, work}, 0, 1, {&calls, false, true}));
  p = f.process(in, out);
  CHECK(p.produced == 1 && out == in && calls == 0 && state[0] == section_state{});
}
TEST_CASE("audio-process: caller storage many sections and partition invariance") {
  std::array<section_coefficients, 17> co{};
  for (auto& c : co)
    c.b0 = 1.0009765625;
  std::array<section_state, 34> sa{}, sb{};
  std::array<double, 2> wa{}, wb{};
  std::array<float, 200> input{}, a{}, b{};
  for (std::size_t i = 0; i < input.size(); ++i)
    input[i] = static_cast<float>(i % 17) / 32;
  cascade first, second;
  REQUIRE(first.bind(co, 2, {sa, wa}, .4));
  REQUIRE(second.bind(co, 2, {sb, wb}, .4));
  auto r = first.process(input, a);
  CHECK(r.consumed == 100 && r.produced == 100);
  long double gain = 1;
  for (unsigned i = 0; i < 17; ++i)
    gain *= 1.0009765625L;
  for (std::size_t i = 0; i < input.size(); ++i)
    CHECK(std::abs(static_cast<long double>(a[i]) - ((.6L + .4L * gain) * input[i])) < 1e-7L);
  std::size_t in = 0, out = 0;
  for (std::size_t call = 0; out < 100 && call < 10000; ++call) {
    auto n = std::min<std::size_t>(1 + call % 19, 100 - in),
         m = std::min<std::size_t>(call % 13, 100 - out);
    r = second.process(std::span(input).subspan(2 * in, 2 * n),
                       std::span(b).subspan(2 * out, 2 * m), call % 11);
    REQUIRE(r.why != reason::failed);
    in += r.consumed;
    out += r.produced;
  }
  CHECK(in == 100 && out == 100 && a == b && sa == sb);
  const auto before = sa;
  CHECK(first.process(input, {}, 100).why == reason::need_output);
  CHECK(before == sa);
}
TEST_CASE("audio-process: frame atomic failure counts sticky fault and reset") {
  const std::array<section_coefficients, 1> co{{{2, 0, 0, 0, 0}}};
  std::array<section_state, 2> state{};
  std::array<double, 2> work{};
  cascade filter;
  REQUIRE(filter.bind(co, 2, {state, work}));
  std::array<float, 4> input{.1f, .2f, .3f, std::numeric_limits<float>::max()}, out{7, 7, 7, 7};
  auto r = filter.process(input, out);
  CHECK(r.why == reason::failed && r.consumed == 2 && r.produced == 1);
  CHECK(r.detail.code == error::output_overflow && r.detail.channel == 1 && out[2] == 7 &&
        out[3] == 7);
  CHECK(filter.process({}, {}).detail.code == error::output_overflow);
  filter.reset();
  input[3] = std::numeric_limits<float>::quiet_NaN();
  out.fill(7);
  r = filter.process(input, out);
  CHECK(r.consumed == 1 && r.produced == 1 && r.detail.code == error::nonfinite_input);
}
TEST_CASE("audio-process: bind rejection is atomic and memory sizes are checked") {
  cascade filter;
  std::array<section_coefficients, 1> co{};
  std::array<section_state, 1> state{{{3, 4}}};
  std::array<double, 1> work{};
  CHECK(!requirements(0, 1));
  CHECK(!requirements(std::numeric_limits<std::size_t>::max(), 2));
  CHECK(!filter.bind(co, 1, {{}, work}));
  CHECK(state[0] == section_state{3, 4});
  REQUIRE(filter.bind(co, 1, {state, work}, 0));
  auto bad = co;
  bad[0].a2 = 1;
  CHECK(!filter.bind(bad, 1, {state, work}));
  std::array<float, 1> value{.25f}, output{};
  REQUIRE(filter.process(value, output).produced == 1);
  CHECK(output == value);
  filter.reset();
  CHECK(filter.process(value, value).produced == 1);
  filter.unbind();
  CHECK(filter.process({}, {}).detail.code == error::unbound);
}

TEST_CASE("audio-process: a workspace is as large as requirements says, and a lasting one binds") {
  workspace<3, 2> memory;
  const auto need = requirements(2, 3);
  REQUIRE(need);
  const workspace_view view = memory;
  CHECK_EQ(view.states.size(), need->states);
  CHECK_EQ(view.scratch.size(), need->scratch);
  const std::array<section_coefficients, 3> co{};
  cascade filter;
  CHECK(filter.bind(co, 2, memory));
  CHECK(!std::is_convertible_v<workspace<3, 2>, workspace_view>);
}

TEST_CASE("audio-process: zero strength bypass skips overflowing wet arithmetic") {
  std::array<section_coefficients, 1> co{{{std::numeric_limits<double>::max(), 0, 0, 0, 0}}};
  std::array<section_state, 1> state{};
  std::array<double, 1> scratch{};
  cascade filter;
  REQUIRE(filter.bind(co, 1, {state, scratch}, 0));
  std::array<float, 1> input{2}, output{-7};
  auto r = filter.process(input, output);
  CHECK(r.produced == 1 && r.consumed == 1 && r.why != reason::failed && output == input &&
        state[0] == section_state{});
}

TEST_CASE("audio-process: alias malformed frames failed rebind and caller canaries") {
  const std::array<section_coefficients, 1> co{{{.5, .25, 0, -.25, 0}}};
  std::array<section_state, 4> states{};
  states.front() = {123, 123};
  states.back() = {456, 456};
  std::array<double, 4> scratch{123, 0, 0, 456};
  cascade filter;
  REQUIRE(filter.bind(co, 2, {std::span(states).subspan(1, 2), std::span(scratch).subspan(1, 2)}));
  std::array<float, 6> samples{.25f, .5f, .75f, 1, .5f, .25f};
  const auto before = samples;
  auto r = filter.process(std::span(samples).first(4), std::span(samples).subspan(1, 4));
  CHECK(r.detail.code == error::alias && r.consumed == 0 && r.produced == 0 && samples == before);
  filter.reset();
  std::array<float, 4> out{};
  r = filter.process(std::span(samples).first(3), out);
  CHECK(r.detail.code == error::malformed_view && r.consumed == 0);
  filter.reset();
  REQUIRE(filter.process(std::span(samples).first(2), out).produced == 1);
  const auto excited = states;
  auto bad = co;
  bad[0].a2 = 1;
  CHECK(!filter.bind(bad, 2, {std::span(states).subspan(1, 2), std::span(scratch).subspan(1, 2)}));
  CHECK(states == excited && filter.lifecycle() == phase::open);
  CHECK(states.front() == section_state{123, 123} && states.back() == section_state{456, 456} &&
        scratch.front() == 123 && scratch.back() == 456);
}
