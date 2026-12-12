// Sliding-window estimators (windowed.hpp): exactly the batch estimator over the terms
// that end in the window, at every sample; following a change the cumulative estimator
// averages away; the history-too-small report; the telemetry export.
#include <cstdint>
#include <string_view>
#include <vector>

#include <vtr/stability/history.hpp>
#include <vtr/stability/streaming.hpp>
#include <vtr/stability/telemetry.hpp>
#include <vtr/stability/windowed.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::stability;

namespace {
// A seeded random walk with white noise, in integer phase units.
struct walk {
  std::uint64_t s;
  std::int64_t x = 0, y = 0;
  std::uint64_t bits() {
    std::uint64_t z = (s += 0x9e3779b97f4a7c15ull);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
    return z ^ (z >> 31);
  }
  std::int64_t next(std::int64_t white, std::int64_t rw) {
    y += static_cast<std::int64_t>(bits() % static_cast<std::uint64_t>(2 * rw + 1)) - rw;
    x += y;
    return x + static_cast<std::int64_t>(bits() % static_cast<std::uint64_t>(2 * white + 1)) -
           white;
  }
};

// The batch value over the terms ending at j in (n - window, n], from the kernel itself.
template <class Kernel, class H>
double brute(const H& h, std::uint64_t n, std::uint64_t m, std::uint64_t window,
             std::uint64_t first) {
  wide::UInt<256> sum{};
  std::uint64_t count = 0;
  for (std::uint64_t j = n + 1 >= window ? n + 1 - window : 0; j <= n; ++j) {
    if (j < first)
      continue;
    const auto t = Kernel::term(h, j, m);
    if (!t)
      continue;
    sum = sum + wide::UInt<256>(wide::square(*t));
    ++count;
  }
  if (count == 0)
    return -1;
  return Kernel::template normalize<320>(wide::Int<320>(wide::UInt<320>(sum)), m, 1, count)
      ->sqrt_to_double();
}

template <class Kernel, unsigned Moments>
void check_kernel() {
  constexpr std::size_t K = 6;
  const std::uint64_t window = 300;
  std::vector<typename history<Moments>::entry> storage(512);
  history<Moments> h(storage);
  windowed_estimator<Kernel, K> e(octaves<K>(), 1, window);
  REQUIRE(e.span() <= 512);
  walk w{11};
  for (std::uint64_t n = 0; n < 3000; ++n) {
    h.push(w.next(1000, 3));
    e.update(h);
    if (n % 97 == 0 || n == 2999)
      for (std::size_t i = 0; i < K; ++i) {
        const double want = brute<Kernel>(h, n, e.m(i), window, 0);
        const auto got = e.deviation(i);
        if (want < 0) {
          CHECK(!got.has_value());
          continue;
        }
        REQUIRE(got.has_value());
        CHECK_EQ(*got, want);
      }
  }
}
} // namespace

TEST_CASE("stability windowed: every kernel equals the batch value over its window, exactly") {
  check_kernel<kernels::adev, 0>();
  check_kernel<kernels::hdev, 0>();
  check_kernel<kernels::mdev, 1>();
  check_kernel<kernels::tdev, 1>();
  check_kernel<kernels::tie_rms, 0>();
  check_kernel<kernels::pdev, 2>();
}

TEST_CASE("stability windowed: a noise level that rises is followed within a window") {
  std::vector<history<>::entry> storage(1024);
  history<> h(storage);
  windowed_adev<1> win(octaves<1>(), 1, 500);
  adev<1> all(octaves<1>(), 1);
  walk w{5};
  for (int n = 0; n < 4000; ++n) {
    h.push(w.next(n < 3000 ? 100 : 1000, 0)); // white PM ten times larger from 3000 on
    win.update(h);
    all.update(h);
  }
  // White PM of uniform half-width a: ADEV(tau0) = sqrt(3 var) = a (var = a^2 / 3 per
  // sample, AVAR = 3 var / tau0^2 for white PM): about 1000 now.
  CHECK(*win.deviation(0) > 900 && *win.deviation(0) < 1100);
  CHECK(*all.deviation(0) < 600); // the cumulative estimate still mostly the quiet part
  CHECK_EQ(win.terms(0), 500u);
}

TEST_CASE("stability windowed: a factor wider than the history allows is reported") {
  std::vector<history<>::entry> storage(64);
  history<> h(storage);
  windowed_adev<2> e({1, 16}, 1, 40); // spans 3 + 40 and 33 + 40 > 64
  for (int n = 0; n < 200; ++n) {
    h.push(n * n);
    e.update(h);
  }
  CHECK(e.deviation(0).has_value());
  CHECK(!e.deviation(1).has_value());
  CHECK(e.variance(1).error() == error::history_too_small);
}

TEST_CASE("stability windowed: exported through telemetry like a cumulative estimator") {
  std::vector<history<>::entry> storage(64);
  history<> h(storage);
  windowed_adev<2> e({1, 2}, 1, 20);
  for (int n = 0; n < 100; ++n) {
    h.push((n * 37) % 11);
    e.update(h);
  }
  deviation_report<windowed_adev<2>> r("osc0", "wadev", e, 1000);
  std::size_t lines = 0;
  bool found = false;
  r([&](std::string_view group, std::span<const telemetry::metric> ms) {
    CHECK(group == "osc0");
    for (const auto& m : ms) {
      ++lines;
      if (m.name == std::string_view("wadev_m1_terms"))
        found = m.value == 20;
    }
  });
  CHECK_EQ(lines, 4u);
  CHECK(found);
}
