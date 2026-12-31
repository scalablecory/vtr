// What net::machine does on a card that all cores of a machine have (core_card.hpp): core 0 has the
// card, asks for the addresses and looks at the cable, as a machine with one core does, and tells
// the others; each of them puts what it hears into its own stack.
#pragma once

#include <algorithm>
#include <cstddef>
#include <optional>
#include <span>
#include <utility>
#include <vtr/ip/ipv4.hpp>
#include <vtr/net_config/detail/core_card.hpp>
#include <vtr/net_config/detail/crew.hpp>
#include <vtr/net_config/detail/machine_impl.hpp>
#include <vtr/net_config/machine.hpp>
#include <vtr/time/time.hpp>

namespace vtr::net {

namespace detail {
[[nodiscard]] inline bool same_interface(const ip::interface_config& one,
                                         const ip::interface_config& other) noexcept {
  return one.address == other.address && one.prefix_length == other.prefix_length &&
         one.gateway == other.gateway;
}
[[nodiscard]] inline bool same_route(const ip::route& one, const ip::route& other) noexcept {
  return one.destination == other.destination && one.prefix_length == other.prefix_length &&
         one.router == other.router;
}
[[nodiscard]] inline bool same_news(const network_news& one, const network_news& other) noexcept {
  const auto routes = [](const network_news& of) {
    return std::span(of.routes).first(of.route_count);
  };
  return one.network == other.network && one.cable == other.cable &&
         one.cable_moved == other.cable_moved && one.asking_since == other.asking_since &&
         one.mac == other.mac && same_interface(one.interface, other.interface) &&
         one.mtu == other.mtu && std::ranges::equal(routes(one), routes(other), same_route) &&
         one.four == other.four && one.six == other.six &&
         one.six_preferred_until == other.six_preferred_until &&
         one.six_valid_until == other.six_valid_until;
}
} // namespace detail

// Before anything else of a turn, so that a frame meets the network that it came from.
template <machine_card Card>
bool machine<Card>::meet_others() noexcept {
  bool progress = card_.has_news();
  if (has_card()) {
    // A new address is told at once: who asked for it asks from it next.
    if (stack_.interface().address != card_.told().interface.address)
      tell_others();
    progress |= card_.send_out(frames_, cable_ && !has_new_mac(), loop_->now(),
                               [this]() noexcept { stack_.retry_output(); });
  } else if (progress || (stack_.address_lost() && card_.told().interface.configured())) {
    hear_of_network(); // an address that this stack alone gave up is still the machine's
  }
  if constexpr (detail::spreading_card<typename Card::whole_type>)
    if (!has_card())
      progress |= card_.take_lane(
          stack_, frames_, loop_->now(),
          [this](std::span<const std::byte> frame) noexcept { return self_.forged(frame); },
          [&to = stack_]() noexcept { to.retry_output(); });
  return card_.take(stack_, frames_, loop_->now()) || progress;
}

template <machine_card Card>
void machine<Card>::tell_others() noexcept {
  detail::network_news now{.network = network_,
                           .cable = cable_,
                           .cable_moved = cable_moved_,
                           .asking_since = asking_since_,
                           .mac = stack_.mac(),
                           .interface = stack_.interface(),
                           .mtu = stack_.interface_mtu(),
                           .four = four_.now(),
                           .six = six_.now()};
  const std::span<const ip::route> routes = stack_.static_routes();
  now.route_count = std::min(routes.size(), now.routes.size());
  std::copy_n(routes.begin(), now.route_count, now.routes.begin());
  if (now.six.from_server)
    if (const auto* const slot = stack_.find_ipv6_address(now.six.address)) {
      now.six_preferred_until = slot->preferred_until;
      now.six_valid_until = slot->valid_until;
    }
  if (detail::same_news(now, card_.told()))
    return;
  card_.enters(now);
  card_.all().tell(now);
}

template <machine_card Card>
void machine<Card>::hear_of_network() noexcept {
  if (phase_ == phase::idle) // it hears of it when it starts
    return;
  const detail::network_news now = card_.all().told();
  const address_state6 six_before = six_.last_told();
  const bool other_six =
      six_before.from_server && !(now.six.from_server && now.six.address == six_before.address);
  if (now.network != network_) { // as forget_network()
    cable_ = false;              // with not a frame more from the addresses there
    stack_.end_connections();
    stack_.configure({});
    if (six_before.from_server)
      (void)stack_.remove_ipv6_address(six_before.address);
    stack_.ask_routers_again({}, link_);
    begin_with_names();
    network_ = now.network;
  } else {
    if (other_six)
      (void)stack_.remove_ipv6_address(six_before.address);
    if (now.cable && link_.out) // watch() has seen it out, which holds the stack's checks
      stack_.ask_routers_again(detail::machine_confirm_within, link_);
  }
  card_.enters(now);
  if constexpr (changing_card<Card>)
    if (now.mac != stack_.mac()) {
      stack_.set_mac(now.mac);
      self_.new_mac();
    }
  // What is said of an address goes out only with the cable in.
  cable_ = now.cable;
  cable_moved_ = now.cable_moved;
  asking_since_ = now.asking_since;
  if (!detail::same_interface(now.interface, stack_.interface()) ||
      (stack_.address_lost() && now.interface.configured()))
    stack_.configure(now.interface);
  if (now.mtu != stack_.interface_mtu())
    stack_.set_interface_mtu(now.mtu);
  (void)stack_.set_routes(std::span(now.routes).first(now.route_count));
  if (now.six.from_server)
    (void)stack_.set_ipv6_address(now.six.address, 128, now.six_preferred_until,
                                  now.six_valid_until);
  four_.told(now.four);
  six_.told(now.six);
}

} // namespace vtr::net
