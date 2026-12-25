// The time libraries' templates and inline code, compiled freestanding for every no-OS
// preset, the 32-bit ones included (decision 0249).
#include <cstddef>
#include <cstdint>
#include <string_view>

#include <vtr/gpsdo/clock.hpp>
#include <vtr/gpsdo/ensemble_clock.hpp>
#include <vtr/hatproto/text_reader.hpp>
#include <vtr/nmea/receiver.hpp>
#include <vtr/servo/between_steps.hpp>
#include <vtr/servo/clock_steering.hpp>
#include <vtr/servo/knob.hpp>
#include <vtr/timebase/text.hpp>
#include <vtr/timebase/units.hpp>

namespace {
namespace timebase = vtr::timebase;

double units_read() {
  const auto off = timebase::fast(timebase::per_million(5)).gained_in(timebase::s(60));
  return off.behind().us() + timebase::fine_duration(vtr::time::seconds(1)).ns();
}
double receiver_asked(std::string_view bytes, vtr::time::instant now) {
  vtr::nmea::receiver gps({.released = {2026, 1, 1}});
  gps.pulse(now, {.caught_within = timebase::us(5)});
  gps.feed(bytes, now);
  const auto at = gps.position(now);
  const auto time = gps.time(now);
  return (at ? at->within_metres : 0) + (time ? time->good_to.seconds() : 0);
}
double clock_steered(double behind_ms) {
  vtr::servo::clock_steering steer(
      {.time_constant = timebase::s(30), .at_most = timebase::per_million(500)});
  vtr::servo::knob knob({.lowest = 0, .highest = 65535, .pull = timebase::per_million(1)});
  vtr::servo::between_steps dac(0, 65535);
  const auto rate = steer.update(timebase::behind(timebase::ms(behind_ms)), timebase::s(1));
  knob.learn(20'000, rate);
  return static_cast<double>(dac.next(knob.setting_for(rate)) + knob.code_for(rate));
}
double clock_kept(std::uint64_t caught) {
  using namespace vtr::gpsdo;
  vtr::gpsdo::clock kept(
      {.quartz = quartz::ovenized,
       .receiver = {.jitter = timebase::ns(5)},
       .timer_hz = 240'000'000,
       .knob = {.lowest = 0, .highest = 65535, .pull = timebase::per_million(0.1)}});
  std::int64_t set = 0;
  kept.second({.caught = caught}, [&](std::int64_t code) { set = code; });
  ensemble_clock<2> all(
      {.members = {receiver{.jitter = timebase::ns(5)},
                   second_clock{.quartz = quartz::tcxo, .jitter = timebase::ns(1)}}});
  all.second(kept, {clock_reading{.caught = caught}, clock_reading{.caught = caught + 1}});
  const auto time = kept.time_at(caught);
  return kept.status().good_to.ns() + kept.after(timebase::s(60)).ns() +
         all.times().ensemble.good_to.ns() + static_cast<double>(set + (time ? 1 : 0));
}
double board_heard(std::string_view text) {
  vtr::hatproto::text_reader hat;
  double pulse = 0;
  for (const char next : text)
    if (hat.feed(next))
      if (const auto* second = hat.as<vtr::hatproto::pvtrt>())
        pulse += second->good_to().value_or(timebase::ns(0)).ns();
  return pulse + static_cast<double>(hat.counters().read);
}
std::size_t moment_shown(const timebase::utc_time& utc) {
  return timebase::format(utc, {.digits = 9, .minutes_east = 60}).view().size();
}
} // namespace

extern "C" double vtr_time_probe(const timebase::utc_time* utc);
extern "C" double vtr_time_probe(const timebase::utc_time* utc) {
  return units_read() + clock_kept(static_cast<std::uint64_t>(utc->posix)) +
         clock_steered(static_cast<double>(utc->posix)) + static_cast<double>(moment_shown(*utc)) +
         receiver_asked("$GPRMC,1*00\r\n", {utc->posix}) + board_heard("$PVTRC,SAVE,OK*00\r\n");
}
