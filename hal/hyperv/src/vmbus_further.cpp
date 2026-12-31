// What a driver with several channels asks of the bus besides. In a file of its own, as a program
// whose devices have one channel each links none of it.
#include <algorithm>
#include <vtr/hyperv/vmbus.hpp>

namespace vtr::hyperv {

std::optional<channel_offer> vmbus::find_further(const guid& instance, std::uint16_t number,
                                                 std::uint32_t since) const noexcept {
  std::optional<channel_offer> found;
  for (const offer_slot& slot : offers_) {
    if (!slot.live || slot.rescinded || slot.offer.subchannel != number ||
        slot.offer.instance != instance)
      continue;
    // The numbers wrap.
    const std::uint32_t age = slot.offer.serial - since;
    if (age < 0x8000'0000 && (!found || age > found->serial - since))
      found = slot.offer;
  }
  return found;
}

void vmbus::give_up(vmbus_channel& channel) noexcept {
  if (channel.offer_ == nullptr)
    return;
  gpadl_slot& rings = *channel.rings_;
  separate(channel);
  let_go(rings);
}

bool vmbus::post_further_closes(const guid& instance) noexcept {
  if (ex_->now() < retry_at_)
    return false;
  for (offer_slot& slot : offers_)
    if (slot.live && slot.close_due && slot.offer.subchannel != 0 &&
        slot.offer.instance == instance && post_offer_work(slot) == step::busy)
      return false;
  return true;
}

bool vmbus::holds(std::uint32_t share) const noexcept {
  return std::ranges::any_of(gpadls_, [share](const gpadl_slot& each) noexcept {
    return each.state != stage::free && each.id == share;
  });
}

} // namespace vtr::hyperv
