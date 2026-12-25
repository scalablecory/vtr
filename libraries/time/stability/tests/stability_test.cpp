#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <vtr/stability/davar.hpp>
#include <vtr/stability/gcodev.hpp>
#include <vtr/stability/history.hpp>
#include <vtr/stability/holdover.hpp>
#include <vtr/stability/mtie.hpp>
#include <vtr/stability/streaming.hpp>
#include <vtr/stability/telemetry.hpp>
#include <vtr/stability/theo.hpp>
#include <vtr/stability/total.hpp>
#include <vtr/testing/error_texts.hpp>
#include <vtr/testing/testing.hpp>

#include "series.hpp"

using namespace vtr;
using namespace vtr::stability;
using namespace stability_test;

TEST_CASE("stability: each error has a text of its own") {
  CHECK_EQ(testing::error_text_fault(error::too_few_samples, error::history_too_small), "");
}

namespace {

constexpr std::array<std::uint64_t, 7> golden_m{1, 2, 3, 5, 8, 16, 42};

const golden* find(const char* name, std::uint64_t m) {
  for (const auto& g : goldens)
    if (std::strcmp(g.name, name) == 0 && g.m == m)
      return &g;
  return nullptr;
}

template <std::size_t W>
ratio<1024> widen(const ratio<W>& r) {
  return {wide::Int<1024>(r.num), wide::UInt<1024>(r.den)};
}
ratio<1024> expected_ratio(const golden& g) {
  return {wide::Int<1024>::from_decimal(g.num), wide::UInt<1024>::from_decimal(g.den)};
}

// Exact agreement with the reference value.
template <std::size_t W>
bool exactly(const result<ratio<W>>& r, const char* name, std::uint64_t m) {
  const golden* g = find(name, m);
  if (!g || !r) {
    std::printf("  %s m=%llu: %s\n", name, static_cast<unsigned long long>(m),
                g ? "estimator returned an error" : "no golden row");
    return false;
  }
  const bool ok = same_value(widen(*r), expected_ratio(*g));
  if (!ok)
    std::printf("  %s m=%llu: got %.17g, want %.17g\n", name, static_cast<unsigned long long>(m),
                r->to_double(), expected_ratio(*g).to_double());
  return ok;
}

bool close(double got, double want, double rel) {
  return std::fabs(got - want) <= rel * std::fabs(want);
}

using hist2 = history<2>;
using hist3 = history<3>;

std::vector<std::int64_t> golden_x() { return series(1, n, 3, 1'000'000'000'000); }

} // namespace

TEST_CASE("stability: streaming ADEV, HDEV, MDEV, TDEV, PDEV and TIE rms equal the reference") {
  const auto x = golden_x();
  std::vector<hist2::entry> storage(512);
  hist2 h(storage);
  adev<7> a(golden_m, tau0);
  hdev<7> hd(golden_m, tau0);
  mdev<7> md(golden_m, tau0);
  tdev<7> td(golden_m, tau0);
  pdev<7> pd(golden_m, tau0);
  tie_rms<7> tie(golden_m, tau0);
  for (const auto v : x) {
    h.push(v);
    a.update(h);
    hd.update(h);
    md.update(h);
    td.update(h);
    pd.update(h);
    tie.update(h);
  }
  for (std::size_t i = 0; i < golden_m.size(); ++i) {
    const auto m = golden_m[i];
    CHECK(exactly(a.variance(i), "avar", m));
    CHECK(exactly(hd.variance(i), "hvar", m));
    CHECK(exactly(md.variance(i), "mvar", m));
    CHECK(exactly(td.variance(i), "tvar", m));
    CHECK(exactly(pd.variance(i), "pvar", m));
    CHECK(exactly(tie.variance(i), "tie_ms", m));
    CHECK_EQ(a.terms(i), n - 2 * m);
  }
}

TEST_CASE("stability: streaming MTIE, GCODEV and DAVAR equal the reference") {
  const auto x = golden_x();
  const auto wa = white(2, n, 50), wb = white(3, n, 50);
  std::vector<history<>::entry> sa(512), sb(512), sx(512);
  history<> ha(sa), hb(sb), hx(sx);
  std::vector<std::uint64_t> idx(mtie<7>::storage_for(golden_m));
  mtie<7> mt(golden_m, idx);
  gcodev<7> gc(golden_m, tau0);
  davar<7> dv(golden_m, 64, tau0);
  for (std::size_t k = 0; k < n; ++k) {
    hx.push(x[k]);
    ha.push(x[k] + wa[k]);
    hb.push(x[k] + wb[k]);
    mt.update(hx);
    gc.update(ha, hb);
    dv.update(hx);
  }
  for (std::size_t i = 0; i < golden_m.size(); ++i) {
    const auto m = golden_m[i];
    REQUIRE(mt.value(i).has_value());
    CHECK(exactly(result<ratio<128>>(ratio<128>{wide::Int<128>(*mt.value(i)), 1u}), "mtie", m));
    CHECK(exactly(gc.covariance(i), "gcovar", m));
    if (2 * m < 64)
      CHECK(exactly(dv.variance(i), "davar64", m));
    else
      CHECK(dv.variance(i).error() == error::invalid_m);
  }
  CHECK_EQ(dv.window_end(), n - 1);
}

TEST_CASE("stability: TOTVAR, MTOTVAR, TTOTVAR and HTOTVAR equal the reference") {
  const auto x = golden_x();
  for (const std::uint64_t m : {1u, 2u, 3u, 7u, 16u, 85u, 255u})
    CHECK(exactly(totvar(x, m, tau0), "totvar", m));
  for (const std::uint64_t m : {1u, 2u, 3u, 7u, 16u}) {
    CHECK(exactly(mtotvar(x, m, tau0), "mtotvar", m));
    CHECK(exactly(ttotvar(x, m), "ttotvar", m));
    CHECK(exactly(htotvar(x, m, tau0), "htotvar", m));
  }
}

TEST_CASE("stability: Theo1 is exact up to m = 176 and within 1e-15 beyond") {
  const auto x = golden_x();
  for (const std::uint64_t m : {2u, 10u, 40u, 100u, 180u, 200u}) {
    const auto t = theo1(x, m, tau0);
    REQUIRE(t.has_value());
    const golden* g = find("theo1", m);
    REQUIRE(g != nullptr);
    CHECK_EQ(t->exact, g->exact);
    if (t->exact)
      CHECK(exactly(result<ratio<640>>(t->value), "theo1", m));
    else
      CHECK(close(t->value.to_double(), expected_ratio(*g).to_double(), 1e-15));
  }
}

TEST_CASE("stability: TheoBR and TheoH match the reference within 1e-15") {
  const auto x = golden_x();
  for (const std::uint64_t m : {12u, 40u, 100u}) {
    const auto t = theobr(x, m, tau0);
    REQUIRE(t.has_value());
    CHECK(!t->exact);
    CHECK(close(t->value.to_double(), expected_ratio(*find("theobr", m)).to_double(), 1e-15));
  }
  for (const std::uint64_t tau4 : {4u, 40u, 204u, 300u}) {
    const auto t = theoh(x, tau4, tau0);
    REQUIRE(t.has_value());
    const golden* g = find("theoh", tau4);
    CHECK_EQ(t->exact, g->exact);
    CHECK(close(t->value.to_double(), expected_ratio(*g).to_double(), 1e-15));
    if (t->exact)
      CHECK(exactly(result<ratio<768>>(t->value), "theoh", tau4));
  }
  // Between the grids: neither an AVAR tau below k nor a TheoBR tau above it.
  CHECK(theoh(x, 5, tau0).error() == error::invalid_m);
  CHECK(theoh(x, 30, tau0).error() == error::invalid_m);  // tau 7.5: TheoBR, but below k
  CHECK(theoh(x, 208, tau0).error() == error::invalid_m); // tau 52: AVAR, but above k
  CHECK(theobr(std::span(x).first(18), 12, tau0).error() == error::too_few_samples);
  // N a multiple of 6: the last AVAR term of the bias average is dropped, not empty.
  CHECK(theobr(std::span(x).first(96), 12, tau0).has_value());
}

TEST_CASE("stability: holdover statistics equal the reference for orders 1 and 2") {
  const auto x = golden_x();
  std::vector<hist3::entry> storage(64);
  hist3 h(storage);
  const std::array<std::uint64_t, 3> hz{1, 5, 17};
  holdover<3, 1> o1(20, hz);
  holdover<3, 2> o2(20, hz);
  REQUIRE(o1.span() <= h.capacity());
  for (const auto v : x) {
    h.push(v);
    o1.update(h);
    o2.update(h);
  }
  for (std::size_t i = 0; i < hz.size(); ++i) {
    CHECK(exactly(o1.mean(i), "holdover1_mean", hz[i]));
    CHECK(exactly(o1.mean_square(i), "holdover1_ms", hz[i]));
    CHECK(exactly(o1.worst(i), "holdover1_worst", hz[i]));
    CHECK_EQ(o1.trials(i), std::strtoull(find("holdover1_count", hz[i])->num, nullptr, 10));
    CHECK(exactly(o2.mean(i), "holdover2_mean", hz[i]));
    CHECK(exactly(o2.mean_square(i), "holdover2_ms", hz[i]));
    CHECK(exactly(o2.worst(i), "holdover2_worst", hz[i]));
  }
}

TEST_CASE("stability: holdover trajectory for one loss time equals the reference") {
  const auto x = golden_x();
  std::array<ratio<256>, 10> out{};
  auto k1 = holdover_errors<1>(x, 100, 20, out);
  REQUIRE(k1.has_value());
  CHECK_EQ(*k1, 10u);
  for (std::size_t j = 0; j < out.size(); ++j)
    CHECK(exactly(result<ratio<256>>(out[j]), "trajectory1", j + 1));
  auto k2 = holdover_errors<2>(x, 100, 20, out);
  REQUIRE(k2.has_value());
  for (std::size_t j = 0; j < out.size(); ++j)
    CHECK(exactly(result<ratio<256>>(out[j]), "trajectory2", j + 1));
  // Near the end of the record only what exists is written.
  const auto tail = holdover_errors<1>(x, n - 4, 20, out); // CHECK_EQ binds references
  CHECK_EQ(*tail, 3u);
  CHECK(holdover_errors<2>(x, 10, 20, out).error() == error::too_few_samples);
  CHECK(holdover_errors<2>(x, 100, 2, out).error() == error::invalid_m);
}

TEST_CASE("stability: holdover prediction extrapolates the fitted model") {
  // An exact quadratic: order 2 predicts it with zero error; order 1 misses by the drift.
  std::vector<hist3::entry> storage(64);
  hist3 h(storage);
  holdover<1, 2> o2(10, {7});
  holdover<1, 1> o1(10, {7});
  for (std::int64_t k = 0; k < 40; ++k) {
    h.push(5 + 3 * k + 2 * k * k);
    o2.update(h);
    o1.update(h);
  }
  const auto p = o2.predict(h, 7);
  REQUIRE(p.has_value());
  const std::int64_t at = 39 + 7;
  CHECK(same_value(*p, ratio<256>{wide::Int<256>(5 + 3 * at + 2 * at * at), 1u}));
  CHECK(o2.worst(0)->num.is_zero());
  CHECK(!o1.worst(0)->num.is_zero());
}

TEST_CASE("stability: a constant frequency offset changes no frequency stability exactly") {
  // Adding a phase ramp (constant frequency) leaves every second-difference estimator
  // unchanged, exactly; adding a quadratic (linear drift) leaves the Hadamard ones and
  // order-2 holdover unchanged.
  const auto x = golden_x();
  std::vector<std::int64_t> ramp(x), quad(x);
  for (std::size_t k = 0; k < x.size(); ++k) {
    const auto kk = static_cast<std::int64_t>(k);
    ramp[k] += 987'654 * kk;
    quad[k] += 777 * kk * kk + 13 * kk;
  }
  for (const std::uint64_t m : {1u, 4u, 20u}) {
    CHECK(same_value(*avar(x, m, tau0), *avar(ramp, m, tau0)));
    CHECK(same_value(*totvar(x, m, tau0), *totvar(ramp, m, tau0)));
    CHECK(same_value(*mtotvar(x, m, tau0), *mtotvar(ramp, m, tau0)));
    CHECK(same_value(*hvar(x, m, tau0), *hvar(quad, m, tau0)));
    CHECK(same_value(*htotvar(x, m, tau0), *htotvar(quad, m, tau0)));
    CHECK(!same_value(*avar(x, m, tau0), *avar(quad, m, tau0)));
  }
  std::array<ratio<256>, 5> a{}, b{};
  REQUIRE(holdover_errors<2>(x, 120, 30, a).has_value());
  REQUIRE(holdover_errors<2>(quad, 120, 30, b).has_value());
  for (std::size_t j = 0; j < a.size(); ++j)
    CHECK(same_value(a[j], b[j]));
}

TEST_CASE("stability: a stored sample takes 8 bytes, and 16 more for each running sum") {
  CHECK_EQ(sizeof(history<0>::entry), 8u);
  CHECK_EQ(sizeof(history<1, 64>::entry), 16u);
  CHECK_EQ(sizeof(history<2, 64>::entry), 24u);
  CHECK_EQ(sizeof(history<3, 64>::entry), 32u);
}

TEST_CASE("stability: running sums that wrap their width give exact results") {
  // Phases near 2^60 wrap a 64-bit running sum every 16 samples; MDEV, PDEV and holdover
  // terms are still exact because only the small final differences must fit.
  std::vector<std::int64_t> x;
  const auto noise = white(9, 300, 44);
  for (std::size_t k = 0; k < 300; ++k)
    x.push_back((std::int64_t{1} << 60) + noise[k] + static_cast<std::int64_t>(k) * 1000);
  std::vector<history<2, 64>::entry> s64(512);
  std::vector<history<2, 128>::entry> s128(512);
  history<2, 64> h64(s64);
  history<2, 128> h128(s128);
  const std::array<std::uint64_t, 3> m{1, 4, 9};
  mdev<3> a64(m, 1), a128(m, 1);
  pdev<3> p64(m, 1), p128(m, 1);
  for (const auto v : x) {
    h64.push(v);
    h128.push(v);
    a64.update(h64);
    a128.update(h128);
    p64.update(h64);
    p128.update(h128);
  }
  for (std::size_t i = 0; i < m.size(); ++i) {
    CHECK(same_value(*a64.variance(i), *a128.variance(i)));
    CHECK(same_value(*p64.variance(i), *p128.variance(i)));
  }
}

TEST_CASE("stability: update after several pushes equals update after each push") {
  const auto x = golden_x();
  std::vector<hist2::entry> s1(512), s2(512);
  hist2 h1(s1), h2(s2);
  mdev<7> each(golden_m, tau0), batched(golden_m, tau0);
  std::vector<std::uint64_t> i1(mtie<7>::storage_for(golden_m)), i2(i1.size());
  mtie<7> t_each(golden_m, i1), t_batched(golden_m, i2);
  for (std::size_t k = 0; k < x.size(); ++k) {
    h1.push(x[k]);
    each.update(h1);
    t_each.update(h1);
    h2.push(x[k]);
    if (k % 37 == 36) {
      batched.update(h2);
      t_batched.update(h2);
    }
  }
  batched.update(h2);
  t_batched.update(h2);
  batched.update(h2); // idempotent
  for (std::size_t i = 0; i < golden_m.size(); ++i) {
    CHECK(same_value(*each.variance(i), *batched.variance(i)));
    const auto a = t_each.value(i), b = t_batched.value(i); // CHECK_EQ binds references
    CHECK_EQ(*a, *b);
  }
}

TEST_CASE("stability: a GCODEV sum too narrow for its terms reports the overflow") {
  // Every product fits the accumulator, a quarter of its range each: the additions overflow.
  const auto check = [](auto gc, std::int64_t step, double first, int fits, bool opposed) {
    std::vector<history<>::entry> sa(8), sb(8);
    history<> a(sa), b(sb);
    for (int k = 0; k < 6; ++k) {
      const std::int64_t x = k % 2 != 0 ? step : 0; // second differences of +-2 steps
      a.push(x);
      b.push(opposed ? -x : x);
      gc.update(a, b);
      const int terms = k - 1;
      if (terms < 1)
        continue;
      if (terms <= fits)
        CHECK(*gc.deviation(0) == (opposed ? -first : first));
      else
        CHECK(gc.covariance(0).error() == error::overflow);
    }
  };
  const std::array<std::uint64_t, 1> m{1};
  // Up, 2^63 is one too many; down, -2^63 still fits.
  check(gcodev<1, 64>(m, 1), std::int64_t{1} << 30, std::sqrt(0x1p61), 1, false);
  check(gcodev<1, 64>(m, 1), std::int64_t{1} << 30, std::sqrt(0x1p61), 2, true);
  check(gcodev<1, 128>(m, 1), std::int64_t{1} << 62, std::sqrt(0x1p125), 1, false);
  check(gcodev<1, 128>(m, 1), std::int64_t{1} << 62, std::sqrt(0x1p125), 2, true);
}

// Review NM-9: a factor wider than the ring was skipped silently, and the value then said
// too_few_samples forever.
TEST_CASE("stability: a factor wider than the history reports history_too_small") {
  const auto x = golden_x();
  std::vector<history<>::entry> s(16), s2(16);
  history<> h(s), h2(s2);
  const std::array<std::uint64_t, 2> m{1, 8}; // ADEV at m = 8 spans 17 samples
  adev<2> a(m, tau0);
  std::vector<std::uint64_t> idx(mtie<2>::storage_for(std::array<std::uint64_t, 2>{1, 16}));
  mtie<2> mt(std::array<std::uint64_t, 2>{1, 16}, idx); // a window of 17 samples
  gcodev<2> gc(m, tau0);
  davar<2> dv(std::array<std::uint64_t, 2>{1, 2}, 32, tau0);
  for (std::size_t k = 0; k < x.size(); ++k) {
    h.push(x[k]);
    h2.push(x[k]);
    a.update(h);
    mt.update(h);
    gc.update(h, h2);
    dv.update(h);
  }
  CHECK(a.variance(0).has_value());
  CHECK(a.variance(1).error() == error::history_too_small);
  CHECK(mt.value(0).has_value());
  CHECK(mt.value(1).error() == error::history_too_small);
  CHECK(gc.covariance(0).has_value());
  CHECK(gc.covariance(1).error() == error::history_too_small);
  CHECK(dv.variance(0).error() == error::history_too_small);
}

TEST_CASE("stability: samples that leave the ring before update are lost, not misread") {
  const auto x = golden_x();
  std::vector<history<>::entry> s(64);
  history<> h(s);
  const std::array<std::uint64_t, 2> m{1, 8};
  adev<2> a(m, tau0);
  std::vector<std::uint64_t> idx(mtie<2>::storage_for(m));
  mtie<2> mt(m, idx);
  davar<2> dv(m, 32, tau0);
  for (std::size_t k = 0; k < 200; ++k)
    h.push(x[k]); // no update: 136 samples left the ring
  a.update(h);
  mt.update(h);
  dv.update(h);
  // ADEV: only terms whose samples are all still held (64 - 2m of them).
  CHECK_EQ(a.terms(0), 62u);
  CHECK(same_value(*a.variance(1), *avar(std::span(x).subspan(136, 64), 8, tau0)));
  // MTIE restarted on the held samples; DAVAR describes the last window exactly.
  std::uint64_t want = 0;
  for (std::size_t i = 136; i + 8 < 200; ++i) {
    std::int64_t hi = x[i], lo = x[i];
    for (std::size_t j = i; j <= i + 8; ++j) {
      hi = x[j] > hi ? x[j] : hi;
      lo = x[j] < lo ? x[j] : lo;
    }
    want = std::max(want, static_cast<std::uint64_t>(hi - lo));
  }
  const auto got = mt.value(1); // CHECK_EQ binds references
  CHECK_EQ(*got, want);
  CHECK(same_value(*dv.variance(1), *avar(std::span(x).subspan(200 - 32, 32), 8, tau0)));
}

TEST_CASE("stability: DAVAR follows a change in noise level and keeps no residue") {
  // White phase noise that grows 16-fold half way, then returns: DAVAR rises with it and
  // comes back to exactly the value of a fresh window over the same samples.
  auto x = white(4, 2000, 50);
  for (std::size_t k = 700; k < 1300; ++k)
    x[k] *= 16;
  std::vector<history<>::entry> s(256);
  history<> h(s);
  davar<1> dv({4}, 128, 1);
  double quiet = 0, loud = 0;
  for (std::size_t k = 0; k < x.size(); ++k) {
    h.push(x[k]);
    dv.update(h);
    if (k == 650)
      quiet = *dv.deviation(0);
    if (k == 1250)
      loud = *dv.deviation(0);
  }
  CHECK(loud > 10 * quiet);
  CHECK(same_value(*dv.variance(0), *avar(std::span(x).last(128), 4, 1)));
}

TEST_CASE("stability: accumulators that outgrow their width report overflow") {
  // 128-bit sums of squared 2^62-scale second differences overflow at once.
  std::vector<history<>::entry> s(16);
  history<> h(s);
  adev<1, 128> a({1}, 1);
  for (int k = 0; k < 8; ++k) {
    h.push(k % 2 ? (std::int64_t{1} << 62) : -(std::int64_t{1} << 62));
    a.update(h);
  }
  CHECK(a.variance(0).error() == error::overflow);
  adev<1> wide_enough({1}, 1);
  wide_enough.update(h);
  CHECK(wide_enough.variance(0).has_value());
}

TEST_CASE("stability: errors for empty input, bad factors and short histories") {
  std::vector<history<>::entry> s(8);
  history<> h(s);
  adev<2> a({1, 0}, 1);
  CHECK(a.variance(0).error() == error::too_few_samples);
  CHECK(a.variance(1).error() == error::invalid_m);
  hdev<1> wide_m({100}, 1); // needs 301 entries; the ring has 8
  for (int k = 0; k < 400; ++k) {
    h.push(k);
    wide_m.update(h);
  }
  CHECK(wide_m.variance(0).error() == error::history_too_small); // review NM-9
  const std::vector<std::int64_t> few{1, 2, 3};
  CHECK(avar(few, 2, 1).error() == error::too_few_samples);
  CHECK(mtotvar(few, 2, 1).error() == error::too_few_samples);
  CHECK(theo1(few, 3, 1).error() == error::invalid_m);
  CHECK(totvar(few, 0, 1).error() == error::invalid_m);
  // Review M3T-3: 2m and 3m wrapped for huge m, so the size check passed and the sums
  // read far outside the record.
  const std::vector<std::int64_t> eight(8, 1);
  constexpr std::uint64_t wraps3 = 0x5555555555555556;     // 3m = 2 (mod 2^64)
  constexpr std::uint64_t wraps2 = std::uint64_t{1} << 63; // 2m = 0
  const auto refused = [](const auto& r) {
    return !r.has_value() && r.error() == error::too_few_samples;
  };
  CHECK(refused(avar(eight, wraps2, 1)));
  CHECK(refused(hvar(eight, wraps3, 1)));
  CHECK(refused(mtotvar(eight, wraps3, 1)));
  CHECK(refused(ttotvar(eight, wraps3)));
  CHECK(refused(htotvar(eight, wraps3, 1)));
}

TEST_CASE("stability: ratio conversions to double and to fixed point") {
  const ratio<256> two{wide::Int<256>(2), 1u};
  CHECK(two.to_double() == 2.0);
  CHECK(close(two.sqrt_to_double(), std::sqrt(2.0), 1e-16));
  CHECK(*two.sqrt_scaled(wide::UInt<256>(1'000'000u)) == wide::UInt<256>(1'414'213u));
  const ratio<256> tiny{wide::Int<256>(1), wide::UInt<256>(1u) << 200};
  CHECK(tiny.to_double() == 0x1p-200);
  CHECK(tiny.sqrt_to_double() == 0x1p-100);
  const ratio<256> neg{wide::Int<256>(-9), 4u};
  CHECK(neg.to_double() == -2.25);
  CHECK(neg.sqrt_to_double() == -1.5);
  const ratio<256> third{wide::Int<256>(1), 3u};
  CHECK(third.to_double() == 1.0 / 3.0);
}

TEST_CASE("stability: Total and Theo estimators have their known expectations on white FM") {
  // Random-walk phase (white frequency noise): TOTVAR ~ AVAR, HTOTVAR ~ HVAR ~ AVAR,
  // Theo1(m) ~ AVAR(0.75 m) (SP 1065 table 2: unbiased for white FM), and MTOTVAR a
  // steady 0.77 to 0.80 of MVAR (the uncorrected Modified Total, whose bias the
  // reference does not correct either). Checks the normalizations independently of the
  // reference script's reading of the definitions.
  splitmix r{7};
  std::vector<std::int64_t> x;
  std::int64_t p = 0;
  for (int k = 0; k < 4096; ++k) {
    p += static_cast<std::int64_t>(r.next() >> 40) - (std::int64_t{1} << 23);
    x.push_back(p);
  }
  const auto a8 = avar(x, 8, 1)->to_double();
  CHECK(close(totvar(x, 8, 1)->to_double(), a8, 0.1));
  CHECK(close(hvar(x, 8, 1)->to_double(), a8, 0.15));
  CHECK(close(htotvar(x, 8, 1)->to_double(), hvar(x, 8, 1)->to_double(), 0.1));
  std::vector<history<1>::entry> s(64);
  history<1> h(s);
  mdev<1> md({8}, 1);
  for (const auto v : x) {
    h.push(v);
    md.update(h);
  }
  const double bias = mtotvar(x, 8, 1)->to_double() / md.variance(0)->to_double();
  CHECK(bias > 0.72);
  CHECK(bias < 0.84);
  CHECK(close(theo1(x, 40, 1)->value.to_double(), avar(x, 30, 1)->to_double(), 0.15));
  // TheoBR is not checked this way: its bias factor averages AVAR / Theo1 out to
  // AVAR(N/2), which has a handful of terms, so one record's factor ranges 0.7 to 1.3
  // (measured over seeds at N = 1200). The reference comparison pins its definition.
}

TEST_CASE("stability: deviations exported as telemetry gauges, exact and with their terms") {
  // Phase 0, 2, 0, 2, ...: every m = 1 second difference is +-4, so AVAR = 16 / 2 = 8 and
  // ADEV = sqrt(8) = 2.828427...; at m = 2 every difference is 0; m = 1000 has no terms.
  std::vector<hist2::entry> storage(4096);
  hist2 h(storage);
  adev<3> a({1, 2, 1000}, 1);
  for (int i = 0; i < 100; ++i) {
    h.push(i % 2 ? 2 : 0);
    a.update(h);
  }
  const deviation_report<adev<3>> report("clock", "adev", a, 1000);
  std::string text;
  const vtr::telemetry::text_emitter emit{
      [](void* ctx, std::string_view s) noexcept { static_cast<std::string*>(ctx)->append(s); },
      &text};
  vtr::telemetry::report(emit, report);
  CHECK_EQ(text, std::string("clock.adev_m1 2828 gauge\n"
                             "clock.adev_m1_terms 98\n"
                             "clock.adev_m2 0 gauge\n"
                             "clock.adev_m2_terms 96\n"
                             "clock.adev_m1000 0 gauge\n"
                             "clock.adev_m1000_terms 0\n"));
  // A scale that pushes the value past 64 bits saturates rather than wraps.
  const deviation_report<adev<3>> huge("clock", "adev", a, ~std::uint64_t{0});
  text.clear();
  vtr::telemetry::report(emit, huge);
  CHECK(text.starts_with("clock.adev_m1 18446744073709551615 gauge\n"));
}
