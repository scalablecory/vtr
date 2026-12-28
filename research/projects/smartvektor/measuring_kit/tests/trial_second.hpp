// The devices of the kit's second blind trial, by the author of the first (trial.cpp, which has
// the filters, the card and the clocks). What each is was written down before the kit saw any of
// them; they are known devices now. The bass (B) is x + 1.512 of what is below 80 Hz: +8 dB.
//
//   ring45      PLAIN: B, and +12 dB at 45 Hz that rings 0.45 s
//   steep       PLAIN: B, and a high pass of the 8th order at 35 Hz; recorded very softly
//   hums        PLAIN: B, with a hum of 60, 180 and 300 Hz at -60 dB, and hiss at -78 dB
//   notchy      PLAIN: B, -9 dB at 800 Hz, +6 dB treble, upside down
//   jitter      a clock that is 150 ns off at random: noise where the sound is steep
//   capleak     the other channel comes through a capacitor: -60 dB at 100 Hz, -23 at 10 kHz
//   feedback    a crossover bend of 0.0008 that is there above 3 kHz alone
//   slewing     the output moves by no more than 9000 full scales a second
//   slowlift    bass +1 dB when the average has been below -34 dB, 10 s both ways
//   ceramic     an output capacitor that shrinks as the voltage rises: a corner of 15 Hz
//   gate        what is below -50 dB is turned down 2:1, by up to 12 dB; 3 and 250 ms
//   heat        up to 0.6 dB softer with the mean power, 12 s
//   deesser     above 4 kHz alone, 2:1 over -30 dB; 3 and 50 ms
//   bassducks   loud bass turns what is above 2 kHz down by up to 2.5 dB; 10 and 150 ms
//   oneside     cuts the tips of one side at +1.0, which only the loudest bass reaches
//   grid        rounds to 1/4096
//   hunting     a gain of -4 dB when loud that overshoots and swings at 2.5 Hz
//   ringfollow  +10 dB at 40 Hz that rings 0.3 s, and -1.5 dB when loud; 20 and 300 ms
// Pairs, the first loved and the second not:
//   a1, a2      a crossover bend of 0.0004 and noise 62 dB under the sound; neither
//   b1, b2      a high pass at 8 Hz; at 28 Hz
//   c1, c2      nothing; a peak limiter at -8 dB of the output, 1 and 100 ms
//   d1, d2      the bass falls from +8 to +4 dB with the bass; 5 and 80 ms, then 60 and 900 ms
//   f1, f2      hiss at -72 dB and +8 dB of bass; hiss at -88 dB and +6.5 dB
#pragma once

namespace {
double hiss(double level) { return db(level) / std::sqrt(2) * std::sqrt(96. / 20); }
double part(double l, double from, double over) { return std::clamp((l - from) / over, 0., 1.); }
struct Second {
  std::string n;
  P1 b{80}, c{80}, hp{8};
  Bq q[4];
  Env e{.001, .1};
  double ms = 0, slow = co(12), v = 0, last = 0, gain = 0, speed = 0;
  std::mt19937_64 r;
  std::normal_distribution<double> N;
  static bool has(const std::string& name) {
    for (const char* each :
         {"ring45",  "steep",    "hums",    "notchy", "jitter", "capleak", "feedback",
          "slewing", "slowlift", "ceramic", "gate",   "heat",   "deesser", "bassducks",
          "oneside", "grid",     "hunting", "a1",     "a2",     "b1",      "b2",
          "c1",      "c2",       "d1",      "d2",     "f1",     "f2",      "ringfollow"})
      if (name == each)
        return true;
    return false;
  }
  Second(std::string s, unsigned seed) : n(std::move(s)), r(seed) {
    if (n == "ring45")
      q[0] = mk('p', 45, 31.9, 12);
    if (n == "ringfollow")
      q[0] = mk('p', 40, 21.2, 10), e = Env(.02, .3);
    if (n == "steep") {
      const double Q[]{.5098, .6013, .9, 2.563};
      for (int i = 0; i < 4; ++i)
        q[i] = mk('h', 35, Q[i]);
    }
    if (n == "notchy")
      q[0] = mk('p', 800, 3, -9), q[1] = mk('p', 10000, .7, 6);
    if (n == "capleak")
      c = P1(10000);
    if (n == "feedback")
      c = P1(3000);
    if (n == "slowlift")
      c = P1(150), e = Env(10, 10);
    if (n == "gate")
      e = Env(.003, .25);
    if (n == "deesser")
      c = P1(4000), e = Env(.003, .05);
    if (n == "bassducks")
      c = P1(120), hp = P1(2000), e = Env(.01, .15);
    if (n == "hunting")
      e = Env(.005, .05);
    if (n == "a1")
      e = Env(.01, .1);
    if (n == "b2")
      hp = P1(28);
    if (n == "d1")
      c = P1(150), e = Env(.005, .08);
    if (n == "d2")
      c = P1(150), e = Env(.06, .9);
  }
  double base(double x) { return x + K * b.lp(x); }
  // `o` is the other channel's input.
  double operator()(double x, double o, double t) {
    if (n == "ring45")
      return q[0](base(x));
    if (n == "steep") {
      x = base(x);
      for (auto& z : q)
        x = z(x);
      return x;
    }
    if (n == "hums") {
      const double w = 2 * PI * 60 * t;
      return base(x) +
             db(-60) * (std::sin(w) + .4 * std::sin(3 * w + 1) + .2 * std::sin(5 * w + 2)) +
             hiss(-78) * N(r);
    }
    if (n == "notchy")
      return -q[1](q[0](base(x)));
    if (n == "jitter") {
      const double y = base(x), d = (y - last) * FS;
      last = y;
      return y + 150e-9 * N(r) * d;
    }
    if (n == "capleak")
      return base(x) + .1 * c.hp(o);
    if (n == "feedback") {
      const double y = base(x), D = .0008;
      return y - c.hp(D * std::tanh(y / D));
    }
    if (n == "slewing") {
      const double y = base(x), m = 9000 / FS;
      return last += std::clamp(y - last, -m, m);
    }
    if (n == "slowlift") {
      const double low = c.lp(x), l = lg(e(std::fabs(x)));
      return base(x) + (db(part(-l, 34, 6)) - 1) * (1 + K) * low;
    }
    if (n == "ceramic") {
      const double y = base(x), k = 2 * PI * 15 / FS * (1 + .6 * std::min(4., v * v * 4));
      v += k * (y - v);
      return y - v;
    }
    return moving(x);
  }
  double moving(double x) {
    if (n == "gate")
      return base(x) * db(-std::clamp(-50 - lg(e(std::fabs(x))), 0., 12.));
    if (n == "heat") {
      const double y = base(x) * db(-.6 * std::min(1., ms / .2));
      ms += slow * (y * y - ms);
      return y;
    }
    if (n == "deesser") {
      const double h = c.hp(x), cut = std::max(0., (lg(e(std::fabs(h))) + 30) / 2);
      return base(x) - h * (1 - db(-cut));
    }
    if (n == "bassducks") {
      const double u = part(lg(e(std::fabs(c.lp(x)))), -30, 22);
      return base(x) - hp.hp(x) * (1 - db(-2.5 * u));
    }
    if (n == "oneside")
      return std::min(base(x), 1.);
    if (n == "grid")
      return std::round(base(x) * 4096) / 4096;
    if (n == "hunting") {
      const double goal = -4 * part(lg(e(std::fabs(x))), -30, 22), w = 2 * PI * 2.5;
      speed += (w * w * (goal - gain) - 2 * .25 * w * speed) / FS;
      gain += speed / FS;
      return base(x) * db(gain);
    }
    if (n == "ringfollow")
      return q[0](base(x) * db(-1.5 * part(lg(e(std::fabs(x))), -30, 22)));
    if (n == "a1") {
      const double y = base(x), D = .0004, size = e(std::fabs(y));
      return y - D * std::tanh(y / D) + hiss(-62) * size * N(r);
    }
    if (n == "a2" || n == "c1")
      return base(x);
    if (n == "b1" || n == "b2")
      return hp.hp(base(x));
    if (n == "c2") {
      const double y = base(x), l = e(std::fabs(y)), T = db(-8);
      return l > T ? y * T / l : y;
    }
    if (n == "d1" || n == "d2") {
      const double u = part(lg(e(std::fabs(c.lp(x)))), -30, 22);
      return x + (db(8 - 4 * u) - 1) * b.lp(x);
    }
    if (n == "f1")
      return base(x) + hiss(-72) * N(r);
    return x + (db(6.5) - 1) * b.lp(x) + hiss(-88) * N(r); // f2
  }
};
} // namespace
