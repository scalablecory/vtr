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

endpoint::gave_way endpoint::drop_unproven(instant now, std::span<std::byte> farewell) noexcept {
  return end_unproven(instant::max(), now, farewell);
}

} // namespace vtr::quic
