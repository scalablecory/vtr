// What every host's mDNS part shares beside the responder (decision 0104): the ports it
// advertises, and the observer that reports the responder's state and address changes to
// the host's event log (reports.hpp). The native stack's part (native_mdns.hpp) and the
// Linux host's (linux/include/vtr/web_host/host_mdns.hpp) use it; it names no stack.
#pragma once

#include <cstdint>
#include <string_view>
#include <vtr/mdns/responder.hpp>

namespace vtr::web_host {

// The ports the responder advertises: HTTP's, and HTTPS's when the table is served on it
// (0: not).
struct served_ports {
  std::uint16_t http = 80;
  std::uint16_t https = 0;
};

namespace detail {
// What the event log calls a responder state.
constexpr std::string_view describe(vtr::mdns::state now) noexcept {
  switch (now) {
  case vtr::mdns::state::waiting_address:
    return "waits for an address";
  case vtr::mdns::state::probing:
    return "probing";
  case vtr::mdns::state::announcing:
    return "announcing";
  case vtr::mdns::state::serving:
    return "serving";
  }
  return "unknown";
}

// `Inner` (an mDNS observer) with each state change also reported to `*reports`: whether
// the hostname is the one asked for (`wanted`) says whether a conflict renamed it. Each
// change of the responder's addresses is reported too, as its cause.
template <class Inner, class Reports>
struct reported_states {
  Inner inner;
  const Reports* reports; // the host part's own, which it sets by report_to
  const char* wanted;     // the option's name
  void state_changed(vtr::mdns::state now, const char* hostname) noexcept {
    inner.state_changed(now, hostname);
    reports->mdns_state(describe(now), std::string_view(hostname),
                        std::string_view(hostname) != std::string_view(wanted));
  }
  // The whole set of addresses after a change, and what changed, before the state it
  // causes: the event log's cause line.
  void addresses_changed(const vtr::mdns::address_change& change, const char* hostname) noexcept {
    reports->mdns_addresses(change, std::string_view(hostname));
  }
};
} // namespace detail

} // namespace vtr::web_host
