// The UEFI host's part for web::link_local (decision 0112), which <vtr/web/link_local.hpp>
// includes: the native part (<vtr/web_host/native_link_local.hpp>) on the machine, keyed
// from the root generator, told of each lease by the host's address hook, passing the
// stack's other address losses on to the DHCP client. It attaches the NIC again through the
// ARP rewrite (RFC 3927 2.5: ARP from a link-local address goes as broadcast), prints each
// change of its link-local address on the console (and with web::event_log, logs it), and
// the set (uefi_services.hpp) points its changes at every part's address_changed. The set's
// DHCP host is link_local_dhcp_host (`part_context::dhcp_host`), which the part requires at
// compile time: the client sets the BROADCAST flag while it holds no lease, and its lease
// probes share the stack's probe series with the agent's (net::probe_series).
#pragma once

#include <type_traits>
#include <utility>
#include <vtr/dhcp/dhcp.hpp>
#include <vtr/io/address.hpp>
#include <vtr/linklocal/arp.hpp>
#include <vtr/net/device.hpp>
#include <vtr/platform/platform.hpp>
#include <vtr/web_host/link_local_option.hpp>
#include <vtr/web_host/native_link_local.hpp>
#include <vtr/web_host/uefi.hpp>
#include <vtr/web_host/uefi_services.hpp>

namespace vtr::web::uefi_host {

// The link-local part of a service set over `Context` (<vtr/web_host/uefi_services.hpp>).
template <class Context>
class option_part<link_local, Context> : public web_host::native_link_local {
  static_assert(dhcp::broadcast_host<typename Context::dhcp_host>,
                "web::link_local needs a DHCP host that asks for broadcast replies");
  using dhcp_type =
      std::remove_reference_t<decltype(std::declval<typename Context::machine_type&>().dhcp)>;

public:
  explicit option_part(const Context& context)
      : native_link_local(context.running.stack, context.running.ex,
                          context.template option<link_local>(), context.running.new_key(),
                          &forward_loss, &context.running.dhcp) {
    net::attach_device<&linklocal::broadcast_link_local_arp>(context.running.stack,
                                                             context.running.nic);
  }

  // The set's fan-out of this part's changes (watch), after the console line and the event.
  void watch(void (*fn)(void*) noexcept, void* ctx) noexcept {
    fn_ = fn;
    ctx_ = ctx;
    native_link_local::watch(&print_then_tell, this);
  }
  // With web::event_log: where each change goes as the log's link-local line.
  void report_to(const reports_of<Context>& reports) noexcept { reports_ = reports; }

private:
  static void forward_loss(void* dhcp) noexcept { static_cast<dhcp_type*>(dhcp)->address_lost(); }
  // "link-local address A at T ms since power-on" (as the lease's line), or "link-local
  // address A lost to a conflict" (given up for a lease, given up); the event; then the set,
  // but for a lease, whose own hook has told it.
  static void print_then_tell(void* self, web_host::link_local_change change) noexcept {
    auto* part = static_cast<option_part*>(self);
    char text[16];
    text[io::format(change.address, text)] = 0;
    if (change.event == web_host::link_local_event::bound)
      platform::print("link-local address %s at %lld ms since power-on\n", text,
                      static_cast<long long>(part->now().ns / 1'000'000));
    else
      platform::print("link-local address %s %s\n", text, web_host::describe(change.event));
    part->reports_.link_local(change);
    if (change.event != web_host::link_local_event::leased && part->fn_ != nullptr)
      part->fn_(part->ctx_);
  }
  void (*fn_)(void*) noexcept = nullptr; // the set's fan-out (watch)
  void* ctx_ = nullptr;
  [[no_unique_address]] reports_of<Context> reports_{}; // report_to's; none without the log
};

} // namespace vtr::web::uefi_host
