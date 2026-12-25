// The bodies of gpsdo::ensemble_clock (ensemble_clock.hpp).
#pragma once

#include <new>

#include <vtr/gpsdo/ensemble_clock.hpp> // IWYU pragma: keep

namespace vtr::gpsdo {

constexpr const char* describe(blame who) noexcept {
  switch (who) {
  case blame::none:
    return "all of them agree";
  case blame::local:
    return "all of them have moved at once: it is the quartz that they are read against";
  case blame::member:
    return "one of them is off";
  case blame::source:
    return "those under one sky are off";
  case blame::several:
    return "more than one is off";
  case blame::either:
    return "two of them part, and too slowly to tell which one is off";
  }
  return "unknown";
}

template <std::size_t N>
typename ensemble_clock<N>::filter::config
ensemble_clock<N>::filter_config(const ensemble_clock_config<N>& config) noexcept {
  VTR_ASSERT(config.valid());
  typename filter::config made;
  made.monitor.gate_alpha = 1e-6; // as in the clock: a person reads of each
  // A group says who fails together. How far, second() puts in the variances of the pulses.
  for (auto& group : made.groups)
    group.variance = filter::pinned;
  int groups = 0;
  for (std::size_t i = 0; i < N; ++i) {
    const ensemble_member& from = config.members[i];
    member_config& to = made.members[i];
    const double jitter = (*from.is_.jitter).seconds();
    to.variance = jitter * jitter;
    if (from.quartz_) {
      to.noise = from.quartz_->wanders;
      continue;
    }
    to.role = member_role::reference;
    const std::size_t first = config.first_under(i);
    if (first == i)
      continue;
    if (made.members[first].group < 0)
      made.members[first].group = groups++;
    to.group = made.members[first].group;
  }
  return made;
}

template <std::size_t N>
typename ensemble_clock<N>::kept ensemble_clock<N>::keep(const ensemble_clock_config<N>& config,
                                                         std::size_t which) noexcept {
  const ensemble_member& member = config.members[which];
  const double jitter = (*member.is_.jitter).seconds();
  std::optional<double> told;
  if (member.is_.lasting)
    told = member.is_.lasting->seconds();
  return {.jitter = jitter,
          .cable = member.is_.cable.seconds(),
          .lasting = told,
          .receives = !member.quartz_,
          .sky = config.first_under(which),
          .finds = lasting_error(jitter)};
}

template <std::size_t N>
ensemble_clock<N>::ensemble_clock(const ensemble_clock_config<N>& config) noexcept
    : ensemble_clock(config, std::make_index_sequence<N>{}) {}

template <std::size_t N>
template <std::size_t... I>
ensemble_clock<N>::ensemble_clock(const ensemble_clock_config<N>& config,
                                  std::index_sequence<I...>) noexcept
    : filter_(filter_config(config)), members_{keep(config, I)...},
      together_(config.together.seconds()) {
  while (!members_[first_receiver_].receives)
    ++first_receiver_;
}

// What each member is worth is kept, and what was found of its error.
template <std::size_t N>
void ensemble_clock<N>::begin(const clock& steered) noexcept {
  auto config = filter_.configuration();
  config.local = (*steered.config_.quartz).wanders;
  // In its place: a second filter on the stack would be 13 KiB for three members.
  filter_.~filter();
  ::new (static_cast<void*>(&filter_)) filter(config);
  second_ = steered.second_ - 1;
  code_ = steered.code_;
  for (kept& member : members_) {
    member.last = 0;
    member.doubted = false;
    member.missed = 0;
    member.wild = false;
  }
  pair_ = {-1, -1};
  between_.forget();
  turned_ = 0;
  running_ = true;
}

// How many receivers are heard under this one's sky, itself among them.
template <std::size_t N>
int ensemble_clock<N>::under_its_sky(std::size_t which,
                                     const clock_reading (&seen)[N]) const noexcept {
  int heard = 1;
  for (std::size_t i = 0; i < N; ++i)
    if (i != which && members_[i].sky == members_[which].sky && seen[i].caught)
      ++heard;
  return heard;
}

// What a member's pulses may be off by, beside their jitter. The error of a sky counts in
// each of its receivers as often as there are receivers: together they weigh as one witness.
template <std::size_t N>
void ensemble_clock<N>::weigh(const clock& steered, const clock_reading (&seen)[N]) noexcept {
  const double tick = steered.step();
  double weights = 0, own_errors = 0;
  std::array<double, N> of_sky{};
  for (std::size_t i = 0; i < N; ++i) {
    kept& member = members_[i];
    double own = 0, common = 0;
    int heard = 1;
    if (member.receives) {
      own = member.lasting ? *member.lasting
                           : (steered.steady_ ? member.finds.believed() : member.jitter);
      heard = under_its_sky(i, seen);
      common = filter_.configuration().members[i].group < 0 ? 0.0 : together_;
    }
    // Of two that parted each may be the one that is off.
    const double parted = paired(i) ? halfway() : 0;
    const double variance = member.jitter * member.jitter + tick * tick / 12 + own * own +
                            heard * common * common + parted * parted;
    member.allowed = tick / 2 + 3 * fmath::sqrt(own * own + common * common);
    filter_.expect_noise(i, variance, member.allowed + 2 * parted);
    if (!member.receives || !seen[i].caught || member.doubted ||
        filter_.status(i).state != source_state::healthy)
      continue;
    weights += 1 / variance;
    own_errors += own * own / (variance * variance);
    of_sky[member.sky] += common / variance;
  }
  if (weights <= 0)
    return; // nobody is heard: what was known of the error stays
  // The errors that last are in no surprise of the filter: here is what is left of them in
  // the mean.
  for (const double sky : of_sky)
    own_errors += sky * sky;
  unsure_ = own_errors / (weights * weights) + tick * tick / 12;
}

// If only two receivers have a say, they are compared through the quartz.
template <std::size_t N>
void ensemble_clock<N>::compare() noexcept {
  std::array<int, 2> now{-1, -1};
  int have = 0;
  for (std::size_t i = 0; i < N; ++i) {
    kept& member = members_[i];
    member.missed = member.phase ? 0 : member.missed + 1;
    if (!member.receives || member.doubted || member.missed > 10)
      continue;
    if (have < 2)
      now[static_cast<std::size_t>(have)] = static_cast<int>(i);
    ++have;
  }
  if (have != 2)
    now = {-1, -1};
  if (now != pair_) {
    pair_ = now;
    between_.forget();
  }
  if (have != 2)
    return;
  const auto first = static_cast<std::size_t>(now[0]), second = static_cast<std::size_t>(now[1]);
  const auto &a = members_[first].phase, &b = members_[second].phase;
  if (a && b) {
    // A jump is not a parting: the filter would believe the one that jumped the more for it.
    const auto calm = [&](std::size_t which) {
      const member_status& is = filter_.status(which);
      return is.kind != fault::outlier && is.state == source_state::healthy;
    };
    between_.add(turned_, *a, *b, calm(first) && calm(second));
  } else {
    between_.pass(turned_);
  }
  const auto noise = [&](std::size_t which) {
    return members_[which].jitter * members_[which].jitter / detail::third_witness::minute;
  };
  between_.judge(filter_.configuration().local, {noise(first), noise(second)});
}

// Of two that parted by more than both may be off, one is doubted if the quartz says which;
// if not, neither is.
template <std::size_t N>
void ensemble_clock<N>::part() noexcept {
  if (pair_[1] < 0)
    return;
  const auto of = [&](std::size_t which) -> kept& {
    return members_[static_cast<std::size_t>(pair_[which])];
  };
  if (of(0).doubted || of(1).doubted || between_.apart() <= of(0).allowed + of(1).allowed)
    return;
  if (of(0).wild || of(1).wild)
    return; // a jump: the filter decides in some seconds
  if (between_.guilty() < 0) {
    fault_ = {.kind = blame::either};
    return;
  }
  kept& guilty = of(static_cast<std::size_t>(between_.guilty()));
  guilty.doubted = true;
  guilty.apart = 0;
  guilty.minute = 0;
}

// A receiver that was found wrong while another one was right has no say until it agrees with the
// rest for a minute, on average. Taken back at its new place, as the filter would, one that drifts
// would pull the others along step by step. When the rest is gone, the ensemble is less and less
// sure, until it agrees with that receiver again.
template <std::size_t N>
void ensemble_clock<N>::doubt() noexcept {
  for (std::size_t i = 0; i < N; ++i) {
    kept& member = members_[i];
    if (!member.receives || !member.phase)
      continue;
    if (!member.doubted) {
      if (filter_.status(i).state == source_state::healthy) {
        member.wild = filter_.status(i).kind == fault::outlier;
        continue;
      }
      // One that jumps is found by its jump. Of two that part slowly the filter only knows
      // which one it was closer to: part() asks the quartz.
      if (paired(i) && !member.wild) {
        filter_.watch_again(i);
        if (fault_.kind == blame::member && fault_.member == static_cast<int>(i))
          fault_ = {};
        continue;
      }
      for (std::size_t j = 0; j < N; ++j)
        member.doubted = member.doubted || (members_[j].receives && filter_.status(j).used);
      member.apart = 0;
      member.minute = 0;
      continue;
    }
    member.apart += (filter_.time().phase - *member.phase) / 60;
    if (++member.minute < 60)
      continue;
    const double variance = filter_.configuration().members[i].variance / 60;
    const double spread = fmath::sqrt(filter_.filter().variance(0) + unsure_ + variance);
    if (fmath::fabs(member.apart) <= member.allowed + 2 * spread) {
      member.doubted = false;
      filter_.watch_again(i);
    }
    member.apart = 0;
    member.minute = 0;
  }
  part();
  if (fault_.kind != blame::none)
    return;
  // Of those without a say the filter knows nothing.
  for (std::size_t i = 0; i < N; ++i) {
    if (!members_[i].doubted || !members_[i].phase)
      continue;
    if (fault_.kind == blame::none)
      fault_ = {.kind = blame::member, .member = static_cast<int>(i)};
    else if (fault_.kind != blame::several)
      fault_.kind = members_[i].sky == members_[static_cast<std::size_t>(fault_.member)].sky
                        ? blame::source
                        : blame::several;
  }
}

template <std::size_t N>
void ensemble_clock<N>::second(const clock& steered, const clock_reading (&seen)[N]) noexcept {
  if (running_ && steered.second_ == second_)
    return; // the clock has seen no new second
  fault_ = {};
  times_ = {};
  if (!steered.locked_once_ || !steered.zero_) {
    running_ = false;
    return;
  }
  if (!running_)
    begin(steered);
  // Seconds in which nobody called. The clock counts them too, a day of them at most.
  for (++second_; second_ < steered.second_; ++second_) {
    filter_.update({});
    between_.pass(turned_);
    turned_ = 0;
  }

  const std::int64_t hz = steered.hz();
  const double step = steered.step();
  std::array<phase_sample, N> pulses{};
  weigh(steered, seen);
  for (std::size_t i = 0; i < N; ++i) {
    kept& member = members_[i];
    member.phase.reset();
    const auto& correction = seen[i].correction;
    if (!seen[i].caught || (correction && !correction->finite()))
      continue;
    const std::int64_t since = steered.apart(*seen[i].caught, steered.anchor_ + second_ * hz);
    // The whole seconds that bring it closest to the last one.
    const std::int64_t moved = since - member.last;
    const std::int64_t at = since - (moved + (moved < 0 ? -hz / 2 : hz / 2)) / hz * hz;
    if (!member.receives)
      member.last = at;
    member.phase = (static_cast<double>(at) + 0.5) * step - member.cable +
                   (correction ? correction->seconds() : 0.0);
    pulses[i] = {!member.doubted, second_, *member.phase};
  }
  fault_ = filter_.update(pulses).fault;
  compare();
  doubt();

  for (std::size_t i = 0; i < N; ++i)
    if (members_[i].receives && filter_.status(i).used)
      members_[i].finds.add(filter_.status(i).residual);

  times_.ensemble = quality(0);
  times_.quartz = quality(filter_.time().phase + steered.loop_.output_offset());
  times_.receiver = pulse_of(first_receiver_);

  turned_ = steered.between(code_, steered.code_).change;
  filter_.applied_local(turned_);
  code_ = steered.code_;
}

template <std::size_t N>
time_quality ensemble_clock<N>::quality(double off) const noexcept {
  // Halfway between two that parted, either may be right.
  const double parted = halfway() * halfway();
  const double spread =
      fmath::sqrt(filter_.filter().variance(0) + (parted > unsure_ ? parted : unsure_));
  return {.off = timebase::ahead(timebase::s(off)),
          .good_to = timebase::s(fmath::fabs(off) + 2 * spread)};
}

template <std::size_t N>
std::optional<time_quality> ensemble_clock<N>::pulse_of(std::size_t which) const noexcept {
  if (!running_ || !members_[which].phase)
    return std::nullopt;
  return quality(filter_.time().phase - *members_[which].phase);
}

template <std::size_t N>
std::optional<timebase::instant> ensemble_clock<N>::time_at(const clock& steered,
                                                            std::uint64_t count) const noexcept {
  const auto time = steered.time_at(count);
  if (!running_ || !time)
    return std::nullopt;
  // To a femtosecond.
  constexpr double femto = 1e15;
  const double off = times_.quartz.off.ahead().seconds();
  return *time - timebase::duration::ratio(static_cast<std::int64_t>(off * femto),
                                           static_cast<std::int64_t>(femto));
}

} // namespace vtr::gpsdo
