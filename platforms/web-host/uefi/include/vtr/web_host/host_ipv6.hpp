// The UEFI host's part for web::ipv6 (decision 0108 item 29), which <vtr/web/ipv6.hpp>
// includes: DHCPv6 and the address watch of the native stack (<vtr/web_host/native_ipv6.hpp>)
// on the machine, keyed from the root generator, told of each carrier change. The stack's
// IPv6 itself (the link-local address, SLAAC) is the machine's: `start` builds an IPv6 stack
// when the set's needs ask for addresses (uefi.hpp). Each address that becomes usable is
// printed on the console ("IPv6 address A at T ms since power-on"); the set tells its other
// parts of every change (the mDNS part's AAAA records, the NTP part's DNS servers), and with
// web::event_log each is logged.
#pragma once

#include <vtr/platform/platform.hpp>
#include <vtr/web_host/ipv6_option.hpp>
#include <vtr/web_host/native_ipv6.hpp>
#include <vtr/web_host/uefi.hpp>
#include <vtr/web_host/uefi_services.hpp>

namespace vtr::web::uefi_host {

// Prints each address that became usable, with the time since power-on.
struct ipv6_console_line {
  const exec::executor* ex;
  void address_usable(const io::ipv6_address& address) const noexcept {
    char text[48]; // io::format's RFC 5952 text is at most 45 characters
    text[io::format(address, text)] = 0;
    platform::print("IPv6 address %s at %lld ms since power-on\n", text,
                    static_cast<long long>(ex->now().ns / 1'000'000));
  }
};

// The watch and DHCPv6 of the IPv6 part over `Context`.
template <class Context>
using ipv6_part_base =
    web_host::native_ipv6<typename Context::frames_type, ipv6_console_line, reports_of<Context>>;

// The IPv6 part of a service set over `Context` (<vtr/web_host/uefi_services.hpp>).
template <class Context>
class option_part<ipv6, Context> : public ipv6_part_base<Context> {
public:
  explicit option_part(const Context& context)
      : ipv6_part_base<Context>(context.running.stack, context.running.ex,
                                context.running.new_key(), context.frames,
                                ipv6_console_line{&context.running.ex}) {}
};

} // namespace vtr::web::uefi_host
