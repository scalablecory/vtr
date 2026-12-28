// The devices of the kit's third blind trial, by the author of the first two: the second trial's 18
// with other numbers, and six new ones. What each is was written down before the kit saw any of
// them; they are known devices now. The bass (B) is x + 1.512 of what is below 80 Hz: +8 dB. Names
// with a letter behind them (hums_a) are the kit's own author's: other numbers of the devices that
// the kit got wrong.
//
//   ring        PLAIN: B, and +9 dB at 31 Hz that rings 0.6 s
//   steep       PLAIN: B, and a high pass of the 6th order at 28 Hz; recorded very softly
//   hums        PLAIN: B, with 50, 100 and 150 Hz at -66 dB, and hiss at -84 dB
//   notchy      PLAIN: B, -7 dB at 300 Hz, +5 dB at 2.5 kHz, -6 dB at 12 kHz, upside down
//   jitter      a clock that is 90 ns off at random
//   capleak     the other channel through a capacitor: -42 dB at 1 kHz, -27 at 10 kHz
//   feedback    a crossover bend of 0.0004 above 1.5 kHz alone
//   slewing     the output moves by no more than 16000 full scales a second
//   slowlift    bass below 100 Hz +1.8 dB when the average is under -30 dB, 5 s both ways
//   ceramic     an output capacitor that shrinks as the voltage rises: a corner of 10 Hz
//   gate        what is below -53 dB is turned down 2:1, by up to 18 dB; 10 and 120 ms
//   heat        up to 1.1 dB softer with the mean power, 5 s
//   deesser     above 6.5 kHz alone, 3:1 over -36 dB; 1 and 120 ms
//   bassducks   bass below 70 Hz turns what is above 700 Hz down by up to 1.6 dB; 40 and 400 ms
//   oneside     cuts the tips of one side at -1.08
//   grid        rounds to 1/1500
//   hunting     a gain of -6 dB when loud that swings at 1.3 Hz
//   ringfollow  +8 dB at 55 Hz that rings 0.4 s, and -0.8 dB when loud; 60 and 900 ms
//   nothing     a wire
//   leftdead    the left channel silent; the right one B
//   under       -0.09 dB when loud (10 and 200 ms), and a third harmonic of 0.015 % at -6 dB
//   tremolo     the gain goes up and down by 0.3 dB, 0.7 times a second, whatever plays
//   echo        a copy 23 ms later, 20 dB softer
//   lopsided    the left channel B; the right one 2.5 dB softer, with +5 dB of bass
//   swapped     left and right exchanged, B
//   e1, e2      the bass falls from +8 to +5 dB with the bass; 15 and 200 ms, then 80 and 1500 ms
#pragma once
#include <array>

namespace {
struct numbers {
  const char *name, *is;
  double a = 0, b = 0;
};
struct Third {
  static constexpr std::array all{
      numbers{"ring", "ring"},
      numbers{"steep", "steep"},
      numbers{"hums", "hums", 50, -66}, // Hz, dB
      numbers{"hums_a", "hums", 60, -60},
      numbers{"hums_b", "hums", 50, -72},
      numbers{"notchy", "notchy"},
      numbers{"jitter", "jitter"},
      numbers{"capleak", "capleak"},
      numbers{"feedback", "feedback"},
      numbers{"slewing", "slewing", 16000},
      numbers{"slewing_a", "slewing", 20000},
      numbers{"slewing_b", "slewing", 13000},
      numbers{"slowlift", "slowlift"},
      numbers{"ceramic", "ceramic"},
      numbers{"gate", "gate"},
      numbers{"heat", "heat"},
      numbers{"deesser", "deesser"},
      numbers{"bassducks", "bassducks"},
      numbers{"oneside", "oneside"},
      numbers{"grid", "grid"},
      numbers{"hunting", "hunting"},
      numbers{"ringfollow", "ringfollow"},
      numbers{"nothing", "nothing"},
      numbers{"leftdead", "dead", 0, -200}, // the channel, and how loud it still is, dB
      numbers{"dead_a", "dead", 1, -200},
      numbers{"dead_b", "dead", 0, -50},
      numbers{"under", "under"},
      numbers{"tremolo", "tremolo", .3, .7}, // dB, Hz
      numbers{"tremolo_a", "tremolo", .15, .31},
      numbers{"tremolo_b", "tremolo", .6, 1.9},
      numbers{"echo", "echo"},
      numbers{"lopsided", "lopsided", -2.5, 5}, // dB, of all and of the bass
      numbers{"lopsided_a", "lopsided", 1.5, 8},
      numbers{"lopsided_b", "lopsided", 0, 5},
      numbers{"swapped", "swapped"},
      numbers{"e1", "e1"},
      numbers{"e2", "e2"},
  };
  static const numbers* of(const std::string& name) {
    for (const auto& each : all)
      if (name == std::string("third_") + each.name)
        return &each;
    return nullptr;
  }

  std::string n;
  double A = 0, B = 0;
  std::size_t side;
  P1 b{80}, c{80}, hp{8};
  Bq q[4];
  Env e{.001, .1};
  double ms = 0, slow = co(5), v = 0, last = 0, gain = 0, speed = 0;
  V late = V(std::size_t(.023 * FS));
  std::size_t at_late = 0;
  std::mt19937_64 r;
  std::normal_distribution<double> N;
  Third(const numbers* what, std::size_t channel, unsigned seed)
      : n(what ? what->is : ""), side(channel), r(seed) {
    if (what)
      A = what->a, B = what->b;
    if (n == "ring")
      q[0] = mk('p', 31, 34.8, 9);
    if (n == "ringfollow")
      q[0] = mk('p', 55, 43.6, 8), e = Env(.06, .9);
    if (n == "steep") {
      const double Q[]{.5176, .7071, 1.932};
      for (int i = 0; i < 3; ++i)
        q[i] = mk('h', 28, Q[i]);
    }
    if (n == "notchy")
      q[0] = mk('p', 300, 4, -7), q[1] = mk('p', 2500, 2, 5), q[2] = mk('p', 12000, .7, -6);
    if (n == "capleak")
      c = P1(6000);
    if (n == "feedback")
      c = P1(1500);
    if (n == "slowlift")
      c = P1(100), e = Env(5, 5);
    if (n == "gate")
      e = Env(.01, .12);
    if (n == "deesser")
      c = P1(6500), e = Env(.001, .12);
    if (n == "bassducks")
      c = P1(70), hp = P1(700), e = Env(.04, .4);
    if (n == "hunting")
      e = Env(.005, .05);
    if (n == "under")
      e = Env(.01, .2);
    if (n == "e1")
      c = P1(150), e = Env(.015, .2);
    if (n == "e2")
      c = P1(150), e = Env(.08, 1.5);
  }
  double base(double x) { return x + K * b.lp(x); }
  // `o` is the other channel's input.
  double operator()(double x, double o, double t) {
    if (n == "nothing")
      return x;
    if (n == "ring")
      return q[0](base(x));
    if (n == "steep") {
      x = base(x);
      for (int i = 0; i < 3; ++i)
        x = q[i](x);
      return x;
    }
    if (n == "hums") {
      const double w = 2 * PI * A * t;
      return base(x) + db(B) * (std::sin(w) + .5 * std::sin(2 * w + 1) + .3 * std::sin(3 * w + 2)) +
             hiss(-84) * N(r);
    }
    if (n == "notchy")
      return -q[2](q[1](q[0](base(x))));
    if (n == "jitter") {
      const double y = base(x), d = (y - last) * FS;
      last = y;
      return y + 90e-9 * N(r) * d;
    }
    if (n == "capleak")
      return base(x) + .05 * c.hp(o);
    if (n == "feedback") {
      const double y = base(x), D = .0004;
      return y - c.hp(D * std::tanh(y / D));
    }
    if (n == "slewing") {
      const double y = base(x), m = A / FS;
      return last += std::clamp(y - last, -m, m);
    }
    if (n == "ceramic") {
      const double y = base(x), k = 2 * PI * 10 / FS * (1 + 1.2 * std::min(4., v * v * 4));
      v += k * (y - v);
      return y - v;
    }
    if (n == "oneside")
      return std::max(base(x), -1.08);
    if (n == "grid")
      return std::round(base(x) * 1500) / 1500;
    if (n == "dead")
      return side == std::size_t(A) ? db(B) * base(x) : base(x);
    if (n == "tremolo")
      return base(x) * db(A * std::sin(2 * PI * B * t));
    if (n == "echo") {
      const double y = base(x), old = late[at_late];
      late[at_late] = y;
      at_late = (at_late + 1) % late.size();
      return y + .1 * old;
    }
    if (n == "lopsided")
      return side == 1 ? db(A) * (x + (db(B) - 1) * b.lp(x)) : base(x);
    if (n == "swapped")
      return base(o);
    return moving(x);
  }
  double moving(double x) {
    if (n == "slowlift") {
      const double low = c.lp(x), l = lg(e(std::fabs(x)));
      return base(x) + (db(1.8 * part(-l, 30, 6)) - 1) * (1 + K) * low;
    }
    if (n == "gate")
      return base(x) * db(-std::clamp(-53 - lg(e(std::fabs(x))), 0., 18.));
    if (n == "heat") {
      const double y = base(x) * db(-1.1 * std::min(1., ms / .2));
      ms += slow * (y * y - ms);
      return y;
    }
    if (n == "deesser") {
      const double h = c.hp(x), cut = std::max(0., (lg(e(std::fabs(h))) + 36) * 2 / 3);
      return base(x) - h * (1 - db(-cut));
    }
    if (n == "bassducks") {
      const double u = part(lg(e(std::fabs(c.lp(x)))), -30, 22);
      return base(x) - hp.hp(x) * (1 - db(-1.6 * u));
    }
    if (n == "hunting") {
      const double goal = -6 * part(lg(e(std::fabs(x))), -30, 22), w = 2 * PI * 1.3;
      speed += (w * w * (goal - gain) - 2 * .15 * w * speed) / FS;
      gain += speed / FS;
      return base(x) * db(gain);
    }
    if (n == "ringfollow")
      return q[0](base(x) * db(-.8 * part(lg(e(std::fabs(x))), -30, 22)));
    if (n == "under") {
      const double y = base(x) * db(-.09 * part(lg(e(std::fabs(x))), -30, 22));
      return y - 6e-4 * y * y * y;
    }
    // e1 and e2
    return x + (db(8 - 3 * part(lg(e(std::fabs(c.lp(x)))), -30, 22)) - 1) * b.lp(x);
  }
};
} // namespace
