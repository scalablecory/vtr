// For your program to take: a responder with all that it needs, a name to show, and words for
// why nobody finds it.
#pragma once

#include <array>
#include <cstddef>
#include <cstring>
#include <span>
#include <utility>
#include <vtr/core/failure.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/mdns/responder.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/sync/sync.hpp>

// guide: tag
// A name for this machine's IPv4 address, and up to four services under it. A name may have
// letters, digits and hyphens. All texts must live as long as this does.
class name_tag {
  struct watcher {
    name_tag* tag;
    void state_changed(vtr::mdns::state, const char*) noexcept { tag->changed_.set(); }
  };

public:
  using responder = vtr::mdns::responder<vtr::net::legacy::udp_socket, vtr::exec::executor, watcher,
                                         vtr::alloc::default_pool, 4>;

  // Throws state_conflict when `machine` has a responder already, invalid_argument for a text
  // that is not allowed or, with message_too_long, when those of one service do not fit in one
  // packet, and out_of_space when the stack has no room for a socket or a group.
  name_tag(vtr::net::stack& machine, vtr::exec::executor& loop, vtr::random::key secret,
           const char* hostname, std::span<const vtr::mdns::service> offers)
      : machine_(&machine), changed_(loop), socket_(machine.udp_bind(vtr::mdns::port)),
        responder_(socket_, loop, buffers_, &vtr::net::interface_address, &machine,
                   {.seed = secret, .hostname = hostname, .on_link = &vtr::net::interface_on_link},
                   watcher{this}) {
    if (!vtr::mdns::valid_hostname(hostname) || !responder_.set_services(offers)) {
      const bool too_long = responder_.message_size(offers) > responder_.message_room();
      vtr::raise<vtr::invalid_argument>(too_long ? vtr::errc::message_too_long
                                                 : vtr::errc::invalid_argument);
    }
    if (!machine.join_group(vtr::mdns::group))
      vtr::raise<vtr::out_of_space>(vtr::errc::no_space);
  }
  name_tag(const name_tag&) = delete;
  name_tag& operator=(const name_tag&) = delete;
  ~name_tag() { machine_->leave_group(vtr::mdns::group); }

  // Has the name until `stop`, and gives it back, for which it needs the address still. It may
  // run again after it has ended.
  vtr::task<void> run(vtr::io::cancel_token stop) {
    struct running {
      name_tag* tag;
      ~running() {
        tag->running_ = false;
        tag->changed_.set();
      }
    } mark{this};
    running_ = true;
    co_await responder_.run(stop);
  }

  // "coffee", or "coffee-2" if another machine had that. Null while we have none.
  [[nodiscard]] const char* name() const noexcept {
    using vtr::mdns::state;
    const state now = responder_.current();
    return running_ && (now == state::announcing || now == state::serving) ? responder_.hostname()
                                                                           : nullptr;
  }
  // Until the name may have changed, or `stop`. For one caller at a time.
  vtr::task<void> wait_for_change(vtr::io::cancel_token stop) {
    (void)co_await changed_.wait(stop);
    changed_.reset();
  }

  // Call these when the address has changed, and when the cable is in again.
  void address_changed() noexcept { responder_.address_changed(); }
  void link_changed(bool up) noexcept { responder_.link_changed(up); }

  [[nodiscard]] bool running() const noexcept { return running_; }
  [[nodiscard]] const responder& state() const noexcept { return responder_; }

private:
  vtr::net::stack* machine_;
  vtr::sync::event changed_;
  vtr::paged_buffer_pool<> buffers_{2048};
  bool running_ = false;
  vtr::net::legacy::udp_socket socket_;
  responder responder_; // last: it uses the others
};
// guide: end

// guide: why
// Why nobody finds this machine, from what its responder does now and has counted since
// `before`.
inline const char* why_not_found(const vtr::mdns::responder_stats& before, const name_tag& tag) {
  using stats = vtr::mdns::responder_stats;
  using vtr::mdns::state;
  const auto more = [&](auto counter) { return tag.state().stats().*counter != before.*counter; };

  if (!tag.running())
    return more(&stats::no_buffer) ? "it has ended: no buffer was free" : "it does not run";
  if (tag.state().current() == state::waiting_address)
    return "this machine has no address";
  if (more(&stats::send_failures))
    return "this machine cannot send: no buffer is free, or its network refuses";
  if (more(&stats::receive_errors))
    return "this machine's network stack fails to receive";
  if (more(&stats::conflicts))
    return "another machine has our name, or our service's";
  if (tag.state().current() != state::serving)
    return "the name is new: it is being checked and announced";
  if (more(&stats::answered_multicast) || more(&stats::answered_unicast) ||
      more(&stats::legacy_unicast) || more(&stats::suppressed) || more(&stats::rate_limited))
    return "somebody asked for us, and we sent an answer"; // or just had, for another
  if (more(&stats::queries))
    return "somebody asks, but not for what we have";
  return "we hear no question";
}
// guide: end
