// The simulated host's part for web::link_local (decision 0112), which
// <vtr/web/link_local.hpp> includes: the native part (<vtr/web_host/native_link_local.hpp>)
// on the environment's stack, keyed from its seed, told of each simulated lease by
// environment::address_changed, and its own changes told to every part that watches
// addresses (the bundle, <vtr/web/app.hpp>, points them there). The twin has no DHCP client:
// a lease lost to a conflict goes nowhere but the event, and the environment owns the
// device, so its ARP replies stay unicast (linklocal_stack_test checks the rewrite). Its
// counters are the environment's `link_local`; with web::event_log each change is the log's
// link-local line, as on the UEFI host.
#pragma once

#include <vtr/web/app.hpp>
#include <vtr/web_host/link_local_option.hpp>
#include <vtr/web_host/native_link_local.hpp>

namespace vtr::web::sim_host {

// The link-local part of the set over `Context` (<vtr/web/app.hpp>).
template <class Context>
class option_part<link_local, Context> : public web_host::native_link_local {
public:
  explicit option_part(const Context& context)
      : native_link_local(*context.env.stack, *context.env.ex,
                          context.template option<link_local>(), key(context.env)) {
    context.env.link_local = this;
  }

  // The set's fan-out of this part's changes (watch), after the event: every change but a
  // lease's, whose own hook (environment::address_changed) has told the set.
  void watch(void (*fn)(void*) noexcept, void* ctx) noexcept {
    fn_ = fn;
    ctx_ = ctx;
    native_link_local::watch(&report_then_tell, this);
  }
  // With web::event_log: where each change goes as the log's link-local line.
  void report_to(const reports_of<Context>& reports) noexcept { reports_ = reports; }

private:
  static void report_then_tell(void* self, web_host::link_local_change change) noexcept {
    auto* part = static_cast<option_part*>(self);
    part->reports_.link_local(change);
    if (change.event != web_host::link_local_event::leased && part->fn_ != nullptr)
      part->fn_(part->ctx_);
  }
  void (*fn_)(void*) noexcept = nullptr; // the set's fan-out (watch)
  void* ctx_ = nullptr;
  [[no_unique_address]] reports_of<Context> reports_{}; // report_to's; none without the log
  // A key of its own from the environment's seed.
  static random::key key(const environment& env) noexcept {
    return random::key{env.seed.k0 ^ 0x6c696e6b6c6f6361ull, env.seed.k1};
  }
};

} // namespace vtr::web::sim_host
