// The UEFI host's part for web::link_local (decision 0112), which <vtr/web/link_local.hpp>
// includes: the native part (<vtr/web_host/native_link_local.hpp>) on the machine, keyed
// from the root generator, told of each lease by the host's address hook, passing the
// stack's other address losses on to the DHCP client. It attaches the NIC again through the
// ARP rewrite (RFC 3927 2.5: ARP from a link-local address goes as broadcast), prints each
// link-local address on the console, and the set (uefi_services.hpp) points its changes at
// every part's address_changed. The DHCP client sets the BROADCAST flag while it holds no
// lease (`console_dhcp_host::broadcast_replies`), which the image's
// `vtr_app(... LINK_LOCAL)` selects: an image that passes the option without it does not
// compile.
#pragma once

#include <vtr/io/address.hpp>
#include <vtr/linklocal/arp.hpp>
#include <vtr/net/device.hpp>
#include <vtr/platform/platform.hpp>
#include <vtr/web_host/link_local_option.hpp>
#include <vtr/web_host/native_link_local.hpp>
#include <vtr/web_host/uefi.hpp>
#include <vtr/web_host/uefi_services.hpp>

#if !VTR_WEB_LINK_LOCAL
#error "web::link_local on the UEFI host needs vtr_app(... LINK_LOCAL)"
#endif

namespace vtr::web::uefi_host {

// The link-local part of a service set over `Context` (<vtr/web_host/uefi_services.hpp>).
template <class Context>
class option_part<link_local, Context> : public web_host::native_link_local {
public:
  explicit option_part(const Context& context)
      : native_link_local(context.running.stack, context.running.ex,
                          context.template option<link_local>(), context.running.new_key(),
                          &forward_loss, &context.running.dhcp) {
    net::attach_device<&linklocal::broadcast_link_local_arp>(context.running.stack,
                                                             context.running.nic);
  }

  // The set's fan-out of this part's changes (watch), after the console line.
  void watch(void (*fn)(void*) noexcept, void* ctx) noexcept {
    fn_ = fn;
    ctx_ = ctx;
    native_link_local::watch(&print_then_tell, this);
  }

private:
  static void forward_loss(void* dhcp) noexcept { static_cast<dhcp_client*>(dhcp)->address_lost(); }
  // "link-local address A at T ms since power-on" or "link-local address given up", then
  // the set.
  static void print_then_tell(void* self) noexcept {
    auto* part = static_cast<option_part*>(self);
    const io::ipv4_address address = part->address();
    if (address.is_any()) {
      platform::print("link-local address given up\n");
    } else {
      char text[16];
      text[io::format(address, text)] = 0;
      platform::print("link-local address %s at %lld ms since power-on\n", text,
                      static_cast<long long>(part->now().ns / 1'000'000));
    }
    if (part->fn_ != nullptr)
      part->fn_(part->ctx_);
  }
  void (*fn_)(void*) noexcept = nullptr; // the set's fan-out (watch)
  void* ctx_ = nullptr;
};

} // namespace vtr::web::uefi_host
