// The logger's bodies: the producer's push and the drain's merge (vtr/log/logger.hpp
// holds the contracts).
#pragma once

#include <cstddef>
#include <cstdint>
#include <vtr/log/logger.hpp>

namespace vtr::log {

template <class Config, class Sinks>
template <class... A>
void logger<Config, Sinks>::push(const site& where, const A&... args) noexcept {
  std::size_t core = 0;
  if constexpr (cores > 1)
    core = Config::core();
  ring_type& ring = rings_[core];
  record* slot = ring.reserve();
  if (slot == nullptr) {
    ring.drop();
    return;
  }
  slot->at = clock_.now();
  slot->where = &where;
  slot->core = static_cast<std::uint8_t>(core);
  slot->text_used = 0;
  std::size_t i = 0;
  (detail::put_field(*slot, i++, args), ...);
  ring.commit();
  if (core == 0 && waker_ != nullptr)
    std::exchange(waker_, nullptr)->request_cancel();
}

template <class Config, class Sinks>
const record* logger<Config, Sinks>::next() noexcept {
  record* best = nullptr;
  std::size_t best_core = 0;
  for (std::size_t c = 0; c < cores; ++c) {
    record* r = rings_[c].front();
    // Earliest instant first; on a tie the lower core, which the loop meets first.
    if (r != nullptr && (best == nullptr || r->at < best->at)) {
      best = r;
      best_core = c;
    }
  }
  if (best == nullptr)
    return nullptr;
  taken_ = static_cast<std::uint8_t>(best_core);
  taken_warning_ = best->dropped_before != 0;
  if (!taken_warning_)
    return best;
  // The gap is before `best`: report it first, at best's instant.
  warning_.at = best->at;
  warning_.where = &drop_site;
  warning_.core = best->core;
  warning_.text_used = 0;
  warning_.dropped_before = 0;
  detail::put_field(warning_, 0, std::uint64_t{best->dropped_before});
  detail::put_field(warning_, 1, std::uint64_t{best->core});
  return &warning_;
}

template <class Config, class Sinks>
void logger<Config, Sinks>::consume() noexcept {
  ++stats_.written;
  if (taken_warning_) {
    ++stats_.drop_reports;
    rings_[taken_].front()->dropped_before = 0;
    taken_warning_ = false;
    return;
  }
  rings_[taken_].pop();
}

} // namespace vtr::log
