// The endpoint's slots that come and go while it serves. A source of its own, so that a program
// whose slots are there from the start does not have it.
#include <vtr/core/panic.hpp>
#include <vtr/quic/endpoint.hpp>

namespace vtr::quic {

void endpoint::add_slot(std::size_t at) noexcept {
  connection& c = *slots_[at];
  VTR_ASSERT(c.state() == conn_state::idle);
  c.sit_down(*this, static_cast<std::uint32_t>(at));
}

connection* endpoint::take_slot() noexcept {
  if (list(place::free).empty())
    return nullptr;
  connection& c = *list(place::free).back().of;
  c.stand_up();
  return &c;
}

gave_way endpoint::drop_unproven(instant now, std::span<std::byte> farewell) noexcept {
  return end_unproven(instant::max(), now, farewell);
}

std::optional<gave_way> endpoint::make_room(std::size_t least, instant now,
                                            std::span<std::byte> farewell) noexcept {
  if (least == 0)
    return end_for_memory(now, farewell);
  if (least > count(place::unvalidated))
    return std::nullopt;
  const instant latest = now - unproven_for;
  gave_way last;
  // The oldest are first, so all before one that is old enough are.
  auto at = list(place::unvalidated).begin();
  for (std::size_t i = 1; i < least; ++i)
    ++at;
  if (!gives_way(*at->of, latest))
    return last;
  for (std::size_t ended = 0; ended < least; ++ended)
    last = end_unproven(latest, now, farewell);
  return last;
}

} // namespace vtr::quic
