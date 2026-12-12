#include <array>
#include <limits>
#include <vtr/audio_process/cascade.hpp>
#include <vtr/testing/testing.hpp>
using namespace vtr::audio_process;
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
  REQUIRE(first.bind(co, 2, sa, wa, .4));
  REQUIRE(second.bind(co, 2, sb, wb, .4));
  auto r = first.process(input, a);
  CHECK(r.consumed == 100 && r.produced == 100);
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
  REQUIRE(filter.bind(co, 2, state, work));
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
  CHECK(!filter.bind(co, 1, {}, work));
  CHECK(state[0] == section_state{3, 4});
  REQUIRE(filter.bind(co, 1, state, work, 0));
  auto bad = co;
  bad[0].a2 = 1;
  CHECK(!filter.bind(bad, 1, state, work));
  std::array<float, 1> value{.25f}, output{};
  REQUIRE(filter.process(value, output).produced == 1);
  CHECK(output == value);
  filter.reset();
  CHECK(filter.process(value, value).produced == 1);
  filter.unbind();
  CHECK(filter.process({}, {}).detail.code == error::unbound);
}

TEST_CASE("audio-process: zero strength bypass skips overflowing wet arithmetic") {
  std::array<section_coefficients, 1> co{{{std::numeric_limits<double>::max(), 0, 0, 0, 0}}};
  std::array<section_state, 1> state{};
  std::array<double, 1> scratch{};
  cascade filter;
  REQUIRE(filter.bind(co, 1, state, scratch, 0));
  std::array<float, 1> input{2}, output{-7};
  auto r = filter.process(input, output);
  CHECK(r.produced == 1 && r.consumed == 1 && r.why != reason::failed && output == input &&
        state[0] == section_state{});
}
