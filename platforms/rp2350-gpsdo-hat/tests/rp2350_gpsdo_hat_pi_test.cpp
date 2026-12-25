// What the firmware and the Pi say to each other, on the twin (twin.hpp): "PPS was at your
// clock X" against the simulator's own count of the Pi's clock, and the Pi's commands. What
// the board says is read by hatproto's text_reader, as a program on the Pi reads it.
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "twin.hpp"
#include <vtr/hatproto/text.hpp>
#include <vtr/hatproto/text_reader.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::gpsdo_hat;
using clocksim::hat_params;
using twin::hardware;
using twin::rig;
using twin::unit_config;

namespace {

constexpr std::uint64_t pi_hz = 100'000;

hat_params with_pi_clock() {
  hat_params p = hardware();
  p.pi_clock_hz = pi_hz;
  return p;
}

std::unique_ptr<rig> power_on(std::uint64_t seed, const hat_params& p = with_pi_clock()) {
  return std::make_unique<rig>(p, seed, unit_config(p), 2'500'000);
}

// The lines of one kind that the board has written since the last call.
template <class T>
std::vector<T> said(rig& r) {
  std::vector<T> lines;
  hatproto::text_reader hat;
  for (const std::string& s : r.b.text)
    for (const char c : s)
      if (hat.feed(c))
        if (const T* line = hat.as<T>())
          lines.push_back(*line);
  r.b.text.clear();
  return lines;
}

// How many cycles the Pi's clock had made, from the simulator's start, when the last second
// began by the firmware's own estimate of the time. That estimate is off by some
// nanoseconds, which is not the count's error: the two are told apart here.
double true_count(const rig& r) {
  const clocksim::hat_second& s = r.hat.last();
  const double began = r.anchor + r.fw.core().last().time_phase(); // on the OCXO, from s.second
  const double late = (began - s.truth.ocxo_phase) / (1 + s.truth.ocxo_frequency);
  const double channel =
      r.hat.params().tdc[static_cast<std::size_t>(clocksim::hat_input::pi_clock)].offset / 10e6;
  const double at = late - channel; // the picked edges come that much after the clock's
  return (static_cast<double>(s.second) + at + s.truth.pi_phase + s.truth.pi_frequency * at) *
         static_cast<double>(pi_hz);
}

double count_of(const hatproto::pvtrx& x) {
  return static_cast<double>(x.count.cycles) + x.count.fraction * 0x1p-32;
}

std::string command(std::string_view words) {
  const std::size_t comma = words.find(',');
  std::vector<std::string_view> args;
  if (comma != std::string_view::npos)
    for (std::size_t from = comma + 1;;) {
      const std::size_t end = words.find(',', from);
      args.push_back(words.substr(from, end - from));
      if (end == std::string_view::npos)
        break;
      from = end + 1;
    }
  std::array<char, hatproto::max_sentence> out{};
  const auto n = hatproto::format_command(out, words.substr(0, comma), args);
  REQUIRE(n.has_value());
  return {out.data(), *n};
}

// Every answer to these bytes, one line each, as "NAME,OK" or "NAME,ERR,why".
std::string answers(rig& r, std::string_view bytes) {
  r.b.text.clear();
  r.b.pi_writes(bytes);
  for (std::size_t n = 0; n <= bytes.size(); n += 64)
    r.fw.service_host();
  std::string all;
  for (const auto& s : r.b.text) {
    REQUIRE(s.starts_with("$PVTRC,"));
    all += s.substr(7, s.size() - 7 - 5) + "\n"; // without "*hh\r\n"
  }
  r.b.text.clear();
  return all;
}

} // namespace

TEST_CASE("pi clock: the count told for each second is the clock's own, to a nanosecond") {
  auto r = power_on(51);
  double worst = 0;
  std::int64_t lines = 0;
  std::optional<double> first; // the cycles before the firmware's first edge, a whole number
  bool locked = false;
  for (int s = 0; s < 2 * 3600; ++s) {
    locked = r->step().ensemble_valid;
    const auto told = said<hatproto::pvtrx>(*r);
    if (s < 1) { // no PPS came before it, so nobody knew when to look
      CHECK_EQ(told.size(), 0u);
      continue;
    }
    REQUIRE(told.size() == 1);
    ++lines;
    const double ahead = true_count(*r) - count_of(told[0]);
    if (!first)
      first = std::round(ahead);
    worst = std::fmax(worst, std::fabs(ahead - *first));
    CHECK_EQ(told[0].time.second, static_cast<std::uint8_t>(r->hat.last().second % 60));
  }
  CHECK(locked); // so both estimates of the time were in use
  std::printf("%lld counts, the worst %.2f ns off\n", static_cast<long long>(lines),
              worst / static_cast<double>(pi_hz) * 1e9);
  CHECK(worst / static_cast<double>(pi_hz) < 1e-9);
  CHECK_EQ(r->fw.host().counters().pi_counts, static_cast<std::uint64_t>(lines));
}

TEST_CASE("pi clock: one that stopped is counted from 0 again, and says nothing meanwhile") {
  auto r = power_on(52);
  for (int s = 0; s < 20; ++s)
    r->step();
  const auto before = said<hatproto::pvtrx>(*r);
  CHECK_EQ(before.size(), 19u);
  r->hat.set_pi_clock(0);
  for (int s = 0; s < 5; ++s)
    r->step();
  CHECK_EQ(said<hatproto::pvtrx>(*r).size(), 0u);
  r->hat.set_pi_clock(pi_hz);
  std::optional<double> first;
  for (int s = 0; s < 5; ++s) {
    r->step();
    const auto told = said<hatproto::pvtrx>(*r);
    REQUIRE(told.size() == 1);
    if (s == 0) // a second's cycles: far fewer than it had, so the Pi sees a new count
      CHECK(told[0].count.cycles <= pi_hz + 10);
    const double ahead = true_count(*r) - count_of(told[0]);
    if (!first)
      first = std::round(ahead);
    CHECK(std::fabs(ahead - *first) < 1e-4);
  }
}

TEST_CASE("pi clock: a stop just before the second leaves only the edges after it") {
  constexpr firmware_config c;
  pi_clock_counter counter(pi_clock_config(c), c.pi_clock_hz);
  const gpsdo::ref_time second{10'000'000, 0};
  counter.expect(second);
  // A thousand cycles of 99.999 periods from pick to pick, and a hole of 120 ms.
  for (int pick = 0; pick < 10; ++pick)
    counter.edge({7'600'000 + pick * 99'999, 0});
  for (int pick = 0; pick < 20; ++pick)
    counter.edge({9'700'000 + pick * 99'999, 0});
  const auto count = counter.at(second);
  REQUIRE(count.has_value());
  CHECK(std::fabs(count->periods() - 300'000 / 99.999) < 1e-6);
}

TEST_CASE("pi clock: another frequency than the one agreed gives no count") {
  // One Pi's divider on another: the crystals are 19.2, 50 and 54 MHz, the dividers 192, 500
  // and 540. And a clock a little off.
  for (const std::uint64_t hz :
       {19'200'000 / 540, 50'000'000 / 192, 50'000'000 / 540, 54'000'000 / 192, 100'030}) {
    hat_params p = with_pi_clock();
    p.pi_clock_hz = hz;
    auto r = power_on(53, p);
    for (int s = 0; s < 30; ++s)
      r->step();
    CHECK_EQ(said<hatproto::pvtrx>(*r).size(), 0u);
  }
  // Nor does a firmware that is told of none.
  const hat_params on = with_pi_clock();
  firmware_config c = unit_config(on);
  c.pi_clock_hz = 0;
  auto none = std::make_unique<rig>(on, 53, c);
  for (int s = 0; s < 30; ++s)
    none->step();
  CHECK_EQ(said<hatproto::pvtrx>(*none).size(), 0u);
}

TEST_CASE("pi clock: a converter that starts again never leaves a count that is wrong") {
  auto r = power_on(54);
  std::optional<double> first;
  double last = 0;
  int again = 0, silent = 0;
  for (int s = 0; s < 60; ++s) {
    if (s == 30)
      r->b.tdc_model[1].power_on(); // it has forgotten its settings
    r->step();
    const auto told = said<hatproto::pvtrx>(*r);
    if (told.empty()) {
      ++silent;
      continue;
    }
    const double count = count_of(told[0]);
    if (count < last) { // told as a new count
      ++again;
      first.reset();
    }
    last = count;
    const double ahead = true_count(*r) - count;
    if (!first)
      first = std::round(ahead);
    CHECK(std::fabs(ahead - *first) < 1e-4);
  }
  CHECK_EQ(silent, 2); // the first second, and the one that the converter missed
  CHECK_EQ(again, 1);
}

TEST_CASE("commands: each is answered with its name, and done or refused with a reason") {
  auto unit = power_on(55);
  struct {
    std::string_view asked, answered;
  } const table[] = {
      {"OUTPUT,PVTRT,OFF", "OUTPUT,OK\n"},
      {"OUTPUT,PVTRT,off", "OUTPUT,ERR,bad argument\n"},
      {"OUTPUT,PVTRT", "OUTPUT,ERR,bad argument\n"},
      {"OUTPUT,PVTRT,ON,ON", "OUTPUT,ERR,bad argument\n"},
      {"OUTPUT,PVTRZ,ON", "OUTPUT,ERR,bad argument\n"},
      {"OUTPUT,ENS10M,ON", "OUTPUT,ERR,this firmware cannot do it yet\n"},
      {"OUTPUT,OCXO10M,OFF", "OUTPUT,ERR,this firmware cannot do it yet\n"},
      {"DELAY,53.25", "DELAY,OK\n"},
      {"DELAY,0", "DELAY,OK\n"},
      {"DELAY,100000", "DELAY,OK\n"},
      {"DELAY,100000.001", "DELAY,ERR,bad argument\n"},
      {"DELAY,-0.001", "DELAY,ERR,bad argument\n"},
      {"DELAY,", "DELAY,ERR,bad argument\n"},
      {"DELAY", "DELAY,ERR,bad argument\n"},
      {"DELAY,5e1", "DELAY,ERR,bad argument\n"},
      {"DELAY,50,1", "DELAY,ERR,bad argument\n"},
      {"BAUD,921600", "BAUD,OK\n"},
      {"BAUD,9600", "BAUD,ERR,bad argument\n"},
      {"BAUD,", "BAUD,ERR,bad argument\n"},
      {"BAUD,115200,8", "BAUD,ERR,bad argument\n"},
      {"SURVEY,START", "SURVEY,ERR,this firmware cannot do it yet\n"},
      {"SAVE", "SAVE,ERR,this firmware cannot do it yet\n"},
      {"REBOOT", "REBOOT,ERR,unknown command\n"},
  };
  std::uint64_t done = 0, refused = 0;
  for (const auto& t : table) {
    CHECK_EQ(answers(*unit, command(t.asked)), t.answered);
    ++(t.answered.ends_with(",OK\n") ? done : refused);
  }
  CHECK_EQ(unit->fw.counters().commands_done, done);
  CHECK_EQ(unit->fw.counters().commands_refused, refused);
  CHECK_EQ(unit->b.baud, 921'600u);
}

TEST_CASE("commands: a sentence turned off stays off, and comes back when asked") {
  auto r = power_on(56);
  const auto lines = [&](std::string_view of) {
    std::size_t n = 0;
    for (const auto& s : r->b.text)
      n += s.starts_with(of) ? 1 : 0;
    return n;
  };
  for (const std::string name : {"PVTRT", "PVTRS", "PVTRX"}) {
    (void)answers(*r, command("OUTPUT," + name + ",OFF"));
    for (int s = 0; s < 20; ++s)
      r->step();
    CHECK_EQ(lines("$" + name), 0u);
    CHECK(r->b.text.size() > 0); // the other two go on
    (void)answers(*r, command("OUTPUT," + name + ",ON"));
    for (int s = 0; s < 20; ++s)
      r->step();
    CHECK(lines("$" + name) >= 2);
  }
}

TEST_CASE("commands: what is no command is not answered") {
  auto r = power_on(57);
  std::string wrong = command("SAVE");
  wrong[wrong.size() - 3] = wrong[wrong.size() - 3] == '0' ? '1' : '0'; // its checksum
  CHECK_EQ(answers(*r, wrong), "");
  CHECK_EQ(r->fw.counters().commands_garbled, 1u);
  // The board's own answers, from a terminal that echoes: no answer to an answer.
  CHECK_EQ(answers(*r, command("SAVE,OK") + command("SAVE,ERR,unknown command")), "");
  // A Pi's boot, a sentence of another kind, and a line without an end before the next.
  const std::string save = command("SAVE"), told = "SAVE,ERR,this firmware cannot do it yet\n";
  CHECK_EQ(answers(*r, "[    0.000000] Booting Linux\r\n$PVTRQ,1*00\r\n$PVTRC,SA" + save), told);
  CHECK_EQ(answers(*r, "$" + std::string(300, 'A') + save), told);
  CHECK_EQ(r->fw.counters().commands_garbled, 1u);
  // The longest line there can be is a line: 80 characters and its end.
  const std::string longest = command("SAVE," + std::string(80 - 7 - 5 - 3, 'A'));
  CHECK_EQ(longest.size(), hatproto::max_sentence);
  CHECK_EQ(answers(*r, longest), told);
  // In pieces, as they come.
  std::string all;
  for (const char c : save)
    all += answers(*r, std::string_view(&c, 1));
  CHECK_EQ(all, told);
}

TEST_CASE("commands: a new delay moves the time, and no receiver is blamed for it") {
  auto r = power_on(58);
  for (int s = 0; s < 3 * 3600; ++s)
    r->step();
  REQUIRE(r->fw.core().loop().current_mode() == gpsdo::mode::lock);
  const std::uint64_t used = r->fw.core().counters().pps_used;
  const double before = r->error(), phase = r->fw.core().last().time_phase();
  const double delay = r->fw.core().config().pps_delay * 1e9;
  // The antenna's cable is 500 ns longer than was thought: the time was that much late.
  char words[32];
  std::snprintf(words, sizeof words, "DELAY,%.3f", delay + 500.0);
  CHECK_EQ(answers(*r, command(words)), "DELAY,OK\n");
  double told = 0;
  for (int s = 0; s < 6000; ++s) {
    const second_report& rep = r->step();
    CHECK(rep.loop.m == gpsdo::mode::lock);
    CHECK(rep.loop.used);
    if (s == 0) // it is told at once how far the OCXO is from the time as it is now known
      told = rep.time_phase() - phase;
  }
  std::printf("the output moved %.1f ns, told %.1f ns at once\n", (r->error() - before) * 1e9,
              told * 1e9);
  CHECK_EQ(r->fw.core().counters().pps_used, used + 6000);
  CHECK(std::fabs(told + 500e-9) < 30e-9);
  CHECK(std::fabs(r->error() - before - 500e-9) < 30e-9);
}

namespace {
// An outputs controller that keeps what it was handed.
struct listener {
  std::vector<std::size_t>* heard;
  outputs_report second(const outputs_input& in) noexcept {
    heard->push_back(in.readbacks.size());
    return {};
  }
};
} // namespace

TEST_CASE("outputs: the controller gets the read-backs of the second that ended") {
  const hat_params p = hardware();
  twin::board b;
  std::vector<std::size_t> heard;
  firmware<twin::board, listener> fw(b, unit_config(p), listener{&heard});
  REQUIRE(fw.start());
  REQUIRE(b.tdc_model[0].stop(1, 1000, 50'000)); // TDC1.2, the ensemble PPS
  b.add_window(input::ensemble_pps, {15'000, 15});
  fw.end_second();
  fw.end_second();
  REQUIRE(heard.size() == 2);
  CHECK_EQ(heard[0], 1u);
  CHECK_EQ(heard[1], 0u);
}
