// The full NTP client on a loaded host, which reads its clock milliseconds late after some
// replies: what the clock filter says of a sample's variance, the engine in its twin
// (twin.hpp), and two runs of `sntp_tool sync` that ended off the server's rate, replayed.
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <span>
#include <vector>

#include <vtr/ntp/engine.hpp>
#include <vtr/ntp/full_client.hpp> // steered_clock
#include <vtr/testing/testing.hpp>

#include "twin.hpp"

using namespace vtr;

namespace {
bool near(double value, double expected) {
  return std::fabs(value - expected) <= 1e-9 * std::fabs(expected);
}
// A filter with one sample of each offset and delay (s), 2 s apart.
ntp::clock_filter filled(std::span<const double> offsets, std::span<const double> delays) {
  ntp::clock_filter f;
  f.set_poll_hint(2);
  const auto start = *ntp::leap_table::builtin().to_tai({1798091252, 0, false});
  for (std::size_t k = 0; k < offsets.size(); ++k)
    (void)f.add(
        {offsets[k], delays[k], 1e-6, start + ntp::from_seconds(2.0 * static_cast<double>(k))},
        1e-9, 1.0);
  return f;
}
} // namespace

TEST_CASE("ntp late: a sample's variance is its own delay's and half its source's jitter squared") {
  // The least delay's offset is 0; the others are 10 us off either way.
  const double offsets[] = {10e-6, -10e-6, 0, 10e-6, -10e-6, 10e-6, -10e-6, 10e-6};
  const double delays[] = {104e-6, 103e-6, 100e-6, 102e-6, 101e-6, 105e-6, 106e-6, 107e-6};
  const auto f = filled(offsets, delays);
  CHECK(near(f.sample_variance(100e-6), 1e-10 / 2));
  CHECK(near(f.sample_variance(90e-6), 1e-10 / 2)); // earlier than the least: no excess
  CHECK(near(f.sample_variance(4100e-6), 2e-3 * 2e-3 + 1e-10 / 2));
}

TEST_CASE("ntp late: late samples do not count against the samples between them") {
  // Three of eight 8 ms late, so 4 ms off: the jitter is 2.6 ms.
  const double offsets[] = {10e-6, -4e-3, 0, 10e-6, -4e-3, -10e-6, -4e-3, 10e-6};
  const double delays[] = {104e-6, 8.1e-3, 100e-6, 102e-6, 8.1e-3, 105e-6, 8.1e-3, 107e-6};
  const auto f = filled(offsets, delays);
  CHECK(f.jitter() > 2.5e-3);
  CHECK(near(f.sample_variance(100e-6), 9 * 1e-10 / 2)); // three times the calm ones' 10 us
  // A fourth, so that only four are calm: their number is too small to trust.
  const double more[] = {10e-6, -4e-3, 0, -4e-3, -4e-3, -10e-6, -4e-3, 10e-6};
  const double longer[] = {104e-6, 8.1e-3, 100e-6, 8.1e-3, 8.1e-3, 105e-6, 8.1e-3, 107e-6};
  const auto g = filled(more, longer);
  CHECK(near(g.sample_variance(100e-6), g.jitter() * g.jitter() / 2));
}

TEST_CASE("ntp late: half the clock readings late, the frequency's error at 35 s") {
  struct {
    double late, bound;
  } const cases[] = {{1e-3, 4.6}, {4e-3, 14.0}}; // ppm
  for (const auto& k : cases) {
    double square = 0;
    constexpr std::uint64_t seeds = 1000;
    for (std::uint64_t seed = 1; seed <= seeds; ++seed) {
      twin::config c;
      c.seed = seed;
      c.osc.y0 = -30e-6;
      c.initial_offset = -0.25;
      c.engine.min_poll = c.engine.max_poll = 1;
      std::vector<twin::server_model> s(1);
      s[0].p = {.forward = 45e-6, .back = 20e-6, .queue = 5e-6, .late_share = 0.5, .late = k.late};
      twin::world<1> w(c, s);
      w.run(35);
      const double error = w.engine().discipline().frequency_estimate() * 1e6 - 30;
      square += error * error;
    }
    const double rms = std::sqrt(square / static_cast<double>(seeds));
    std::printf("half the readings late by a mean of %.0f ms: %.2f ppm rms at 35 s\n", k.late * 1e3,
                rms);
    CHECK(rms < k.bound);
  }
}

// Two runs of `sntp_tool sync 35 1 1` against `sntp_tool serve` with skew=0.25 ppm=30, the tool at
// nice 19 with the server and four busy loops on the two hardware threads of one core of a Ryzen 9
// 5950X. They ended at 27.39 and 26.81 ppm, 2.6 and 3.2 off; chronyd's comparison
// (examples/sntp-tool/full_interop_test.py) allows 2.
namespace {
// One `sample` line: the raw clock (TAI ns) at T1, the server's T2 and T3, how long after
// T1 the client read T4, and how long after that it applied its adjustment.
struct sample {
  std::int64_t t1;
  std::uint64_t t2, t3;
  std::int64_t t4_after, applied_after;
};
constexpr sample first_run[] = {
    {1798091727962208313, 0xeed7322b3656a51c, 0xeed7322b3656b25d, 69560, 0},
    {1798091729962273409, 0xeed7322d365e1c26, 0xeed7322d365e2d6d, 58139, 0},
    {1798091731984892128, 0xeed7322f3c2d687b, 0xeed7322f3c2d7a6f, 74000, 0},
    {1798091733984954883, 0xeed732313c356262, 0xeed732313c3574ab, 73120, 4150},
    {1798091735985062608, 0xeed732333c3fb594, 0xeed732333c3fc686, 63049, 4580},
    {1798091737985115702, 0xeed732353c46ee09, 0xeed732353c46fffd, 59950, 4540},
    {1798091739985166165, 0xeed732373c4e4071, 0xeed732373c4e51b9, 60859, 4580},
    {1798091742008895395, 0xeed73239426548a9, 0xeed732394265586f, 60189, 4410},
    {1798091744016886853, 0xeed7323b447553db, 0xeed7323b447565ce, 7997755, 4899},
    {1798091746040891771, 0xeed7323d4a9e4e9e, 0xeed7323d4a9e6011, 7983944, 5310},
    {1798091748052886778, 0xeed7323f4db46f94, 0xeed7323f4db48030, 63710, 4450},
    {1798091750052940294, 0xeed732414dbb9872, 0xeed732414dbbab67, 59829, 4820},
    {1798091752052990251, 0xeed732434dc30bfe, 0xeed732434dc31d9b, 63630, 4950},
    {1798091754053043075, 0xeed732454dca314d, 0xeed732454dca426a, 15837931, 7360},
    {1798091756053093950, 0xeed732474dd1b4e7, 0xeed732474dd1c604, 63289, 4520},
    {1798091758053147030, 0xeed732494dd94deb, 0xeed732494dd95fde, 66179, 4790},
    {1798091760053205752, 0xeed7324b4de0c38f, 0xeed7324b4de0d456, 61469, 4730},
    {1798091762053257701, 0xeed7324d4de84d4d, 0xeed7324d4de85ec0, 64130, 5090},
};
constexpr sample second_run[] = {
    {1798091798034245246, 0xeed7327148c747b9, 0xeed7327148c7567d, 34642975, 0},
    {1798091800034318006, 0xeed7327348d07260, 0xeed7327348d087da, 82190, 0},
    {1798091802036887567, 0xeed73275497c513f, 0xeed73275497c62dc, 65709, 0},
    {1798091804036943211, 0xeed732774983e199, 0xeed732774983f4e4, 65209, 4050},
    {1798091806037039874, 0xeed73279498e44e3, 0xeed73279498e582e, 67529, 4550},
    {1798091808076886980, 0xeed7327b53c59c9d, 0xeed7327b53c5b26d, 65360, 4490},
    {1798091810080888561, 0xeed7327d54cfdb90, 0xeed7327d54cfec83, 66439, 4750},
    {1798091812084885598, 0xeed7327f55d97408, 0xeed7327f55d98550, 61429, 4400},
    {1798091814084935853, 0xeed7328155e118b8, 0xeed7328155e12929, 68220, 4940},
    {1798091816084994879, 0xeed7328355e88b8f, 0xeed7328355e89c81, 63659, 4950},
    {1798091818085046443, 0xeed7328555efe9c4, 0xeed7328555effd3a, 64360, 4530},
    {1798091820085101900, 0xeed7328755f7f11f, 0xeed7328755f8023c, 15791040, 7469},
    {1798091822085160327, 0xeed7328955ff42f2, 0xeed7328955ff53e4, 64320, 4520},
    {1798091824085213818, 0xeed7328b5606d497, 0xeed7328b5606ed41, 65960, 5130},
    {1798091826085270989, 0xeed7328d560e80e9, 0xeed7328d560e940b, 69450, 4650},
    {1798091828085325008, 0xeed7328f56161231, 0xeed7328f561624fb, 66929, 4680},
    {1798091830085381520, 0xeed73291561d65c2, 0xeed73291561d7633, 62799, 4690},
    {1798091832085434452, 0xeed732935624fd24, 0xeed732935625109b, 65930, 4510},
};

ntp::instant raw(std::int64_t ns) {
  constexpr std::int64_t second = 1'000'000'000;
  return ntp::instant::from_seconds(ns / second) + ntp::duration::nanoseconds(ns % second);
}
// The engine's estimate of the server's rate (ppm) after the run's samples.
double replay(std::span<const sample> run) {
  const auto leaps = ntp::leap_table::builtin();
  ntp::engine_config cfg{.seed = random::key{1, 2}};
  cfg.min_poll = cfg.max_poll = 1;
  ntp::engine<1> e(cfg);
  const std::size_t id = *e.add();
  ntp::steered_clock clock(raw(run[0].t1));
  for (const sample& s : run) {
    const auto rq = e.request(id, clock.at(raw(s.t1)), leaps);
    REQUIRE(rq.has_value());
    ntp::packet p;
    p.version = 4;
    p.mode = static_cast<std::uint8_t>(ntp::mode::server);
    p.stratum = 2;
    p.precision = -20;
    p.reference_id = ntp::code("LOCL");
    p.origin = rq->transmit;
    p.receive = ntp::timestamp::from_raw(s.t2);
    p.transmit = p.reference = ntp::timestamp::from_raw(s.t3);
    const auto t4 = s.t1 + s.t4_after;
    const auto out = e.reply(id, p, clock.at(raw(t4)), leaps);
    if (out.adjust)
      clock.apply(*out.adjust, raw(t4 + s.applied_after));
  }
  return e.discipline().frequency_estimate() * 1e6;
}
} // namespace

TEST_CASE("ntp late: two logged runs that missed the server's rate find it") {
  const double first = replay(first_run), second = replay(second_run);
  std::printf("replayed: %.2f and %.2f ppm\n", first, second);
  CHECK(std::fabs(first - 30) < 0.5);
  CHECK(std::fabs(second - 30) < 0.5);
}
