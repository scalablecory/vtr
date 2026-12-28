// The devices, the sound card and the clocks of the kit's first blind trial. Their author did not
// write the kit, and wrote down what each one is before the kit saw it; so nothing is shared with
// the kit or with simulate.cpp, not even the reading of a file. They are known devices now.
//
//   trial TEST.wav OUT.wav NAME BEGIN END PPM SEED OUTGAIN_DB [clean] [noise=N bend=N wander=N
//         gain=N treble=N]
//
// OUTGAIN_DB `auto` brings the loudest to -4 dB. A poor card has noise=3.8 bend=2e-4 wander=0.3.
// The later trials' devices are in trial_second.hpp and trial_third.hpp. Of the first, all but
// `allpass` and `widener` have a bass of +8 dB, one pole at 80 Hz. Said of them before (dB at the
// device's input):
//   cable       nothing
//   ring        PLAIN: a peak of +14 dB at 38 Hz, Q 8. ring2: +18 dB at 32 Hz, Q 20. ring28,
//   ring39:
//               the same with Q 10 and Q 14
//   phones      PLAIN: a coupling capacitor, and headphones with a resonance at 90 Hz
//   allpass     PLAIN: flat, the phase turned four times between 40 and 160 Hz
//   corner      the corner of the bass slides from 160 to 50 Hz with the bass's peaks, 2 and 60 ms
//   slowbass    the bass goes from 12 to 5 dB with the average of everything, 1.5 s
//   upward      soft sounds raised, 2:1 below -20 dB, 5 and 200 ms
//   hold        3:1 above -16 dB, 10 ms; waits 500 ms, then lets go in 100; steps of 0.75 dB
//   limiter     at -6 dB of its output, 0.5 and 80 ms
//   sag         the supply falls by up to 1.5 dB with the power, 400 ms, and cuts
//   overtones   bass rectified and added, about 2 % of 70 Hz at every level
//   crossover   a dead zone of 0.0005: some percent of overtones at -48 dB, under 0.1 % at -6 dB.
//               cross_small: 0.0001
//   drift       from switching on, 0.8 dB softer and bent up to 1 %, 40 s: by time, not by level
//   breath      noise 45 dB under the envelope, 10 and 100 ms. breath60: 60 dB
//   widener     takes 0.4 of the other channel away above 300 Hz
//   near_slow   a soft overload just reached, and 0.7 dB less when loud, 3 s
//   near_lift   cut at the loudest bass, and 0.5 dB more when quiet, 2 and 8 s
//   knee        a soft overload alone, without any time
//   slew        the treble above 6 kHz bent, third order
//   crosstalk   5 % of the other channel
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <vector>

namespace {
using V = std::vector<double>;
constexpr double PI = 3.141592653589793, FS = 192000;
double db(double x) { return std::pow(10, x / 20); }
double lg(double x) { return 20 * std::log10(std::max(x, 1e-9)); }
struct Bq {
  double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, s = 0, t = 0;
  double operator()(double x) {
    const double y = b0 * x + s;
    s = b1 * x - a1 * y + t;
    t = b2 * x - a2 * y;
    return y;
  }
};
Bq mk(char k, double f, double q, double g = 0) {
  const double w = 2 * PI * f / FS, c = std::cos(w), al = std::sin(w) / (2 * q),
               A = std::pow(10, g / 40);
  double b0 = 0, b1 = 0, b2 = 0, a0 = 0, a1 = -2 * c, a2 = 0;
  if (k == 'h') {
    b0 = (1 + c) / 2, b1 = -(1 + c), b2 = b0, a0 = 1 + al, a2 = 1 - al;
  } else if (k == 'l') {
    b0 = (1 - c) / 2, b1 = 1 - c, b2 = b0, a0 = 1 + al, a2 = 1 - al;
  } else if (k == 'a') {
    b0 = 1 - al, b1 = -2 * c, b2 = 1 + al, a0 = 1 + al, a2 = 1 - al;
  } else {
    b0 = 1 + al * A, b1 = -2 * c, b2 = 1 - al * A, a0 = 1 + al / A, a2 = 1 - al / A;
  }
  return {b0 / a0, b1 / a0, b2 / a0, a1 / a0, a2 / a0};
}
struct P1 {
  double k, s = 0;
  explicit P1(double f = 80, double fs = FS) : k(1 - std::exp(-2 * PI * f / fs)) {}
  double lp(double x) { return s += k * (x - s); }
  double hp(double x) { return x - lp(x); }
  void f(double v) { k = 1 - std::exp(-2 * PI * v / FS); }
};
double co(double t) { return 1 - std::exp(-1 / (t * FS)); }
struct Env {
  double a, r, e = 0;
  explicit Env(double A = .001, double R = .1) : a(co(A)), r(co(R)) {}
  double operator()(double x) { return e += (x > e ? a : r) * (x - e); }
};
constexpr double K = 1.512; // +8 dB
struct Dev {
  std::string n;
  P1 b{80}, b2{80}, c{80}, d{150}, hp{22}, lp{20000};
  Bq q[4];
  Env e{.001, .1};
  double ms = 0, hold = 0, gs = 0, slow = co(1.5), slow3 = co(3), sagk = co(.4);
  std::mt19937_64 r;
  std::normal_distribution<double> N;
  Dev(std::string s, unsigned seed) : n(std::move(s)), r(seed) {
    if (n == "ring") {
      q[0] = mk('p', 38, 8, 14), q[1] = mk('h', 15, .7);
    }
    if (n == "phones") {
      q[0] = mk('p', 90, 1.2, 3), q[1] = mk('p', 16000, .5, 1.5);
    }
    if (n == "allpass") {
      const double f[]{40, 64, 100, 160};
      for (int i = 0; i < 4; ++i)
        q[i] = mk('a', f[i], 1);
    }
    if (n == "corner")
      e = Env(.002, .06);
    if (n == "upward")
      e = Env(.005, .2);
    if (n == "hold")
      e = Env(.01, .1);
    if (n == "limiter")
      e = Env(.0005, .08);
    if (n == "overtones") {
      c = P1(90), q[0] = mk('h', 60, .7), q[1] = mk('l', 400, .7);
    }
    if (n == "breath" || n == "breath60")
      e = Env(.01, .1);
    if (n == "widener")
      c = P1(300);
    if (n == "near_lift")
      e = Env(2, 8);
    for (const auto& [name, sharp] : {std::pair{"ring2", 20.}, {"ring28", 10.}, {"ring39", 14.}})
      if (n == name) {
        n = "ring2", q[0] = mk('p', 32, sharp, 18), q[1] = mk('h', 15, .7);
        break;
      }
    if (n == "slew")
      c = P1(6000);
  }
  double base(double x) { return x + K * b.lp(x); }
  // o = the other channel's input
  double operator()(double x, double o, double t) {
    if (n == "cable")
      return x;
    if (n == "ring" || n == "ring2")
      return q[1](q[0](base(x)));
    if (n == "phones")
      return hp.hp(q[1](q[0](base(x))));
    if (n == "knee")
      return 1.6 * std::tanh(base(x) / 1.6);
    if (n == "cross_small" || n == "crossover") {
      const double y = base(x), D = n == "crossover" ? .0005 : .0001;
      return y - D * std::tanh(y / D);
    }
    if (n == "breath" || n == "breath60") {
      const double y = base(x);
      return y + db(n == "breath" ? -45 : -60) * e(std::fabs(y)) * lp.lp(N(r));
    }
    if (n == "slew") {
      const double h = c.hp(x);
      return base(x) + .15 * h * h * h;
    }
    if (n == "crosstalk")
      return base(x) + .05 * b2.lp(o) * K + .05 * o;
    if (n == "allpass") {
      for (auto& z : q)
        x = z(x);
      return x;
    }
    if (n == "corner") {
      const double u = std::clamp((lg(e(std::fabs(d.lp(x)))) + 36) / 30, 0., 1.);
      b.f(160 * std::pow(50. / 160, u));
      return base(x);
    }
    if (n == "slowbass") {
      ms += slow * (x * x - ms);
      const double l = 10 * std::log10(std::max(2 * ms, 1e-12));
      return x + (db(12 - 7 * std::clamp((l + 26) / 20, 0., 1.)) - 1) * b.lp(x);
    }
    if (n == "upward")
      return base(x) * db(std::clamp((-20 - lg(e(std::fabs(x)))) / 2, 0., 10.));
    if (n == "hold") {
      const double a = std::fabs(x);
      if (a >= gs) {
        gs += e.a * (a - gs);
        hold = .5 * FS;
      } else if (hold > 0) {
        --hold;
      } else {
        gs += e.r * (a - gs);
      }
      const double less = std::round(std::max(0., (lg(gs) + 16) * 2 / 3) / .75) * .75;
      return base(x) * db(-less);
    }
    if (n == "limiter") {
      const double y = base(x), l = e(std::fabs(y)), T = db(-6);
      return l > T ? y * T / l : y;
    }
    if (n == "sag") {
      const double rail = db(-1.5 * std::min(1., ms / .4)), m = 1.6 * rail;
      const double y = std::clamp(base(x) * rail, -m, m);
      ms += sagk * (y * y - ms);
      return y;
    }
    if (n == "overtones") {
      const double l = c.lp(x);
      return base(x) + .12 * q[1](q[0](std::fabs(l)));
    }
    if (n == "drift") {
      const double u = 1 - std::exp(-(t + 2) / 40), y = base(x) * db(-.8 * u);
      return y + (.001 + .019 * u) * (y * y);
    }
    if (n == "widener")
      return x - .4 * c.hp(o);
    if (n == "near_slow") {
      ms += slow3 * (x * x - ms);
      const double l = 10 * std::log10(std::max(2 * ms, 1e-12));
      return 1.6 * std::tanh(base(x) * db(-.7 * std::clamp((l + 20) / 12, 0., 1.)) / 1.6);
    }
    if (n == "near_lift") {
      const double l = lg(e(std::fabs(x))),
                   y = base(x) * db(.5 * std::clamp((-35 - l) / 15, 0., 1.));
      return std::clamp(y, -1.16, 1.16);
    }
    std::fprintf(stderr, "what is %s?\n", n.c_str());
    std::exit(1);
  }
};
} // namespace
#include "trial_second.hpp"
#include "trial_third.hpp"
namespace {
// Windowed sinc, cut at 22.8 kHz, half width 32 samples of 48 kHz.
constexpr int HW = 32, OS = 4096;
V kern() {
  V k(HW * OS + 2);
  for (int i = 0; i <= HW * OS; ++i) {
    const double x = double(i) / OS, u = PI * x / HW, c = .95;
    const double w =
        .35875 + .48829 * std::cos(u) + .14128 * std::cos(2 * u) + .01168 * std::cos(3 * u);
    k[size_t(i)] = (i == 0 ? c : std::sin(PI * c * x) / (PI * x)) * w;
  }
  return k;
}
double at(const V& k, double x) {
  x = std::fabs(x) * OS;
  const int i = int(x);
  if (i >= HW * OS)
    return 0;
  const double f = x - i;
  return k[size_t(i)] * (1 - f) + k[size_t(i) + 1] * f;
}
} // namespace

int main(int c, char** v) {
  if (c < 9)
    return 2;
  std::FILE* f = std::fopen(v[1], "rb");
  if (!f)
    return 2;
  std::vector<unsigned char> raw;
  static unsigned char bu[65536];
  size_t z = 0;
  while ((z = fread(bu, 1, sizeof bu, f)) != 0)
    raw.insert(raw.end(), bu, bu + z);
  std::fclose(f);
  size_t p = 12;
  int bits = 0;
  uint32_t s = 0;
  while (std::memcmp(&raw[p], "data", 4) != 0) {
    memcpy(&s, &raw[p + 4], 4);
    if (!memcmp(&raw[p], "fmt ", 4))
      bits = raw[p + 22];
    p += 8 + s + (s & 1);
  }
  memcpy(&s, &raw[p + 4], 4);
  if (bits != 24) {
    printf("bits %d\n", bits);
    return 1;
  }
  const size_t n = s / 6;
  const unsigned char* d = &raw[p + 8];
  V in[2];
  for (size_t ch = 0; ch < 2; ++ch) {
    in[ch].resize(n);
    for (size_t i = 0; i < n; ++i) {
      const auto* q = d + 6 * i + 3 * ch;
      in[ch][i] = int32_t((uint32_t(q[0]) << 8) | (uint32_t(q[1]) << 16) | (uint32_t(q[2]) << 24)) /
                  2147483648.;
    }
  }
  const std::string name = v[3];
  const double begin = atof(v[4]), end = atof(v[5]), ppm = atof(v[6]);
  const unsigned seed = unsigned(atoi(v[7]));
  double og = db(atof(v[8]));
  bool clean = false;
  const auto option = [&](const char* word, double other) {
    for (int i = 9; i < c; ++i)
      if (std::strncmp(v[i], word, std::strlen(word)) == 0)
        return atof(v[i] + std::strlen(word));
    return other;
  };
  for (int i = 9; i < c; ++i)
    clean |= std::strcmp(v[i], "clean") == 0;
  const auto k = kern();
  static double kk[4][2 * HW + 1];
  for (int h = 0; h < 4; ++h)
    for (int j = -HW; j <= HW; ++j)
      kk[h][j + HW] = at(k, h / 4. - j);
  const size_t lead = size_t(begin * FS), total = lead + 4 * n + size_t(end * FS);
  V out[2]{V(total), V(total)};
  std::mt19937_64 r(seed + 99);
  std::normal_distribution<double> N;
  Dev D[2]{{name, seed * 7 + 1}, {name, seed * 7 + 2}};
  Second S[2]{{name, seed * 7 + 1}, {name, seed * 7 + 2}};
  const bool second = Second::has(name);
  const auto* third = Third::of(name);
  Third T[2]{{third, 0, seed * 7 + 1}, {third, 1, seed * 7 + 2}};
  P1 dc[2]{P1(2.5), P1(2.5)};
  Bq tr[2]{mk('p', 19000, .8, -.6 + option("treble=", 0)),
           mk('p', 18500, .8, -.7 + option("treble=", 0))},
      ro[2]{mk('p', 3000, .4, .25), mk('p', 3000, .4, .25)};
  for (size_t i = 0; i < total; ++i) {
    double x[2]{};
    if (i >= lead && i < lead + 4 * n) {
      const long m = long(i - lead) / 4;
      const int h = int((i - lead) % 4);
      const long first = std::max(m - HW, 0L), last = std::min(m + HW, long(n) - 1);
      double a = 0, b = 0;
      for (long w = first; w <= last; ++w) {
        const double by = kk[h][w - m + HW];
        a += in[0][size_t(w)] * by;
        b += in[1][size_t(w)] * by;
      }
      x[0] = a, x[1] = b;
    }
    const double t = double(i) / FS - begin;
    if (!clean)
      for (int ch = 0; ch < 2; ++ch) { // what leaves the card
        const double y = ro[ch](dc[ch].hp(x[ch]));
        x[ch] = (y + 6e-5 * y * y * y) * (ch ? 1.006 : 1) + 1.2e-5 * N(r);
      }
    for (int ch = 0; ch < 2; ++ch) {
      double y = third    ? T[ch](x[ch], x[1 - ch], t)
                 : second ? S[ch](x[ch], x[1 - ch], t)
                          : D[ch](x[ch], x[1 - ch], t);
      if (!clean)
        y = tr[ch](y + (name == "cable" ? 0 : 2e-5 * N(r)));
      out[ch][i] = y;
    }
  }
  if (std::strcmp(v[8], "auto") == 0) {
    double most = 0;
    for (const auto& side : out)
      for (const double y : side)
        most = std::max(most, std::fabs(y));
    og = db(-4) / most;
  }
  og *= db(option("gain=", 0));
  const double noisy = option("noise=", 1), bent = option("bend=", 0),
               wander = option("wander=", 0);
  P1 ac[2]{P1(1.6, 48000), P1(1.6, 48000)};
  const size_t m = size_t(double(total) / 4. * (1 - 1e-6 * ppm)) - 2;
  std::vector<unsigned char> o(44 + 6 * m);
  double pk = 0;
  for (size_t i = 0; i < m; ++i) {
    const double pos = 4 * (double(i) * (1 + 1e-6 * ppm) + (clean ? 0 : .37) +
                            wander * std::sin(2 * PI * double(i) / 48000 / 40));
    const long a = std::max(0L, long(std::ceil(pos - 4 * HW))),
               b = std::min(long(total) - 1, long(std::floor(pos + 4 * HW)));
    double y2[2]{};
    for (long j = a; j <= b; ++j) {
      const double w = at(k, (double(j) - pos) / 4) / 4;
      y2[0] += w * out[0][size_t(j)];
      y2[1] += w * out[1][size_t(j)];
    }
    for (size_t ch = 0; ch < 2; ++ch) {
      double y = y2[ch] * og;
      if (!clean)
        y = ac[ch].hp(y + bent * y * y) * (ch ? .995 : 1) + noisy * 1.8e-5 * N(r) +
            1e-5 * std::sin(2 * PI * 60 * double(i) / 48000.);
      pk = std::max(pk, std::fabs(y));
      const long q = std::clamp(std::lround(y * 8388608), -8388608L, 8388607L);
      for (size_t e = 0; e < 3; ++e)
        o[44 + 6 * i + 3 * ch + e] = static_cast<unsigned char>((q >> (8 * e)) & 255);
    }
  }
  const auto u4 = [&](size_t a, uint32_t x) { memcpy(&o[a], &x, 4); };
  const auto u2 = [&](size_t a, uint16_t x) { memcpy(&o[a], &x, 2); };
  memcpy(&o[0], "RIFF", 4);
  u4(4, uint32_t(36 + 6 * m));
  memcpy(&o[8], "WAVEfmt ", 8);
  u4(16, 16), u2(20, 1), u2(22, 2), u4(24, 48000), u4(28, 288000), u2(32, 6), u2(34, 24);
  memcpy(&o[36], "data", 4);
  u4(40, uint32_t(6 * m));
  f = std::fopen(v[2], "wb");
  if (!f)
    return 2;
  fwrite(o.data(), 1, o.size(), f);
  std::fclose(f);
  printf("%s peak %.2f dB\n", name.c_str(), lg(pk));
}
