// web::wall_clock's bodies (vtr/web/wall_clock.hpp, which declares them with their
// contracts).
#include <vtr/web/wall_clock.hpp>

namespace vtr::web {

namespace {
constexpr std::int64_t ns_per_s = 1'000'000'000;

// The leap table's newest change as TAI: the raw clock's zero (the header comment).
ntp::instant epoch_of(const timebase::leap_table& leaps) noexcept {
  if (leaps.size() == 0)
    return {};
  const auto& last = leaps[leaps.size() - 1];
  return ntp::instant::from_seconds(last.posix + last.tai_minus_utc);
}
} // namespace

wall_clock::wall_clock(raw_fn raw, const void* raw_ctx, const timebase::leap_table& leaps,
                       std::uint32_t holdover_s) noexcept
    : raw_(raw), raw_ctx_(raw_ctx), leaps_(&leaps), epoch_(epoch_of(leaps)),
      holdover_ns_(static_cast<std::int64_t>(holdover_s) * ns_per_s), steer_(epoch_of(leaps)) {}

ntp::instant wall_clock::raw_tai() const noexcept {
  return epoch_ + ntp::duration::nanoseconds(raw_(raw_ctx_));
}

bool wall_clock::seed(std::int64_t unix_s) noexcept {
  if (synced_ || leaps_->size() == 0)
    return false;
  const auto& last = (*leaps_)[leaps_->size() - 1];
  constexpr std::int64_t era_half = std::int64_t{1} << 31;
  if (unix_s < last.posix || unix_s - last.posix >= era_half)
    return false;
  const auto tai = leaps_->to_tai({unix_s, 0, false});
  if (!tai)
    return false;
  // The raw clock's zero, so that its reading now is `unix_s` (the steering is still the
  // identity: no adjustment yet).
  epoch_ = *tai - ntp::duration::nanoseconds(raw_(raw_ctx_));
  seeded_ = true;
  return true;
}

void wall_clock::adjust(const ntp::adjustment& change, double offset, std::uint8_t stratum,
                        std::uint8_t leap) noexcept {
  const bool stepped = change.what == ntp::adjustment::kind::stepped;
  if (!stepped && change.what != ntp::adjustment::kind::slewed)
    return;
  steer_.apply(change, raw_tai());
  synced_ = true;
  adjusted_ns_ = raw_(raw_ctx_);
  offset_ = stepped ? change.step : offset;
  stratum_ = stratum;
  leap_ = leap;
}

std::optional<wall_time> wall_clock::now() const noexcept {
  if (!synced_ && !seeded_)
    return std::nullopt;
  const std::int64_t raw = raw_(raw_ctx_);
  const auto utc = leaps_->to_utc(steer_.at(epoch_ + ntp::duration::nanoseconds(raw)));
  if (!utc)
    return std::nullopt;
  wall_time t;
  // The fraction (2^-64 s) in nanoseconds: its top 32 bits times 10^9, over 2^32.
  const std::uint64_t frac_ns = ((utc->fraction >> 32) * 1'000'000'000u) >> 32;
  t.unix_ns = utc->posix * ns_per_s + static_cast<std::int64_t>(frac_ns);
  if (!synced_)
    return t; // the RTC's: wall_time's defaults claim nothing else
  const std::int64_t since = raw - adjusted_ns_;
  t.quality = since > holdover_ns_ ? time_quality::past_holdover : time_quality::synchronized;
  t.offset = offset_;
  t.since_sync = static_cast<double>(since) / 1e9; // exact for whole seconds
  t.stratum = stratum_;
  t.leap = leap_;
  return t;
}

std::optional<std::int64_t> wall_clock::unix_time() const noexcept {
  const auto t = now();
  if (!t || t->quality == time_quality::rtc)
    return std::nullopt;
  // Floor division: a time before 1970 rounds down.
  return t->unix_ns >= 0 ? t->unix_ns / ns_per_s : -((-t->unix_ns + ns_per_s - 1) / ns_per_s);
}

time_status wall_clock::status() const noexcept {
  time_status s;
  if (hooks_ != nullptr && hooks_->status != nullptr)
    hooks_->status(hooks_ctx_, s);
  s.now = now();
  return s;
}

std::uint32_t wall_clock::next_poll_s() const noexcept {
  std::uint32_t s = 1;
  if (hooks_ != nullptr && hooks_->next_poll_s != nullptr)
    s = hooks_->next_poll_s(hooks_ctx_);
  return s < 1 ? 1 : s;
}

} // namespace vtr::web
