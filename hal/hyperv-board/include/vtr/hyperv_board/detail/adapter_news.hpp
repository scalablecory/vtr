// What a board tells the person at the machine of its network adapter: why there is no network,
// with what cures it, and that there is one again.
#pragma once

#include <string_view>
#include <vtr/hyperv/guest_error.hpp>
#include <vtr/hyperv/kept_adapter.hpp>

namespace vtr::hyperv::detail {

// The line for `why`, which is kept_adapter::why_gone's: with the cure where there is one.
constexpr std::string_view adapter_line(std::string_view why) noexcept {
  if (why == describe(guest_error::no_adapter))
    return "no network: the host offers no network adapter. Add one in Hyper-V Manager: Settings, "
           "Add Hardware, Network Adapter";
  if (why == describe(guest_error::adapter_gone))
    return "no network: the network adapter was taken away. Add one in Hyper-V Manager: Settings, "
           "Add Hardware, Network Adapter";
  if (why == describe(guest_error::adapter_unplugged))
    return "no network: the network adapter is not connected to a switch. Choose one in Hyper-V "
           "Manager: Settings, Network Adapter, Virtual switch";
  return why;
}

// Each trouble is told once, and its end when it was told.
class adapter_news {
public:
  // The line that is due now, or an empty one.
  template <class Nic>
  std::string_view look(const basic_kept_adapter<Nic>& card) noexcept {
    const char* why = nullptr;
    if (!card.link_up()) {
      if (card.stands() == kept_adapter::standing::under_way) // it may be there in a moment
        return {};
      why = card.why_gone();
    }
    if (why == told_)
      return {};
    told_ = why;
    return why == nullptr ? "there is a network adapter" : adapter_line(why);
  }

private:
  const char* told_ = nullptr; // a static text of why_gone's, or null when all is well
};

} // namespace vtr::hyperv::detail
