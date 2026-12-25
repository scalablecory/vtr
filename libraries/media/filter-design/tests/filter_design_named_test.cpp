// The named filters against the analog filters they stand for, in long double.
#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <limits>
#include <numbers>
#include <span>
#include <vtr/filter_design/bands.hpp>
#include <vtr/filter_design/named.hpp>
#include <vtr/filter_design/response.hpp>
#include <vtr/testing/testing.hpp>
using namespace vtr::filter_design;

namespace {
using number = std::complex<long double>;
constexpr long double pi = std::numbers::pi_v<long double>;
constexpr double not_a_number = std::numeric_limits<double>::quiet_NaN();
constexpr double inf = std::numeric_limits<double>::infinity();
constexpr std::array rates{8000., 44100., 48000., 96000., 192000.};

// What a section does to a tone, and how much the evaluation magnifies a rounding of the
// coefficients.
struct measured {
  number response;
  long double condition;
};
measured at(const section& c, double rate, double hz) {
  const auto z = std::polar(1.L, -2 * pi * hz / rate);
  const long double b0 = c.b0, b1 = c.b1, b2 = c.b2, a1 = c.a1, a2 = c.a2;
  const auto over = b0 + z * (b1 + z * b2), under = 1.L + z * (a1 + z * a2);
  return {over / under, (std::abs(b0) + std::abs(b1) + std::abs(b2) +
                         std::abs(over / under) * (1 + std::abs(a1) + std::abs(a2))) /
                            std::abs(under)};
}
// The analog frequency that the transform lays on `hz`, where the pitch of the filter is 1.
number analog(double rate, double pitch, double hz) {
  return {0, std::tan(pi * hz / rate) / std::tan(pi * pitch / rate)};
}
// Checks one filter against its analog formula over the whole range of pitches.
template <class Make, class Formula>
void compare(Make make, Formula formula) {
  for (const double rate : rates)
    for (const double part : {0.0005, 0.02, 0.1, 0.3, 0.49})
      for (const double q : {0.3, 0.7071, 4., 30.}) {
        const double pitch = rate * part;
        const auto made = make(rate, pitch, q);
        REQUIRE(made);
        for (const double times : {0.01, 0.3, 0.9, 1., 1.05, 3., 40.}) {
          const double hz = pitch * times;
          if (hz >= rate / 2)
            continue;
          const auto got = at(*made, rate, hz);
          const number expected = formula(analog(rate, pitch, hz), static_cast<long double>(q));
          CHECK(std::abs(got.response - expected) <
                16 * std::numeric_limits<double>::epsilon() * got.condition);
        }
      }
}
} // namespace

TEST_CASE("named: low-pass, high-pass, band-pass and notch are their analog filters") {
  compare([](double r, double hz, double q) { return low_pass(r, {.hz = hz, .q = q}); },
          [](number s, long double q) { return 1.L / (s * s + s / q + 1.L); });
  compare([](double r, double hz, double q) { return high_pass(r, {.hz = hz, .q = q}); },
          [](number s, long double q) { return s * s / (s * s + s / q + 1.L); });
  compare([](double r, double hz, double q) { return band_pass(r, {.hz = hz, .q = q}); },
          [](number s, long double q) { return s / q / (s * s + s / q + 1.L); });
  compare([](double r, double hz, double q) { return notch(r, {.hz = hz, .q = q}); },
          [](number s, long double q) { return (s * s + 1.L) / (s * s + s / q + 1.L); });
}
TEST_CASE("named: shelves and the peak are their analog filters, up and down") {
  for (const double db : {-24., -3., 0., 6., 40.}) {
    const long double a = std::pow(10.L, static_cast<long double>(db) / 40), root = std::sqrt(a);
    compare(
        [=](double r, double hz, double q) { return low_shelf(r, {.hz = hz, .q = q, .db = db}); },
        [=](number s, long double q) {
          return a * (s * s + root / q * s + a) / (a * s * s + root / q * s + 1.L);
        });
    compare(
        [=](double r, double hz, double q) { return high_shelf(r, {.hz = hz, .q = q, .db = db}); },
        [=](number s, long double q) {
          return a * (a * s * s + root / q * s + 1.L) / (s * s + root / q * s + a);
        });
    compare([=](double r, double hz, double q) { return peaking(r, {.hz = hz, .q = q, .db = db}); },
            [=](number s, long double q) {
              return (s * s + a / q * s + 1.L) / (s * s + s / (a * q) + 1.L);
            });
  }
}
TEST_CASE("named: a Butterworth of each order falls off as its formula says") {
  const auto check = [](const auto& sections, double rate, double pitch, bool low) {
    REQUIRE(sections);
    for (const double times : {0.1, 0.5, 1., 2., 5.}) {
      const auto w = std::abs(analog(rate, pitch, pitch * times));
      const auto order = 2 * static_cast<long double>(sections->size());
      const auto expected = 1 / std::sqrt(1 + std::pow(low ? w : 1 / w, 2 * order));
      long double got = 1;
      for (const auto& one : *sections)
        got *= std::abs(at(one, rate, pitch * times).response);
      CHECK(std::abs(got / expected - 1) < 1e-9L);
    }
  };
  for (const double rate : rates) {
    const double pitch = rate / 30;
    check(butterworth_low_pass<2>(rate, pitch), rate, pitch, true);
    check(butterworth_low_pass<4>(rate, pitch), rate, pitch, true);
    check(butterworth_low_pass<16>(rate, pitch), rate, pitch, true);
    check(butterworth_high_pass<2>(rate, pitch), rate, pitch, false);
    check(butterworth_high_pass<6>(rate, pitch), rate, pitch, false);
    check(butterworth_high_pass<16>(rate, pitch), rate, pitch, false);
  }
  CHECK(!butterworth_low_pass<4>(48000, 24000) && !butterworth_high_pass<4>(48000, 0));
}
TEST_CASE("named: the defaults of a cut are the Butterworth of the second order") {
  const auto plain = low_pass(48000, {.hz = 1000});
  const auto named = butterworth_low_pass<2>(48000, 1000);
  REQUIRE(plain && named);
  CHECK(std::fabs(response_db(*plain, 48000, 1000) + 3.0102999566398120) < 1e-10);
  CHECK(std::fabs(response_db(*named, 48000, 1000) + 3.0102999566398120) < 1e-10);
}
TEST_CASE("named: impossible settings are refused by every filter") {
  using single = std::expected<section, error> (*)(double, cut) noexcept;
  using raising = std::expected<section, error> (*)(double, boost) noexcept;
  for (const double hz : {0., -5., 24000., 30000., not_a_number, inf}) {
    for (const single make :
         {single(low_pass), single(high_pass), single(band_pass), single(notch)})
      CHECK(make(48000, {.hz = hz}) == std::unexpected(error::invalid_parameter));
    for (const raising make : {raising(low_shelf), raising(high_shelf), raising(peaking)})
      CHECK(!make(48000, {.hz = hz, .db = 3}));
  }
  for (const double q : {0., -1., not_a_number, inf})
    CHECK(low_pass(48000, {.hz = 100, .q = q}) == std::unexpected(error::invalid_parameter) &&
          low_shelf(48000, {.hz = 100, .q = q}) == std::unexpected(error::invalid_parameter));
  for (const double db : {120.5, -120.5, not_a_number, inf})
    CHECK(!low_shelf(48000, {.hz = 100, .db = db}) && !high_shelf(48000, {.hz = 100, .db = db}));
  CHECK(low_shelf(48000, {.hz = 100, .db = 120}) && high_shelf(48000, {.hz = 100, .db = -120}));
  for (const double rate : {0., -48000., not_a_number, inf})
    CHECK(!notch(rate, {.hz = 50}));
}
TEST_CASE("bilinear: the pitch that is kept is that of the analog filter, exactly") {
  // One resonance and a zero, so that size and phase both tell.
  const double w = 2 * std::numbers::pi * 9000;
  const std::array<double, 3> b{1, 0.3 / w, 0.1 / (w * w)}, a{1, 0.4 / w, 1 / (w * w)};
  const auto formula = [&](long double hz) {
    const number s{0, 2 * pi * hz};
    return (1.L + s * (static_cast<long double>(b[1]) + s * static_cast<long double>(b[2]))) /
           (1.L + s * (static_cast<long double>(a[1]) + s * static_cast<long double>(a[2])));
  };
  for (const double rate : {44100., 48000., 192000.}) {
    const auto kept = bilinear(b, a, rate, keep{9000}), plain = bilinear(b, a, rate);
    REQUIRE(kept && plain);
    CHECK(std::abs(at(*kept, rate, 9000).response - formula(9000)) < 1e-9L);
    CHECK(std::abs(at(*plain, rate, 9000).response - formula(9000)) > 1e-3L);
  }
  const auto first = bilinear({1, 0, 0}, {1, 1 / w, 0}, 48000, keep{9000}, true);
  REQUIRE(first);
  CHECK(std::abs(at(*first, 48000, 9000).response - 1.L / number(1, 1)) < 1e-9L);
  for (const double hz : {0., -1., 24000., not_a_number})
    CHECK(bilinear(b, a, 48000, keep{hz}) == std::unexpected(error::invalid_parameter));
  CHECK(!bilinear(b, a, inf, keep{100}));
}
TEST_CASE("response: agrees with the sections as they are defined, down to 1 Hz") {
  const auto shelf = low_shelf(192000, {.hz = 20, .db = 9});
  const auto deep = high_pass(192000, {.hz = 10});
  const auto high = peaking(192000, {.hz = 90000, .q = 3, .db = -20});
  REQUIRE(shelf && deep && high);
  const std::array all{*shelf, *deep, *high};
  for (const double hz : {1., 5., 20., 300., 5000., 90000., 95999.}) {
    long double sum = 0;
    for (const auto& one : all)
      sum += 20 * std::log10(std::abs(at(one, 192000, hz).response));
    CHECK(std::fabs(response_db(all, 192000, hz) - static_cast<double>(sum)) < 1e-6);
  }
  CHECK(response_db(std::span<const section>{}, 48000, 100) == 0);
}
TEST_CASE("response: is what a tone comes out with") {
  const auto one = low_pass(8000, {.hz = 500, .q = 2});
  REQUIRE(one);
  for (const double hz : {100., 500., 1500.}) {
    vtr::signal_filter::section_state state;
    double power = 0;
    for (int i = 0; i < 16000; ++i) {
      const auto out =
          vtr::signal_filter::advance(*one, state, std::sin(2 * std::numbers::pi * hz * i / 8000));
      REQUIRE(out);
      power += i >= 8000 ? *out * *out / 8000 : 0; // whole turns of the tone
    }
    CHECK(std::fabs(10 * std::log10(2 * power) - response_db(*one, 8000, hz)) < 1e-6);
  }
}
TEST_CASE("response: a tone that is taken away, and a rate that is none") {
  const auto hum = notch(48000, {.hz = 50, .q = 10});
  REQUIRE(hum);
  CHECK(response_db(*hum, 48000, 50) < -180);
  CHECK(response_db(*hum, 48000, 47000) == response_db(*hum, 48000, 1000));
  for (const double rate : {0., -48000., not_a_number})
    CHECK(std::isnan(response_db(*hum, rate, 1000)));
}
