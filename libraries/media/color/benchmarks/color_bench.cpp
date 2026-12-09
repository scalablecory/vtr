// Per-pixel cost of the common conversions (decision 0033: arithmetic in double through
// fmath). Written on the color branch; numbers to be taken on an idle machine.
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include <vtr/bench/bench.hpp>
#include <vtr/color/color.hpp>

namespace c = vtr::color;

namespace {
using f = c::color<c::srgb, float>;
f next(f x) {
  x[0] = x[0] < 0.99f ? x[0] + 0.0037f : 0.01f;
  x[1] = x[1] < 0.99f ? x[1] + 0.0051f : 0.02f;
  x[2] = x[2] < 0.99f ? x[2] + 0.0023f : 0.03f;
  return x;
}
} // namespace

BENCHMARK("color: srgb -> srgb_linear (float)", n) {
  f x{0.2f, 0.4f, 0.6f};
  float s = 0;
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(x);
    s += c::convert<c::srgb_linear>(x)[1];
    x = next(x);
  }
  vtr::bench::do_not_optimize(s);
}

BENCHMARK("color: srgb -> display_p3 (decode, matrix, encode)", n) {
  f x{0.2f, 0.4f, 0.6f};
  float s = 0;
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(x);
    s += c::convert<c::display_p3>(x)[1];
    x = next(x);
  }
  vtr::bench::do_not_optimize(s);
}

BENCHMARK("color: srgb -> oklch", n) {
  f x{0.2f, 0.4f, 0.6f};
  float s = 0;
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(x);
    s += c::convert<c::oklch>(x)[2];
    x = next(x);
  }
  vtr::bench::do_not_optimize(s);
}

BENCHMARK("color: srgb -> lab<d50> (Bradford)", n) {
  f x{0.2f, 0.4f, 0.6f};
  float s = 0;
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(x);
    s += c::convert<c::lab<c::d50>>(x, c::bradford{})[0];
    x = next(x);
  }
  vtr::bench::do_not_optimize(s);
}

BENCHMARK("color: delta_e_2000", n) {
  c::color<c::lab<c::d65>, double> a{50, 20, -30};
  const c::color<c::lab<c::d65>, double> b{52, 18, -25};
  double s = 0;
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(a);
    s += c::delta_e_2000(a, b);
    a[1] += 1e-6;
  }
  vtr::bench::do_not_optimize(s);
}

BENCHMARK("color: gamut_map display_p3 -> srgb (out of gamut)", n) {
  c::color<c::display_p3, float> x{0.1f, 0.9f, 0.2f};
  float s = 0;
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(x);
    s += c::gamut_map<c::srgb>(x)[1];
    x[1] = x[1] < 0.99f ? x[1] + 1e-4f : 0.9f;
  }
  vtr::bench::do_not_optimize(s);
}

BENCHMARK("color: encode b8g8r8x8 + store", n) {
  f x{0.2f, 0.4f, 0.6f};
  std::byte px[4]{};
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(x);
    c::store<c::b8g8r8x8>(c::encode<c::b8g8r8x8>(x), std::span<std::byte, 4>(px));
    vtr::bench::do_not_optimize(px);
    x = next(x);
  }
}

BENCHMARK("color: ycbcr_bt709 10-bit narrow -> srgb (dequantize, matrix, decode, encode)", n) {
  std::array<std::uint16_t, 3> d{500, 480, 560};
  float s = 0;
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(d);
    const auto y = c::dequantize_signal<10, c::signal_range::narrow, c::ycbcr_bt709>(d);
    s += c::convert<c::srgb>(y)[1];
    d[0] = static_cast<std::uint16_t>(d[0] < 900 ? d[0] + 3 : 100);
  }
  vtr::bench::do_not_optimize(s);
}

BENCHMARK("color: sycc 8-bit full <- srgb (matrix, quantize)", n) {
  f x{0.2f, 0.4f, 0.6f};
  std::uint32_t s = 0;
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(x);
    s += c::quantize_signal<8, c::signal_range::full>(c::convert<c::sycc>(x))[2];
    x = next(x);
  }
  vtr::bench::do_not_optimize(s);
}

BENCHMARK("color: rec2100_pq -> srgb (PQ EOTF, matrix, sRGB OETF)", n) {
  c::color<c::rec2100_pq, float> x{0.5f, 0.55f, 0.45f};
  float s = 0;
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(x);
    s += c::convert<c::srgb>(x)[1];
    x[1] = x[1] < 0.75f ? x[1] + 1e-4f : 0.3f;
  }
  vtr::bench::do_not_optimize(s);
}

BENCHMARK("color: hlg -> pq transcode (OETF^-1, OOTF, PQ)", n) {
  c::color<c::rec2100_hlg, float> x{0.5f, 0.75f, 0.6f};
  float s = 0;
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::bench::do_not_optimize(x);
    s += c::convert<c::rec2100_pq>(c::hlg_ootf(c::convert<c::rec2100_hlg_scene>(x)))[1];
    x[1] = x[1] < 0.95f ? x[1] + 1e-4f : 0.3f;
  }
  vtr::bench::do_not_optimize(s);
}

VTR_BENCH_MAIN
