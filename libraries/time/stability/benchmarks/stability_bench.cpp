// Per-sample cost of the streaming estimators (what an NTP, PTP or PPS loop pays at each
// measurement), and the batch estimators on a 4096-sample record.
#include <array>
#include <cstdint>
#include <vector>

#include <vtr/bench/bench.hpp>
#include <vtr/stability/holdover.hpp>
#include <vtr/stability/left_alone.hpp>
#include <vtr/stability/mtie.hpp>
#include <vtr/stability/steadiness.hpp>
#include <vtr/stability/streaming.hpp>
#include <vtr/stability/theo.hpp>
#include <vtr/stability/total.hpp>

using namespace vtr::stability;

namespace {
std::int64_t sample(std::uint64_t i) {
  std::uint64_t z = i * 0x9e3779b97f4a7c15ull;
  z = (z ^ (z >> 31)) * 0xbf58476d1ce4e5b9ull;
  return static_cast<std::int64_t>(z >> 44) + static_cast<std::int64_t>(i) * 1000;
}
std::vector<std::int64_t> record(std::size_t n) {
  std::vector<std::int64_t> x(n);
  for (std::size_t i = 0; i < n; ++i)
    x[i] = sample(i);
  return x;
}
} // namespace

BENCHMARK("stability: push + ADEV at 16 octaves, per sample", n) {
  static std::vector<history<>::entry> s(1 << 17);
  history<> h(s);
  adev<16> a(octaves<16>(), 1);
  for (std::uint64_t i = 0; i < n; ++i) {
    h.push(sample(i));
    a.update(h);
  }
  vtr::bench::do_not_optimize(a);
}

BENCHMARK("stability: push + MDEV at 16 octaves, per sample", n) {
  static std::vector<history<1>::entry> s(1 << 17);
  history<1> h(s);
  mdev<16> m(octaves<16>(), 1);
  for (std::uint64_t i = 0; i < n; ++i) {
    h.push(sample(i));
    m.update(h);
  }
  vtr::bench::do_not_optimize(m);
}

BENCHMARK("stability: push + PDEV at 16 octaves, per sample", n) {
  static std::vector<history<2>::entry> s(1 << 17);
  history<2> h(s);
  pdev<16> p(octaves<16>(), 1);
  for (std::uint64_t i = 0; i < n; ++i) {
    h.push(sample(i));
    p.update(h);
  }
  vtr::bench::do_not_optimize(p);
}

BENCHMARK("stability: push + MTIE at 16 octaves, per sample", n) {
  static std::vector<history<>::entry> s(1 << 17);
  static std::vector<std::uint64_t> idx(mtie<16>::storage_for(octaves<16>()));
  history<> h(s);
  mtie<16> m(octaves<16>(), idx);
  for (std::uint64_t i = 0; i < n; ++i) {
    h.push(sample(i));
    m.update(h);
  }
  vtr::bench::do_not_optimize(m);
}

BENCHMARK("stability: push + order-2 holdover at 8 horizons, per sample", n) {
  static std::vector<history<3>::entry> s(1 << 12);
  history<3> h(s);
  holdover<8, 2> o(1000, {1, 4, 16, 64, 128, 256, 512, 1024});
  for (std::uint64_t i = 0; i < n; ++i) {
    h.push(sample(i));
    o.update(h);
  }
  vtr::bench::do_not_optimize(o);
}

BENCHMARK("stability: steadiness<10'000> add", n) {
  static steadiness<10'000> table({.sample_every = vtr::timebase::s(1)});
  for (std::uint64_t i = 0; i < n; ++i)
    table.add(vtr::timebase::ahead(vtr::timebase::ps(static_cast<double>(sample(i)))));
  vtr::bench::do_not_optimize(table);
}

BENCHMARK("stability: left_alone<3600, 600> with 3 times, add", n) {
  using vtr::timebase::s;
  static left_alone<3600, 600> table({.sample_every = s(1), .after = {s(60), s(600), s(3600)}});
  for (std::uint64_t i = 0; i < n; ++i)
    table.add(vtr::timebase::ahead(vtr::timebase::ps(static_cast<double>(sample(i)))));
  vtr::bench::do_not_optimize(table);
}

// The batch estimators are O(N m): small records keep the smoke run (1000 iterations)
// short; the cost per term is the time divided by (N - 3m + 1) 6m and (N - m) m / 2.
// A smoke run (ctest) uses shorter records: it checks that the code runs, not its speed.
BENCHMARK("stability: MTOTVAR m = 2 over 96 samples (1092 terms)", n) {
  static const auto x = record(vtr::bench::size<std::size_t>(24, 96));
  for (std::uint64_t i = 0; i < n; ++i)
    vtr::bench::do_not_optimize(mtotvar(x, 2, 1));
}

BENCHMARK("stability: Theo1 m = 16 over 256 samples (1920 terms)", n) {
  static const auto x = record(vtr::bench::size<std::size_t>(48, 256));
  for (std::uint64_t i = 0; i < n; ++i)
    vtr::bench::do_not_optimize(theo1(x, 16, 1));
}

VTR_BENCH_MAIN
