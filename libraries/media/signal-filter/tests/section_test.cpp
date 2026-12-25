#include <array>
#include <cmath>
#include <limits>
#include <vtr/signal_filter/section.hpp>
#include <vtr/signal_filter/settling.hpp>
#include <vtr/testing/error_texts.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr::signal_filter;

TEST_CASE("section: each error has a text of its own") {
  CHECK_EQ(vtr::testing::error_text_fault(section_error::nonfinite_coefficients,
                                          section_error::arithmetic_overflow),
           "");
}

TEST_CASE("signal-filter: identity and constexpr agree with runtime") {
  constexpr auto result = [] {
    section_state state{};
    return advance({}, state, .25).value();
  }();
  static_assert(result == .25);
  static_assert(sizeof(section_state) == 2 * sizeof(double));
  section_state state{};
  REQUIRE(advance({}, state, .25).value() == result);
  CHECK(state == section_state{});
}
TEST_CASE("settling: the slowest pole of all sections says how long, and none is at once") {
  const auto near = [](double one, double two) { return std::fabs(one / two - 1) < 1e-9; };
  const double at = std::exp(-0.01); // falls to 1/e in 100 samples
  const section_coefficients slow{.a1 = -at}, quick{.a1 = 0.5}, pair{.a1 = -at, .a2 = at * at};
  CHECK_EQ(time_constant(std::array{section_coefficients{.b1 = 1}}), 0.0);
  CHECK(near(time_constant(std::array{slow}), 100));
  CHECK(near(time_constant(std::array{quick, slow, quick}), 100));
  CHECK(near(time_constant(std::array{pair}), 100)); // two poles at an angle, as far out
  CHECK(near(time_constant(std::array{section_coefficients{.a1 = at}}), 100));
  // So wide a filter that its pole is 1 when it is rounded.
  CHECK(std::isinf(time_constant(std::array{section_coefficients{.a1 = -2, .a2 = 1}})));
}
TEST_CASE("signal-filter: strict stored coefficient stability and special values") {
  const double up = std::nextafter(1., 2.), down = std::nextafter(1., 0.);
  CHECK(validate({1, 0, 0, 1, 0}).error() == section_error::unstable_poles);
  CHECK(validate({1, 0, 0, -1, 0}).error() == section_error::unstable_poles);
  CHECK(validate({1, 0, 0, 0, 1}).error() == section_error::unstable_poles);
  CHECK(validate({1, 0, 0, 0, -1}).error() == section_error::unstable_poles);
  CHECK(validate({1, 0, 0, down, 0}));
  CHECK(!validate({1, 0, 0, up, 0}));
  // 1+a2 rounds down to 1 but its exact value is greater; a1=1 is stable.
  CHECK(validate({1, 0, 0, 1, 0x1p-54}));
  CHECK(!validate({1, 0, 0, 1, -0x1p-54}));
  for (double x :
       {std::numeric_limits<double>::infinity(), std::numeric_limits<double>::quiet_NaN()}) {
    CHECK(validate({x, 0, 0, 0, 0}).error() == section_error::nonfinite_coefficients);
    CHECK(validate({1, 0, 0, x, 0}).error() == section_error::nonfinite_coefficients);
  }
}
TEST_CASE("signal-filter: independent long double recurrence accuracy") {
  const section_coefficients c{.125, .0625, .03125, -1.5, .5625};
  section_state state{};
  long double x1 = 0, x2 = 0, y1 = 0, y2 = 0;
  for (unsigned i = 0; i < 4096; ++i) {
    const double x = static_cast<double>(static_cast<int>((i * 73 + 19) % 257) - 128) / 256;
    const long double expected = .125L * x + .0625L * x1 + .03125L * x2 + 1.5L * y1 - .5625L * y2;
    const auto actual = advance(c, state, x);
    REQUIRE(actual);
    CHECK(std::abs(static_cast<long double>(*actual) - expected) < 2e-14L);
    x2 = x1;
    x1 = x;
    y2 = y1;
    y1 = expected;
  }
}
TEST_CASE("signal-filter: checked errors leave state unchanged") {
  section_state state{1, 2};
  const auto before = state;
  CHECK(advance({1, 0, 0, 0, 1}, state, 1).error() == section_error::unstable_poles);
  CHECK(state == before);
  CHECK(advance({}, state, std::numeric_limits<double>::quiet_NaN()).error() ==
        section_error::nonfinite_input);
  CHECK(state == before);
  CHECK(advance({std::numeric_limits<double>::max(), 0, 0, 0, 0}, state, 2).error() ==
        section_error::arithmetic_overflow);
  CHECK(state == before);
  state.z1 = std::numeric_limits<double>::infinity();
  CHECK(advance({}, state, 1).error() == section_error::nonfinite_state);
}
TEST_CASE("signal-filter: state projection matches direct recurrence history") {
  const section_coefficients c{.5, .25, .125, -.5, .125};
  section_history history{.2, .3, .4, .5};
  auto mapped = project_state(c, history);
  REQUIRE(mapped);
  const double x = .6;
  const long double expected =
      .5L * x + .25L * history.x1 + .125L * history.x2 + .5L * history.y1 - .125L * history.y2;
  CHECK(std::abs(static_cast<long double>(evaluate(c, *mapped, x).output) - expected) < 1e-16L);
  record(history, x, static_cast<double>(expected));
  CHECK(history.x1 == x && history.x2 == .2 && history.y2 == .4);
  history.x1 = std::numeric_limits<double>::quiet_NaN();
  CHECK(project_state(c, history).error() == section_error::nonfinite_history);
}

TEST_CASE("signal-filter: every nonfinite coefficient and history field is diagnosed") {
  constexpr std::array<double section_coefficients::*, 5> members{
      &section_coefficients::b0, &section_coefficients::b1, &section_coefficients::b2,
      &section_coefficients::a1, &section_coefficients::a2};
  for (auto member : members)
    for (double bad :
         {std::numeric_limits<double>::infinity(), -std::numeric_limits<double>::infinity(),
          std::numeric_limits<double>::quiet_NaN()}) {
      section_coefficients co{};
      co.*member = bad;
      section_state state{.25, .5};
      CHECK(validate(co).error() == section_error::nonfinite_coefficients);
      CHECK(advance(co, state, 1).error() == section_error::nonfinite_coefficients);
      CHECK(state == section_state{.25, .5});
    }
  constexpr std::array<double section_history::*, 4> history_members{
      &section_history::x1, &section_history::x2, &section_history::y1, &section_history::y2};
  for (auto member : history_members) {
    section_history history{};
    history.*member = std::numeric_limits<double>::infinity();
    CHECK(project_state({}, history).error() == section_error::nonfinite_history);
  }
}

TEST_CASE("signal-filter: projection overflow and subnormal arithmetic stay explicit") {
  const section_coefficients huge{1, std::numeric_limits<double>::max(), 0, 0, 0};
  CHECK(project_state(huge, {2, 0, 0, 0}).error() == section_error::arithmetic_overflow);
  CHECK(project_state({1, 0, 0, 0, 1}, {}).error() == section_error::unstable_poles);
  section_state state{};
  const auto result = advance({}, state, 0x1p-1040);
  REQUIRE(result);
  CHECK(*result == 0x1p-1040);
  state.z2 = std::numeric_limits<double>::infinity();
  CHECK(advance({}, state, 1).error() == section_error::nonfinite_state);
  CHECK(state.z1 == 0 && std::isinf(state.z2));
}

TEST_CASE("signal-filter: projected state preserves subsequent recurrence samples") {
  const section_coefficients co{.5, .25, .125, -.5, .125};
  section_history history{.2, .3, .4, .5};
  const auto projected = project_state(co, history);
  REQUIRE(projected);
  auto state = *projected;
  for (double input : {.6, .1, -.4}) {
    const long double expected = .5L * input + .25L * history.x1 + .125L * history.x2 +
                                 .5L * history.y1 - .125L * history.y2;
    const auto actual = advance(co, state, input);
    REQUIRE(actual);
    CHECK(std::abs(static_cast<long double>(*actual) - expected) < 1e-15L);
    record(history, input, static_cast<double>(expected));
  }
  CHECK(history.x1 == -.4 && history.x2 == .1);
}
