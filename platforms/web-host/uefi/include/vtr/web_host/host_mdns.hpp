// The UEFI host's part for web::mdns (decision 0104), which <vtr/web/mdns.hpp> includes: the
// native stack's responder (<vtr/web_host/native_mdns.hpp>) on the machine, keyed from the
// root generator, told of each lease and carrier change by the host's hooks (and with
// web::ipv6 of each change of the usable IPv6 addresses, answering AAAA too), advertising
// the set's HTTP port (and HTTPS port with web::https). It prints the image's ready line
// when the name is first announced, and a fresh one when a conflict renames it, so the
// host prints none at the lease; with
// web::event_log each state change is logged too (native_mdns's reports).
#pragma once

#include <vtr/web_host/mdns_option.hpp>
#include <vtr/web_host/native_mdns.hpp>
#include <vtr/web_host/uefi.hpp>
#include <vtr/web_host/uefi_services.hpp>

namespace vtr::web::uefi_host {

// Gives each serving state to print_ready, which prints the ready line when the name is new.
struct ready_line {
  bool https = false; // the set serves HTTPS too
  void state_changed(vtr::mdns::state now, const char* hostname) const noexcept {
    if (now == vtr::mdns::state::serving)
      print_ready(hostname, https);
  }
};

// The responder of the mDNS part over `Context`.
// With web::ipv6 in the set, the dual-stack responder (AAAA beside A). With a self-signed
// web::https, the name answered for goes to the HTTPS part (the set's watch_names).
template <class Context>
using mdns_part_base =
    web_host::native_mdns<typename Context::frames_type, ready_line, reports_of<Context>,
                          Context::template has<ipv6>,
                          web_host::makes_identity<typename Context::https_type>>;

// The mDNS part of a service set over `Context` (<vtr/web_host/uefi_services.hpp>).
template <class Context>
class option_part<mdns, Context> : public mdns_part_base<Context> {
public:
  static constexpr bool reports_ready = true; // ready_line, when a name is announced

  explicit option_part(const Context& context)
      : mdns_part_base<Context>(context.running.stack, context.running.ex,
                                context.template option<mdns>(), context.running.new_key(),
                                ports(context), context.frames,
                                ready_line{.https = Context::secure}) {}

private:
  static web_host::served_ports ports(const Context& context) noexcept {
    web_host::served_ports served{};
    if constexpr (Context::secure)
      served.https = context.template option<typename Context::https_type>().port;
    else
      (void)context;
    return served;
  }
};

} // namespace vtr::web::uefi_host
