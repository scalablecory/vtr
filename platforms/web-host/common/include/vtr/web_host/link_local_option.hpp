// The IPv4 link-local host option, `web::link_local` (options.hpp, decision 0112), which
// <vtr/web/link_local.hpp> declares for an application and each host's part for it
// includes.
#pragma once

#include <vtr/time/time.hpp>
#include <vtr/web_host/options.hpp>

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
