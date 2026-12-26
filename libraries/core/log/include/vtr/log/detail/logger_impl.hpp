// The logger's bodies: the producer's push and the drain's merge (vtr/log/logger.hpp
// holds the contracts).
#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <vtr/log/logger.hpp>

namespace vtr::log {

template <class Config, class Sinks>
std::uint32_t logger<Config, Sinks>::next_id() noexcept {
  const std::size_t core = calling_core();
  for (;;) {
    const auto id = static_cast<std::uint32_t>(++started_[core] * cores + core);
    if (id != 0) // the counter wrapped onto 0 (core 0 only): take the next
      return id;
  }
}

template <class Config, class Sinks>
template <class Stamp, class... A>
void logger<Config, Sinks>::push(const site& where, const Stamp& stamp, const A&... args) noexcept {
  std::size_t core = 0;
  if constexpr (cores > 1)
    core = Config::core();
  ring_type& ring = rings_[core];
  record* slot = ring.reserve();
  if (slot == nullptr) {
    ring.drop();
    return;
  }
  if constexpr (std::same_as<Stamp, op_stamp>) {
    slot->at = stamp.at;
    slot->op = stamp.id;
    slot->values[record::link_slot].link = {stamp.started.ns, stamp.parent};
  } else if constexpr (std::same_as<Stamp, at_stamp>) {
    slot->at = stamp.at;
  } else {
    slot->at = clock_.now();
  }
  slot->where = &where;
  slot->core = static_cast<std::uint8_t>(core);
  slot->text_used = 0;
  [[maybe_unused]] std::size_t i = 0; // unused by a record with no field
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
  if (best == nullptr) {
    // Every ring empty: drops with no record after them are reported now.
    for (std::size_t c = 0; c < cores; ++c) {
      const std::uint64_t n = rings_[c].unreported();
      if (n != 0)
        return drop_warning(c, clock_.now(), n);
    }
    return nullptr;
  }
  const std::uint32_t gap = rings_[best_core].unreported_before(*best);
  if (gap != 0) // the gap is before `best`: report it first, at best's instant
    return drop_warning(best_core, best->at, gap);
  taken_ = static_cast<std::uint8_t>(best_core);
  warning_count_ = 0;
  return best;
}

template <class Config, class Sinks>
const record* logger<Config, Sinks>::drop_warning(std::size_t core, time::instant at,
                                                  std::uint64_t count) noexcept {
  taken_ = static_cast<std::uint8_t>(core);
  warning_count_ = count;
  warning_.at = at;
  warning_.where = &drop_site;
  warning_.core = static_cast<std::uint8_t>(core);
  warning_.text_used = 0;
  warning_.drops = 0;
  detail::put_field(warning_, 0, count);
  detail::put_field(warning_, 1, std::uint64_t{core});
  return &warning_;
}

template <class Config, class Sinks>
void logger<Config, Sinks>::consume() noexcept {
  ++stats_.written;
  if (warning_count_ != 0) {
    ++stats_.drop_reports;
    rings_[taken_].reported(warning_count_);
    warning_count_ = 0;
    return;
  }
  rings_[taken_].pop();
}

} // namespace vtr::log
