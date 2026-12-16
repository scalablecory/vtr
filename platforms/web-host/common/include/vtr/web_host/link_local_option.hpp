// The IPv4 link-local host option, `web::link_local` (options.hpp, decision 0112), which
// <vtr/web/link_local.hpp> declares for an application and each host's part for it
// includes, and the changes its part reports (native_link_local.hpp's watch, the event
// log's link_local line).
#pragma once

#include <cstdint>
#include <vtr/io/address.hpp>
#include <vtr/time/time.hpp>
#include <vtr/web_host/options.hpp>

namespace vtr::web_host {

// What happened to the part's link-local address.
enum class link_local_event : std::uint8_t {
  bound,   // the agent probed, announced and bound it
  lost,    // a conflict took it (RFC 3927 2.5): the agent goes on to another candidate
  leased,  // a lease replaced it (the lease's own hook has told the host's parts)
  dropped, // given up without a lease (the part stopped)
};

// One change: the event and the address it concerns.
struct link_local_change {
  link_local_event event;
  io::ipv4_address address;
};

// What the console and the event log say after the address: "bound", "lost to a conflict",
// "given up for a lease", "given up".
[[nodiscard]] constexpr const char* describe(link_local_event event) noexcept {
  switch (event) {
  case link_local_event::bound:
    return "bound";
  case link_local_event::lost:
    return "lost to a conflict";
  case link_local_event::leased:
    return "given up for a lease";
  case link_local_event::dropped:
    return "given up";
  }
  return "changed";
}

} // namespace vtr::web_host

namespace vtr::web {

// An application's request for an IPv4 link-local address (RFC 3927) when DHCP gives
// none: on a host with the native stack (the UEFI images, the twin), once `after` has
// passed with no lease the host claims an address in 169.254/16 (linklocal::agent), serves
// on it (mDNS answers with it), and drops it when a lease arrives; DHCP keeps trying
// throughout. On the Linux host the OS owns the addresses: the option does nothing there.
struct link_local {
  // How long the host waits with no lease, from its start or the loss of a lease, before it
  // claims a link-local address (decision 0112 item 7: two DISCOVERs gone unanswered).
  time::duration after = time::seconds(10);
  static constexpr web_host::option_needs needs{};
};

} // namespace vtr::web
