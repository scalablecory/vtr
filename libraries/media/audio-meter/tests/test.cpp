#include <array>
#include <cmath>
#include <limits>
#include <string>
#include <type_traits>
#include <vtr/audio_meter/meter.hpp>
#include <vtr/testing/error_texts.hpp>
#include <vtr/testing/testing.hpp>
using namespace vtr::audio_meter;

TEST_CASE("meter: each error has a text of its own") {
  CHECK_EQ(vtr::testing::error_text_fault(error::unbound, error::no_loudness), "");
  CHECK_EQ(std::string(domain_of(error::unbound).name), "audio-meter");
  CHECK(to_errc(error::unbound) == vtr::errc::invalid_argument);
}

TEST_CASE("meter: contradictory finite caller state rejects all channels atomically") {
  std::array<channel_state, 2> state{};
  processor meter;
  REQUIRE(meter.bind(2, state));
  const std::array<float, 2> input{.25f, .5f};
  for (unsigned i = 0; i < 5; ++i) {
    meter.reset();
    state[1].count = 1;
    state[1].peak = 1;
    if (i == 1) {
      state[1].squares = 1;
      state[1].over_unity = 1;
    }
    if (i == 2) {
      state[1].peak = 2;
      state[1].squares = 4;
      state[1].sum = 2;
    }
    if (i == 3) {
      state[1].squares = .5;
      state[1].sum = .5;
    }
    if (i == 4) {
      state[1].squares = 1;
      state[1].sum = 0;
    }
    const auto before = state;
    CHECK(!valid(state[1]));
    CHECK(!meter.read(1));
    const auto r = meter.process(input);
    REQUIRE(!r);
    CHECK(r.error().code == error::invalid_state);
    CHECK(state == before);
  }
}
TEST_CASE("meter: float32 extremes and cancellation match long double moments") {
  static_assert(!std::is_copy_constructible_v<processor>);
  for (float level :
       {std::numeric_limits<float>::max(), 1.f, 1e-20f, std::numeric_limits<float>::denorm_min()}) {
    std::array<channel_state, 2> state{};
    processor meter;
    REQUIRE(meter.bind(2, state));
    long double sum = 0, squares = 0, peak = 0;
    std::uint64_t over = 0;
    for (unsigned n = 0; n < 20001; ++n) {
      const float x = n % 4 == 0 ? level : (n % 4 == 1 ? -level : level * 1e-4f);
      std::array<float, 2> frame{x, -x};
      REQUIRE(meter.process(frame));
      sum += x;
      squares += static_cast<long double>(x) * x;
      peak = std::max(peak, std::abs(static_cast<long double>(x)));
      over += std::abs(x) > 1;
    }
    const auto r = meter.read(0), s = meter.read(1);
    REQUIRE(r && s);
    const auto rms = std::sqrt(squares / 20001);
    CHECK(std::abs(static_cast<long double>(r->rms) - rms) <= rms * 2e-12L);
    CHECK(std::abs(static_cast<long double>(r->dc) - sum / 20001) <= peak * 2e-12L);
    CHECK(r->sample_peak == peak && r->count == 20001 && r->over_unity == over);
    CHECK(r->rms == s->rms && r->dc == -s->dc);
    meter.reset();
    REQUIRE(meter.read(0));
    CHECK(meter.read(0)->count == 0);
  }
}
TEST_CASE("meter: invalid frames states aliases and exhausted counts are atomic and nonsticky") {
  std::array<channel_state, 2> state{};
  processor meter;
  REQUIRE(meter.bind(2, state));
  std::array<float, 2> frame{.25f, .5f};
  REQUIRE(meter.process(frame));
  const auto before = state;
  frame[1] = std::numeric_limits<float>::infinity();
  const auto bad = meter.process(frame);
  REQUIRE(!bad);
  CHECK(bad.error().code == error::nonfinite_input && bad.error().channel == 1);
  CHECK(state == before);
  frame[1] = .5f;
  REQUIRE(meter.process(frame));
  state[1].count = std::numeric_limits<std::uint64_t>::max();
  const auto exhausted = state;
  const auto r = meter.process(frame);
  REQUIRE(!r);
  CHECK(r.error().code == error::count_overflow);
  CHECK(state == exhausted);
  state[1].squares = -1;
  CHECK(!meter.process(frame));
  CHECK(!meter.read(1));
  meter.reset();
  CHECK(!meter.process(std::span(frame).first(1)));
  CHECK(!meter.process({reinterpret_cast<const float*>(state.data()), 2}));
  CHECK(!meter.process({reinterpret_cast<const float*>(&meter), 2}));
  const auto bound = meter.channels();
  CHECK(!meter.bind(0, state));
  CHECK(meter.channels() == bound);
  CHECK(!meter.bind(3, state));
  CHECK(!requirements(std::numeric_limits<std::size_t>::max()));
  meter.unbind();
  CHECK(!meter.process(frame));
}
