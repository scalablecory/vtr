// Whom to ask for the time, when, and what to believe (RFC 5905 as SNTP uses it, RFC 4330).
#include <vtr/ntp/detail/asking.hpp>

#include <algorithm>
#include <vtr/ntp/client.hpp>

namespace vtr::ntp {

namespace {

// Seconds may count on after 2017: the difference between the scales cancels out here.
constexpr leap_table leaps = leap_table::builtin();

// The middle of the years that a timestamp of 32 bits can mean here, 1972 to 2108. The computer's
// own clock has no part in it: it may be what is wrong.
constexpr instant middle = *leaps.to_tai({timebase::days_from_civil(2040, 2, 1) * 86400, 0, false});

constexpr duration exactly(time::duration length) noexcept {
  return duration::nanoseconds(length.ns);
}
constexpr duration size_of(duration length) noexcept {
  return length < duration{} ? -length : length;
}
constexpr duration half(duration length) noexcept { return duration::from_q64(length.v >> 1); }
// Never less than it is.
constexpr time::duration rounded_up(duration length) noexcept {
  return time::nanoseconds(length.ns_floor() + 1);
}
constexpr time::duration drift_in(time::duration passed) noexcept {
  const std::int64_t millions = passed.ns / 1'000'000; // divided first: the least has no opposite
  return time::nanoseconds(((millions < 0 ? -millions : millions) + 1) * answer::drift_per_million);
}
// How fine the server reads its clock, 2^exponent seconds; one that is far under a nanosecond
// makes no difference.
constexpr duration precision_of(int exponent) noexcept {
  return duration::from_q64(timebase::q64(1)
                            << static_cast<unsigned>(64 + std::max(exponent, -40)));
}
// How far the server's clock may be from the reference: its root distance without the way to us.
constexpr duration server_error(const packet& said) noexcept {
  return half(from_short(said.root_delay)) + from_short(said.root_dispersion);
}
constexpr bool too_wide(const packet& said) noexcept {
  return said.precision >= 0 ||
         server_error(said) + precision_of(said.precision) > duration::seconds(1);
}
// RFC 5905 A.5.1.1: a clock that was last set after it said the time.
constexpr bool set_later(const packet& said) noexcept {
  return !said.reference.zero() &&
         static_cast<std::int64_t>(said.transmit.raw() - said.reference.raw()) < 0;
}
constexpr bool can_be_a_server(const io::ipv6_address& at) noexcept {
  if (!at.is_v4_mapped())
    return !at.is_any() && !at.is_multicast();
  const io::ipv4_address four = at.v4();
  return !four.is_any() && !four.is_multicast() && !four.is_broadcast();
}

} // namespace

reading answer::at(time::instant now) const noexcept {
  const time::duration passed = now - when;
  const auto then = leaps.to_utc(told);
  const auto utc = leaps.to_utc(told + exactly(passed));
  time::duration may_be_wrong = error + drift_in(passed);
  if (leap != leap_second::none && then && utc && utc->posix / 86400 != then->posix / 86400)
    may_be_wrong += time::seconds(1);
  return {utc.value_or(timebase::utc_time{}), may_be_wrong};
}

namespace detail {

instant asking::stopwatch(time::instant now) const noexcept {
  return middle + exactly(now - began_);
}

// --- the name ---------------------------------------------------------------------------------

void asking::found(const io::ipv6_address& at) noexcept {
  if (!can_be_a_server(at) || known_ == places_.size())
    return;
  for (const place& each : places_)
    if (each.at == at)
      return;
  places_[known_++].at = at;
}

void asking::looked_up(std::optional<ask_error> why) noexcept {
  --lookups_;
  if (why && *why != ask_error::no_such_name)
    name_trouble_ = *why;
}

// --- whom to ask, and when --------------------------------------------------------------------

// The first of the other family than the last, else the first.
asking::place* asking::fresh_one() noexcept {
  place* any = nullptr;
  for (place& each : std::span(places_).first(known_)) {
    if (each.is != place::fresh)
      continue;
    if (last_ && each.at.is_v4_mapped() != last_->at.is_v4_mapped())
      return &each;
    if (!any)
      any = &each;
  }
  return any;
}

asking::order asking::ask(place& whom, time::instant now) noexcept {
  question& asks = whom.waiting[whom.times % whom.waiting.size()];
  asks = {timestamp::from_raw(numbers_.next() | 1), now}; // never zero
  whom.is = place::asked;
  whom.last = now;
  whom.due = now + spacing * (std::int64_t{1} << std::min<unsigned>(whom.times, 16));
  ++whom.times;
  first_after_ = now + head_start;
  last_ = &whom;
  // The rest is zero: what this computer's clock says is nobody's business (RFC 9109).
  packet said;
  said.version = 4;
  said.mode = static_cast<std::uint8_t>(mode::client);
  said.transmit = asks.number;
  order out{order::send, end_, {whom.at, how_.port}, {}};
  (void)encode(said, out.question);
  return out;
}

asking::order asking::next(time::instant now) noexcept {
  if (!over_ && now >= end_)
    best_ ? finish() : give_up();
  if (over_)
    return {order::over, now, {}, {}};
  if (chosen_) {
    const time::instant after = chosen_->last + spacing;
    if (now < after)
      return {order::wait, std::min(after, end_), {}, {}};
    if (more_ == 0) { // the last one was lost
      finish();
      return {order::over, now, {}, {}};
    }
    --more_;
    return ask(*chosen_, now);
  }

  time::instant until = end_;
  if (place* const fresh = fresh_one()) {
    if (now >= first_after_)
      return ask(*fresh, now);
    until = std::min(until, first_after_);
  }
  bool anybody = lookups_ != 0;
  for (place& each : std::span(places_).first(known_)) {
    if (each.is == place::out)
      continue;
    anybody = true;
    if (each.is != place::asked)
      continue;
    if (now >= each.due)
      return ask(each, now);
    until = std::min(until, each.due);
  }
  if (anybody)
    return {order::wait, until, {}, {}};
  give_up();
  return {order::over, now, {}, {}};
}

void asking::not_sent(time::instant now, ask_error why, bool lasts) noexcept {
  if (over_ || !last_)
    return;
  --last_->times;
  last_->waiting[last_->times % last_->waiting.size()].number = {};
  last_->due = now + send_pause;
  first_after_ = now;
  last_->trouble = why;
  if (!chosen_ && (why == ask_error::only_ipv6 || (lasts && last_->stuck)))
    last_->is = place::out;
  last_->stuck = lasts;
}

// --- what to believe --------------------------------------------------------------------------

void asking::heard(std::span<const std::byte> datagram, const io::ipv6_endpoint& from,
                   time::instant now) noexcept {
  const auto said = decode(datagram);
  if (over_ || !said || from.port() != how_.port)
    return;
  const auto by = std::ranges::find_if(places_, [&](const place& each) {
    return each.is == place::asked && each.at == from.address();
  });
  if (by == places_.end() || (chosen_ && &*by != chosen_)) // two servers' clocks are not compared
    return;
  const auto asks = std::ranges::find_if(by->waiting, [&](const question& each) {
    return !each.number.zero() && each.number == said->origin;
  });
  if (asks == by->waiting.end())
    return; // late beyond use, a second time, or from somebody who guesses
  const question to = *asks;
  asks->number = {};

  const instant t1 = stopwatch(to.sent);
  const instant t4 = stopwatch(now);
  const verdict judged = judge_reply(*said, to.number, t1, t4, leaps);
  if (judged.what == verdict::kiss) {
    const std::uint32_t why = judged.kiss_code;
    return refused(*by,
                   why == rate_code                             ? ask_error::asked_too_often
                   : why == code("INIT") || why == code("STEP") ? ask_error::not_synchronized
                                                                : ask_error::refuses,
                   now);
  }
  if (judged.what == verdict::unsynchronized)
    return refused(*by, ask_error::not_synchronized, now);
  if (said->mode == static_cast<std::uint8_t>(mode::server) && too_wide(*said))
    return refused(*by, ask_error::too_uncertain, now);
  if (judged.what != verdict::accepted || set_later(*said)) {
    senseless_ = true; // it is asked again: the last second of a day with a leap second is one
    return;
  }
  // judge_reply has cut a negative one off, which tells of a clock that jumped forward.
  const duration there =
      *to_instant(said->transmit, t1, leaps) - *to_instant(said->receive, t1, leaps);
  const duration round_trip = (t4 - t1) - there;
  if (round_trip < duration::seconds(-1))
    return refused(*by, ask_error::clock_jumped, now);
  believe(*by, *said, judged.s.offset, round_trip, t4 - t1, now);
}

void asking::believe(place& whom, const packet& said, duration offset, duration round_trip,
                     duration wait, time::instant now) noexcept {
  // Under zero, the server's clock went forward between its two stamps, by at least so much more
  // than the way took: all that is known of the way is that it is not longer than the wait.
  const bool stepped = round_trip < duration{};
  const duration way = stepped ? wait : round_trip;
  const duration by_way =
      (stepped ? wait - half(round_trip) : half(round_trip)) + precision_of(said.precision);
  const instant told = stopwatch(now) + offset;
  if (best_) {
    const answer& before = best_->said;
    const time::duration passed = now - before.when;
    const duration apart = size_of((told - before.told) - exactly(passed)) - by_way -
                           best_->by_way - exactly(drift_in(passed));
    if (apart > exactly(step)) {
      best_.reset();
      return refused(whom, ask_error::clock_jumped, now);
    }
    wandered_ = std::max(wandered_, apart);
  }
  const bool first = !best_;
  chosen_ = &whom;
  if (first) // no more to one server than a burst has, those that it did not answer included
    more_ = std::min(more_, ask_options::most_exchanges - std::min<unsigned>(whom.times, 8));
  if (first || by_way < best_->by_way)
    best_ = best_answer{{.error = {},
                         .round_trip = rounded_up(way),
                         .stratum = said.stratum,
                         .leap = static_cast<leap_second>(said.leap),
                         .server = whom.at,
                         .told = told,
                         .when = now},
                        by_way,
                        server_error(said)};
  // Nothing more to ask, and no answer to the last of several questions still on its way.
  if (more_ == 0 && (first || whom.waiting[(whom.times - 1u) % whom.waiting.size()].number.zero()))
    finish();
}

void asking::refused(place& by, ask_error why, time::instant now) noexcept {
  by.is = place::out;
  if (best_)
    return finish(); // what there is counts
  refusal_ = why;
  chosen_ = nullptr;
  more_ = how_.exchanges - 1;
  wandered_ = {};
  // The next address is asked at once, but it may be the same server's.
  first_after_ = why == ask_error::asked_too_often ? now + spacing : now;
}

void asking::finish() noexcept {
  over_ = true;
  result_ = best_->said;
  result_->error = rounded_up(best_->by_way + best_->by_server + wandered_);
}

void asking::give_up() noexcept {
  over_ = true;
  if (known_ == 0)
    why_ = lookups_ == 0 ? name_trouble_ : ask_error::names_silent;
  else if (refusal_)
    why_ = *refusal_;
  else if (senseless_)
    why_ = ask_error::broken_answer;
  else // a question that did not leave is not counted in `times`
    why_ = std::ranges::any_of(places_, [](const place& each) { return each.times != 0; })
               ? ask_error::nobody_answers
               : why_no_way();
}

ask_error asking::why_no_way() const noexcept {
  const auto all = std::span(places_).first(known_);
  // What somebody can change comes before what is so on many machines, as no way over IPv6 is.
  for (const ask_error first : {ask_error::held_back, ask_error::no_memory})
    if (std::ranges::any_of(all, [&](const place& each) { return each.trouble == first; }))
      return first;
  const bool lacks_ipv6 = std::ranges::all_of(all, [](const place& each) {
    return each.trouble == ask_error::only_ipv6 && !each.at.is_v4_mapped();
  });
  if (!lacks_ipv6)
    return ask_error::no_way;
  // It may have IPv4 addresses that the name servers did not tell.
  return name_trouble_ == ask_error::no_such_name ? ask_error::only_ipv6 : name_trouble_;
}

} // namespace detail
} // namespace vtr::ntp
