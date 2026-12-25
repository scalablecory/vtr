// The bodies of nmea::receiver: what each sentence says (take), which time to go on from
// (settle), and the two answers.
#pragma once

#include <vtr/nmea/receiver.hpp> // IWYU pragma: keep

namespace vtr::nmea {

constexpr void receiver::pulse(time::instant at, const pulse_quality& how) noexcept {
  const double caught = (*how.caught_within).seconds();
  VTR_ASSERT(caught >= 0 && caught < 0.1);
  if (!moves_on(at))
    return;
  pulse_ = {true, at, caught};
  // The one after a named pulse needs no sentence.
  if (!time_ || !time_->from_pulse || disagreeing_ != 0)
    return;
  reading next{time_->tai, 0, at, caught, true};
  const double seconds = static_cast<double>((at - time_->at).ns) / 1e9;
  next.tai += static_cast<std::int64_t>(seconds + 0.5);
  if (seconds < 1e4 && agree(*time_, next))
    time_ = next;
}

constexpr std::expected<place, no_answer> receiver::position(time::instant now) const noexcept {
  if (!fresh(fix_at_, now))
    return std::unexpected(why_none(now, no_answer::no_fix));
  place out;
  out.latitude = latitude_;
  out.longitude = longitude_;
  if (fresh(height_at_, now))
    out.height_m = height_;
  if (fresh(speed_at_, now))
    out.kmh = kmh_;
  if (fresh(course_at_, now))
    out.course = course_;
  out.reckoned = !fresh(own_error_at_, now);
  const double spread = fresh(hdop_at_, now) ? hdop_ : unknown_hdop;
  out.within_metres = out.reckoned ? spread * 10 : own_error_m_;
  // The position is of a moment up to a second before its sentence came.
  out.within_metres += out.kmh.value_or(0) / 3.6 * (1 + since(fix_at_, now));
  return out;
}

constexpr std::expected<moment, no_answer> receiver::time(time::instant now) const noexcept {
  if (!time_)
    return std::unexpected(
        why_none(now, fresh(fix_at_, now) ? no_answer::no_date : no_answer::no_fix));
  std::int64_t ns = time_->ns + (now - time_->at).ns;
  std::int64_t whole = time_->tai + ns / 1'000'000'000;
  ns %= 1'000'000'000;
  if (ns < 0) {
    ns += 1'000'000'000;
    --whole;
  }
  const auto tai = timebase::instant::from_seconds(whole) + timebase::duration::nanoseconds(ns);
  const auto utc = leaps().to_utc(tai);
  if (!utc)
    return std::unexpected(no_answer::no_date); // before 1972: `now` is far in the past
  double good = time_->good + drift(time_->at, now);
  if (disagreeing_ != 0)
    good += doubt_ + other_.good;
  if (!leaps_known())
    good += 3;
  return moment{*utc, tai, timebase::s(good)};
}

constexpr bool receiver::take(const sentence& framed, time::instant now) noexcept {
  const auto split = parse(framed);
  if (!split)
    return false;
  sentence_at_ = {true, now};
  if (const auto fix = decode_rmc(*split)) {
    const bool news = opens(opener::rmc, fix->time, now);
    if (fix->fix_ok() && fix->mode != 'M') {
      take_place(fix->latitude, fix->longitude, now);
      keep(fix->speed_knots, kmh_, speed_at_, now, 1.852);
      keep(fix->course_true, course_, course_at_, now);
      if (fix->date && fix->time)
        take_time(fix->date->in_century_from(1980), *fix->time); // when GPS began
    }
    return news;
  }
  if (const auto fix = decode_gga(*split)) {
    const bool news = opens(opener::gga, fix->time, now);
    if (fix->quality >= 1 && fix->quality <= 5) {
      take_place(fix->latitude, fix->longitude, now);
      keep(fix->hdop, hdop_, hdop_at_, now);
      keep(fix->altitude_m, height_, height_at_, now);
    }
    return news;
  }
  if (const auto fix = decode_gns(*split)) {
    const bool news = opens(opener::gns, fix->time, now);
    if (fix->modes.find_first_of("ADFPR") != std::string_view::npos) {
      take_place(fix->latitude, fix->longitude, now);
      keep(fix->hdop, hdop_, hdop_at_, now);
      keep(fix->altitude_m, height_, height_at_, now);
    }
    return news;
  }
  if (const auto fix = decode_gll(*split)) {
    const bool news = opens(opener::gll, fix->time, now);
    if (fix->fix_ok() && fix->mode != 'M')
      take_place(fix->latitude, fix->longitude, now);
    return news;
  }
  if (const auto date = decode_zda(*split)) {
    const bool news = opens(opener::zda, date->time, now);
    if (date->date && date->time && fresh(fix_at_, now))
      take_time(*date->date, *date->time);
    return news;
  }
  if (const auto motion = decode_vtg(*split)) {
    keep(motion->speed_kmh, kmh_, speed_at_, now);
    keep(motion->course_true, course_, course_at_, now);
  } else if (const auto errors = decode_gst(*split)) {
    if (errors->latitude_m && errors->longitude_m) {
      const double north = number(*errors->latitude_m), east = number(*errors->longitude_m);
      own_error_m_ = 2 * root(north * north + east * east);
      own_error_at_ = {true, now};
    }
  } else if (const auto leap = decode_pstm_utc(*split); leap && leap->leap_validity) {
    leap_state_ = *leap->leap_validity == 2 ? leap_state::valid : leap_state::unsure;
  }
  return false;
}

constexpr void receiver::take_time(const civil_date& date, const utc_time& of_day) noexcept {
  std::int64_t day = timebase::days_from_civil(date.year, date.month, date.day);
  // A week of grace, for a program built in a time zone that is a day ahead.
  while (day < config_.released.days_since_1970() - 7)
    day += 1024 * 7;
  const bool leap = of_day.second == 60;
  const std::int64_t posix =
      day * 86400 + static_cast<std::int64_t>(of_day.second_of_day()) - (leap ? 1 : 0);
  const auto tai = leaps().to_tai({posix, 0, leap});
  if (!tai)
    return; // 23:59:60 where the table has no leap second: the next second settles it
  const std::int64_t ns = of_day.nanoseconds();
  if (named_.has && named_tai_ == tai->seconds() && named_ns_ == ns)
    return; // another sentence of the same set
  named_ = {true, set_at_};
  named_tai_ = tai->seconds();
  named_ns_ = ns;
  reading next{named_tai_, ns, set_at_, 1, false};
  const std::int64_t after_pulse = (set_at_ - pulse_.at).ns;
  if (pulse_.has && ns == 0 && after_pulse >= 0 && after_pulse < 1'000'000'000)
    next = {named_tai_, 0, pulse_.at, pulse_.within, true};
  settle(next);
}

constexpr bool receiver::agree(const reading& a, const reading& b) const noexcept {
  const double d = ahead_of(a, b), slack = drift(a.at, b.at);
  if (a.from_pulse && b.from_pulse)
    return d <= a.good + b.good + slack && d >= -(a.good + b.good + slack);
  // Sentences come at about the same time after each second.
  if (!a.from_pulse && !b.from_pulse)
    return d <= 0.6 + slack && d >= -0.6 - slack;
  // A sentence comes from no time to a second after its pulse.
  const double early = 0.05 + slack;
  return a.from_pulse ? d <= early && d >= -1 - early : d >= -early && d <= 1 + early;
}

constexpr void receiver::settle(const reading& next) noexcept {
  if (!time_) {
    time_ = next;
    return;
  }
  if (agree(*time_, next)) {
    disagreeing_ = 0;
    doubt_ = 0;
    if (next.good <= time_->good + drift(time_->at, next.at))
      time_ = next;
    return;
  }
  const double step = ahead_of(*time_, next);
  const double size = step < 0 ? -step : step;
  doubt_ = size > doubt_ ? size : doubt_;
  disagreeing_ = disagreeing_ != 0 && agree(other_, next) ? disagreeing_ + 1 : 1;
  other_ = next;
  if (disagreeing_ < enough_to_change)
    return;
  jumped_ = timebase::ahead(timebase::s(step));
  time_ = next;
  disagreeing_ = 0;
  doubt_ = 0;
}

} // namespace vtr::nmea
