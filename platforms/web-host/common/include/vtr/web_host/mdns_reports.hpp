// What every host's mDNS part shares beside the responder (decision 0104): the ports it advertises
// and each instance's TXT record, the watch that gives the HTTPS part the name it answers for, and
// the observer that reports the responder's state and address changes to the host's event log
// (reports.hpp). The native stack's part (native_mdns.hpp) and the Linux host's
// (linux/include/vtr/web_host/host_mdns.hpp) use it; it names no stack.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vtr/mdns/responder.hpp>
#include <vtr/web_host/reports.hpp>

namespace vtr::web_host {

// The TXT record of each instance both parts advertise: "path=/" (RFC 6763 6.3), as
// examples/web-app's.
inline constexpr std::byte path_txt[] = {std::byte{6},   std::byte{'p'}, std::byte{'a'},
                                         std::byte{'t'}, std::byte{'h'}, std::byte{'='},
                                         std::byte{'/'}};

// The ports the responder advertises: HTTP's, and HTTPS's when the table is served on it
// (0: not).
struct served_ports {
  std::uint16_t http = 80;
  std::uint16_t https = 0;
};

// Who hears the name the responder answers for at each of its state changes, so a
// self-signed certificate names the label a conflict made it take (RFC 6762 9, "vtr-2";
// decision 0108 item 19): the host's HTTPS part, which reissues when the label is new. The
// host sets it once its parts are built (watch_names); until then `named` is null. Called
// on the host's core, inside the responder's task, with the label without ".local".
struct name_watch {
  using function = void (*)(void* target, const char* label) noexcept;
  function named = nullptr;
  void* target = nullptr;
};

namespace detail {
// `Inner` (an mDNS observer) with each state change's hostname given to `*watch` first, so
// the certificate names a new label before the ready line or the log shows it.
template <class Inner>
struct watched_names {
  Inner inner;
  const name_watch* watch; // the mDNS part's own, which its watch_names sets
  void state_changed(vtr::mdns::state now, const char* hostname) noexcept {
    if (watch->named != nullptr)
      watch->named(watch->target, hostname);
    inner.state_changed(now, hostname);
  }
  void addresses_changed(const vtr::mdns::address_change& change, const char* hostname) noexcept
    requires requires(Inner& each, const vtr::mdns::address_change& seen) {
      each.addresses_changed(seen, hostname);
    }
  {
    inner.addresses_changed(change, hostname);
  }
  void probe_sent(unsigned round, unsigned rounds, const char* hostname) noexcept
    requires requires(Inner& each) { each.probe_sent(round, rounds, hostname); }
  {
    inner.probe_sent(round, rounds, hostname);
  }
  void waiting(const vtr::mdns::wait& started) noexcept
    requires requires(Inner& each) { each.waiting(started); }
  {
    inner.waiting(started);
  }
  void waited() noexcept
    requires requires(Inner& each) { each.waited(); }
  {
    inner.waited();
  }
};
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
// change of the responder's addresses is reported too, as its cause. The claim of a name is
// an operation (decision 0244): from probing, through each probe and announcing, to serving
// (done), to waiting for an address (failed) or to probing again (cancelled).
template <class Inner, class Reports>
struct reported_states {
  Inner inner;
  const Reports* reports; // the host part's own, which it sets by report_to
  const char* wanted;     // the option's name
  // The open claim's parts (operation_parts: the observer is copied into the responder, and
  // a claim's token is not); id 0 while none is open. Changed by state_changed.
  operation_parts claim{};
  void state_changed(vtr::mdns::state now, const char* hostname) noexcept {
    inner.state_changed(now, hostname);
    const std::string_view name(hostname);
    const bool renamed = name != std::string_view(wanted);
    switch (now) {
    case vtr::mdns::state::probing:
      if (claim.id != 0)
        reports->mdns_claim_cancelled(claim);
      claim = reports->mdns_claim_started(name);
      if (renamed) // the cause, before the probes of the new name
        reports->mdns_state(describe(now), name, renamed);
      break;
    case vtr::mdns::state::announcing:
      reports->mdns_claim_step(claim, describe(now));
      break;
    case vtr::mdns::state::serving:
      reports->mdns_claimed(claim, name, renamed);
      break;
    case vtr::mdns::state::waiting_address:
      if (claim.id != 0)
        reports->mdns_claim_failed(claim, std::string_view("no address"));
      reports->mdns_state(describe(now), name, renamed);
      break;
    }
  }
  void probe_sent(unsigned round, unsigned rounds, const char* /*hostname*/) noexcept {
    reports->mdns_probed(claim, round, rounds);
  }
  // The probe interval's timer after a probe, a wait of the open claim until the next step
  // (decision 0244 amendment A4). Its end writes no record: the step that ends it writes the
  // next probe, announcing or another wait in the same turn, which takes the wait away, so
  // /log's ring holds one line per wait.
  void waiting(const vtr::mdns::wait& started) noexcept {
    if (claim.id != 0)
      reports->mdns_claim_waiting(claim, started.until);
  }
  void waited() noexcept {}
  // The whole set of addresses after a change, and what changed, before the state it
  // causes: the event log's cause line.
  void addresses_changed(const vtr::mdns::address_change& change, const char* hostname) noexcept {
    reports->mdns_addresses(change, std::string_view(hostname));
  }
};
} // namespace detail

} // namespace vtr::web_host
