// Sections in a row that keep what they remember.
#include <array>
#include <cmath>
#include <limits>
#include <type_traits>
#include <vtr/signal_filter/chain.hpp>
#include <vtr/testing/testing.hpp>
using namespace vtr::signal_filter;

namespace {
constexpr double not_a_number = std::numeric_limits<double>::quiet_NaN();
constexpr double inf = std::numeric_limits<double>::infinity();
// SciPy's butter(4, 1000, fs=8000, output='sos').
constexpr std::array<section_coefficients, 2> low{
    {{0.0102095, 0.0204190, 0.0102095, -0.855398, 0.209715}, {1, 2, 1, -1.113030, 0.574062}}};
// Notches at 50 and 60 Hz for 500 samples a second.
constexpr section_coefficients at_50{0.940809, -1.522261, 0.940809, -1.522261, 0.881619};
constexpr section_coefficients at_60{0.932961, -1.360194, 0.932961, -1.360194, 0.865923};
constexpr section_coefficients unstable{1, 0, 0, 0, 1.5};

double wave(int i) { return std::sin(0.3 * i) + 0.4 * std::sin(1.9 * i); }

// The error that `make` throws, as a value to check.
template <class Make>
bool refuses(Make make, section_error why) {
  Make volatile call = make;
  try {
    call();
  } catch (const vtr::invalid_argument& thrown) {
    return thrown.is(why);
  }
  return false;
}
} // namespace

TEST_CASE("chain: the sections run in their order, bit for bit as by hand") {
  chain<2> filter(low);
  std::array<section_state, 2> states{};
  for (int i = 0; i < 1000; ++i) {
    double by_hand = wave(i);
    for (int s = 0; s < 2; ++s) {
      const auto next = evaluate(low[s], states[s], by_hand);
      states[s] = next.next;
      by_hand = next.output;
    }
    REQUIRE(filter(wave(i)) == by_hand);
  }
  chain pair(low[0], low[1]); // the same, from single sections
  filter.reset();
  for (int i = 0; i < 100; ++i)
    REQUIRE(pair(wave(i)) == filter(wave(i)));
}
TEST_CASE("chain: reset forgets the sound, and not the count") {
  chain filter(at_50), fresh(at_50);
  for (int i = 0; i < 100; ++i)
    filter(5);
  filter(not_a_number);
  filter.reset();
  for (int i = 0; i < 100; ++i)
    REQUIRE(filter(wave(i)) == fresh(wave(i)));
  CHECK(filter.replaced() == 1);
  // What `change` goes by is forgotten too.
  filter.reset();
  REQUIRE(filter.change({at_60}));
  CHECK(filter(0) == 0);
}
TEST_CASE("chain: a change to the same sections changes nothing that is heard") {
  chain<2> changed(low), other(low);
  double off = 0;
  for (int i = 0; i < 2000; ++i) {
    if (i % 100 == 50)
      REQUIRE(changed.change(low));
    off = std::max(off, std::fabs(changed(wave(i)) - other(wave(i))));
  }
  CHECK(off < 1e-13);
}
TEST_CASE("chain: a change goes on from the sound that there was") {
  // Something steady, which both notches leave as it is, but for the roundings of their
  // coefficients: a filter that started anew would jump down and up again.
  chain filter(at_50);
  for (int i = 0; i < 1000; ++i)
    filter(1);
  REQUIRE(filter.change({at_60}));
  double off = 0;
  for (int i = 0; i < 1000; ++i)
    off = std::max(off, std::fabs(filter(1) - 1));
  CHECK(off < 1e-4);
  // And it is the other filter now: 60 Hz goes, 50 Hz stays.
  const auto left = [&](double hz) {
    double most = 0;
    for (int i = 0; i < 2000; ++i) {
      const double out = filter(std::sin(6.283185307179586 * hz * i / 500));
      most = i > 1000 ? std::max(most, std::fabs(out)) : 0;
    }
    return most;
  };
  CHECK(left(60) < 1e-4 && left(50) > 0.5);
}
TEST_CASE("chain: a sample that is no number is silence, and the sound goes on") {
  chain<2> filter(low), other(low);
  for (int i = 0; i < 300; ++i) {
    const double bad = i % 3 == 0 ? not_a_number : i % 3 == 1 ? inf : -inf;
    const bool hurt = i >= 100 && i < 106;
    REQUIRE(filter(hurt ? bad : wave(i)) == other(hurt ? 0 : wave(i)));
  }
  CHECK(filter.replaced() == 6 && other.replaced() == 0);
}
TEST_CASE("chain: a sum beyond double is counted, and leaves no trace") {
  chain filter(section_coefficients{1e200, 0, 0, -0.5, 0});
  CHECK(filter(1e200) == 0 && filter.replaced() == 1);
  CHECK(filter(1e-200) == 1);
  REQUIRE(filter.change({section_coefficients{}}));
  CHECK(filter(0.25) == 0.25);
}
TEST_CASE("chain: a filter that would grow without end is refused") {
  CHECK(refuses(+[] { (void)chain(unstable); }, section_error::unstable_poles));
  CHECK(refuses(+[] { (void)chain(low[0], unstable); }, section_error::unstable_poles));
  CHECK(refuses(
      +[] { (void)chain(section_coefficients{not_a_number, 0, 0, 0, 0}); },
      section_error::nonfinite_coefficients));
  chain<2> filter(low), other(low);
  for (int i = 0; i < 100; ++i)
    REQUIRE(filter(wave(i)) == other(wave(i)));
  const auto refused = filter.change({at_50, unstable});
  REQUIRE(!refused);
  CHECK(refused.error() == section_error::unstable_poles);
  for (int i = 100; i < 200; ++i)
    REQUIRE(filter(wave(i)) == other(wave(i))); // the old one goes on, in both sections
}
TEST_CASE("chain: a sound that has died away leaves exact silence") {
  chain<2> filter(low);
  filter(1);
  double last = 1;
  for (int i = 0; i < 20000; ++i)
    last = filter(0);
  CHECK(last == 0);
  // A resonot_a_numberce as long as a bell's, which would go through every tiny number there is.
  chain bell(section_coefficients{1, 0, 0, -1.9, 0.99});
  bell(1);
  bool tiny = false;
  for (int i = 0; i < 300000; ++i) {
    last = bell(0);
    tiny = tiny || (last != 0 && std::fabs(last) < 1e-200);
  }
  CHECK(last == 0 && !tiny);
}
TEST_CASE("chain: no call can throw, and nothing owns memory") {
  chain<2> filter(low);
  CHECK(noexcept(filter(1.0)) && noexcept(filter.change(low)) && noexcept(filter.reset()));
  CHECK(std::is_trivially_copyable_v<chain<2>>);
}
