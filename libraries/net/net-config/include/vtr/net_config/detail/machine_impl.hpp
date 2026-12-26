// net::machine's member functions (machine.hpp).
#pragma once

#include <algorithm>
#include <cstdint>
#include <exception>
#include <optional>
#include <string_view>
#include <utility>
#include <vtr/core/failure.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/net/device.hpp>
#include <vtr/net_config/machine.hpp>
#include <vtr/tcp/tcp.hpp>

namespace vtr::net {

namespace detail {
// How often a machine looks whether what it waits for has come. Nothing looks while nobody waits.
inline constexpr time::duration machine_look_period = time::milliseconds(20);
// How long a DHCP server's address may take when the first question for it was lost: a wait
// before asking, the question's repeat, and the look whether somebody has the address.
inline constexpr time::duration machine_first_answer_within = time::seconds(15);
// How long a DHCP server has to say that an address still holds, before the machine takes it that
// it is in another network.
inline constexpr time::duration machine_confirm_within = time::seconds(10);
// How long the last bytes of connections that the program has closed have at the end.
inline constexpr time::duration machine_drain_within = time::seconds(1);
// How long the machine waits before it asks again when it had no memory for asking.
inline constexpr time::duration machine_retry_pause = time::seconds(1);

inline const machine_config& valid_or_thrown(const machine_config& config) {
  if (!config.valid())
    raise<invalid_argument>(errc::invalid_argument);
  return config;
}
} // namespace detail

template <machine_card Card>
template <class Board>
stack_config machine<Card>::settings(Board& on, Card& card) {
  if constexpr (requires { on.start(card); })
    on.start(card);
  auto&& chance = on.entropy();
  return {.secret = random::make_key(chance), .mac = card.mac(), .tcp = {.nodelay = true}};
}

template <machine_card Card>
template <board Board>
  requires std::same_as<Card, typename Board::card_type>
machine<Card>::machine(Board& on, const machine_config& config)
    : config_(detail::valid_or_thrown(config)), loop_(&on.loop()), chance_(on.entropy()),
      board_(__builtin_addressof(on)),
      poll_([](void* self) noexcept { return static_cast<Board*>(self)->poll(); }),
      wait_(
          [](void* self, time::instant until) noexcept { static_cast<Board*>(self)->wait(until); }),
      card_(on.make_card(frames_)), settings_(settings(on, card_)),
      stack_(settings_, config.limits,
             ipv6_config{.stable_secret = config.address_secret ? *config.address_secret
                                                                : random::make_key(chance_),
                         .reassembly = frames_},
             time::clock_ref(*loop_), frames_, buffers_.pools()),
      four_(stack_, *loop_, {.seed = random::make_key(chance_), .hostname = config.hostname}),
      six_(stack_, *loop_, {.seed = random::make_key(chance_), .release_limit = time::seconds(2)}) {
  if constexpr (requires(std::string_view line) { on.tell(line); })
    tell_ = [](void* self, std::string_view line) noexcept {
      static_cast<Board*>(self)->tell(line);
    };
  config_.hostname = nullptr; // the caller's text; four_ has a copy
  cable_ = card_.link_up();
  cable_moved_ = loop_->now();
  stack_.attach(&machine::send, this, card_.capabilities());
}

// --- events ---------------------------------------------------------------------------------
template <machine_card Card>
bool machine<Card>::poll() noexcept {
  bool progress = poll_(board_);
  if constexpr (requires { card_.poll(); })
    progress |= card_.poll();
  progress |= self_.deliver();
  progress |= stack_.poll();
  return progress || !self_.empty();
}
template <machine_card Card>
void machine<Card>::wait(time::instant deadline) noexcept {
  deadline = std::min(deadline, stack_.next_deadline());
  if constexpr (requires { card_.next_deadline(); })
    deadline = std::min(deadline, card_.next_deadline());
  wait_(board_, deadline);
}

// The stack's way out (stack::transmit_fn). A frame for a cable that is out is lost here: left to
// the card, it could go out later, into another network.
template <machine_card Card>
io::result<void> machine<Card>::send(void* self, lease frame, std::uint32_t segment_size) noexcept {
  machine& on = *static_cast<machine*>(self);
  if (on.self_.takes(frame.bytes())) {
    on.self_.put(std::move(frame));
    return {};
  }
  if (!on.cable_)
    return {};
  return detail::transmit_to<Card, nullptr>(&on.card_, std::move(frame), segment_size);
}

// --- what runs beside the program ---------------------------------------------------------------
template <machine_card Card>
void machine<Card>::begin(counted& hook, task<void> work, const char* name) {
  hook.of = this;
  hook.on_done = [](detached_hook* done) noexcept {
    --static_cast<counted*>(done)->of->under_way_;
  };
  ++under_way_;
  if (!start_detached(std::move(work), &hook, name)) {
    --under_way_;
    raise<out_of_space>(errc::no_space);
  }
}

template <machine_card Card>
void machine<Card>::start() {
  VTR_ASSERT(phase_ == phase::idle);
  stop_receiving_.emplace();
  stop_asking_.emplace();
  nudge_.emplace();
  phase_ = phase::working;
  asking_since_ = loop_->now();
  try {
    begin(receiving_, receive_loop(stack_, guarded_, frames_, stop_receiving_->token()),
          "net::machine receives");
    begin(asking_, keep(four_, stop_asking_->token()), "net::machine asks for an address");
    begin(asking6_, keep(six_, stop_asking_->token()), "net::machine asks for an IPv6 address");
    begin(watching_, watch(), "net::machine watches the cable");
  } catch (...) { // out of memory: ends those that have begun, and tells
    stop_asking_->request_cancel();
    stop_receiving_->request_cancel();
    exec::event_loop(*loop_, [&] { return has_left(); }, *this);
    phase_ = phase::idle;
    throw;
  }
}

template <machine_card Card>
void machine<Card>::leave() noexcept {
  if (phase_ != phase::working)
    return;
  phase_ = phase::leaving;
  nudge_->request_cancel(); // watch() does the rest
}

// Has an address until `stop`, whatever goes wrong meanwhile.
template <machine_card Card>
template <class Address>
task<void> machine<Card>::keep(Address& address, io::cancel_token stop) {
  while (!stop.requested()) {
    try {
      co_await address.run(stop);
    } catch (const std::exception&) { // no memory for a message, or the stack gave no socket
    }
    if (!stop.requested())
      (void)co_await loop_->sleep_for(detail::machine_retry_pause, stop);
  }
}

template <machine_card Card>
bool machine<Card>::still_sending() const noexcept {
  bool some = false;
  stack_.for_each_connection([&](const tcp::connection& each, const auto&, const auto&) {
    some |= each.current() != tcp::state::time_wait && each.current() != tcp::state::closed;
  });
  return some;
}

template <machine_card Card>
task<void> machine<Card>::watch() {
  while (phase_ == phase::working) {
    if (const std::optional<bool> moved = card_.link_changed())
      cable_moved(*moved);
    if (cable_ && !card_.ready()) // a card that is gone has no cable
      cable_moved(false);
    if (given_up_on_cable() && !ended_all_) {
      ended_all_ = true;
      stack_.end_connections();
    }
    look_at_confirmation();
    (void)co_await loop_->sleep_for(io::link_look_period, nudge_->token());
  }
  const time::instant drained_by = loop_->now() + detail::machine_drain_within;
  while (cable_ && still_sending() && loop_->now() < drained_by)
    (void)co_await loop_->sleep_for(detail::machine_look_period);
  stack_.end_connections(); // while the address is still the machine's
  stop_asking_->request_cancel();
  while (under_way_ > 2) // both are bounded: address.run() says so
    (void)co_await loop_->sleep_for(detail::machine_look_period);
  stop_receiving_->request_cancel();
  phase_ = phase::idle;
}

template <machine_card Card>
void machine<Card>::cable_moved(bool in) noexcept {
  if (in == cable_)
    return;
  cable_ = in;
  const bool for_a_moment = !ended_all_ && loop_->now() - cable_moved_ < config_.cable_patience;
  cable_moved_ = loop_->now();
  confirm_until_.reset();
  if (!in) {
    ended_all_ = false;
    return;
  }
  asking_since_ = loop_->now();
  if (for_a_moment && !four_.now().address.is_any()) {
    leases_before_ = four_.leases();
    confirm_until_ = loop_->now() + detail::machine_confirm_within;
    four_.cable_back();
    six_.cable_back();
  } else if (for_a_moment) { // IPv6 alone, or nothing yet
    four_.cable_in();
    six_.cable_back();
  } else {
    four_.cable_in();
    six_.cable_in();
  }
}

// After a short time without the cable: a server that says no, or none that answers, tells that
// the machine is in another network.
template <machine_card Card>
void machine<Card>::look_at_confirmation() noexcept {
  if (!confirm_until_ || !cable_)
    return;
  const bool lost = four_.now().address.is_any();
  if (!lost && four_.leases() != leases_before_) {
    confirm_until_.reset();
  } else if (lost || loop_->now() >= *confirm_until_) {
    confirm_until_.reset();
    if (!lost)
      four_.cable_in();
    six_.cable_in();
  }
}

// --- addresses ------------------------------------------------------------------------------
template <machine_card Card>
std::optional<connect_error> machine<Card>::trouble() const noexcept {
  if (!cable_)
    return connect_error::no_cable;
  if (!own_address())
    return connect_error::no_address;
  // With an IPv6 address alone, for who has just waited in vain for an IPv4 one.
  if (missed_four_at_ && loop_->now() - *missed_four_at_ < time::seconds(1) &&
      four_.now().address.is_any())
    return connect_error::no_address;
  if (!has_name_server())
    return connect_error::no_name_server;
  return std::nullopt;
}

template <machine_card Card>
std::optional<io::ipv6_address> machine<Card>::own_address() const noexcept {
  // One that the stack made from a router's prefix stays in its table when the machine has left.
  if (!cable_ || phase_ == phase::idle)
    return std::nullopt;
  if (const io::ipv4_address four = four_.now().address; !four.is_any())
    return io::ipv6_address::mapped(four);
  if (const io::ipv6_address six = six_.now().address; !six.is_any())
    return six;
  return std::nullopt;
}

template <machine_card Card>
bool machine<Card>::is_own(const io::ipv6_address& at) const noexcept {
  if (detail::is_unspecified(at) || detail::is_loopback(at))
    return true;
  if (at.is_v4_mapped())
    return at.v4() == stack_.interface().address;
  // The table is read only: the stack has no const way to it.
  for (const auto& slot : const_cast<protocol_stack<protocols>&>(stack_).ipv6_addresses())
    if (slot.state != v6::address_state::unused && slot.address == at)
      return true;
  return false;
}

template <machine_card Card>
bool machine<Card>::has_address_for(const io::ipv6_address& to) const noexcept {
  if (is_own(to) || to.is_link_local())
    return !self_.neighbor().is_any();
  return to.is_v4_mapped() ? !four_.now().address.is_any() : !six_.now().address.is_any();
}

template <machine_card Card>
bool machine<Card>::has(needed what, const io::ipv6_address& to) const noexcept {
  switch (what) {
  case needed::name_server:
    return has_name_server();
  case needed::ipv4:
    return !four_.now().address.is_any();
  case needed::ipv6:
    return !six_.now().address.is_any();
  case needed::way_to:
    return has_address_for(to) && (!given_up_on_cable() || is_own(to));
  }
  return false;
}

// Whether what is missing may come soon: a question for it is out, or its answer is being tried.
// Silence tells nothing at first, when one message may have been lost, and all afterwards.
template <machine_card Card>
bool machine<Card>::may_come(needed what) const noexcept {
  const bool at_first = loop_->now() - asking_since_ < detail::machine_first_answer_within;
  const auto comes = [&](address_trouble now) {
    return now == address_trouble::pending || (at_first && now == address_trouble::silence);
  };
  const bool four = comes(four_.now().trouble);
  const bool six = comes(six_.now().trouble);
  return what == needed::ipv4 ? four : what == needed::ipv6 ? six : four || six;
}

// Until the machine has it, or it is clear that it won't for now; false when `stop` came first.
// A machine without any address waits for one as long as its patience lasts.
template <machine_card Card>
task<bool> machine<Card>::until(needed what, io::cancel_token stop, io::ipv6_address to) {
  const needed asked_for = what != needed::way_to ? what
                           : to.is_v4_mapped()    ? needed::ipv4
                                                  : needed::ipv6;
  const time::instant patient_until = loop_->now() + config_.patience;
  while (!stop.requested()) {
    if (has(what, to))
      co_return true;
    if (asked_for == needed::ipv4)
      missed_four_at_ = loop_->now();
    if (given_up_on_cable() || loop_->now() >= patient_until ||
        (own_address() && !may_come(asked_for)))
      co_return true;
    (void)co_await loop_->sleep_for(detail::machine_look_period, stop);
  }
  co_return false;
}

// --- connections and sockets --------------------------------------------------------------------
template <machine_card Card>
task<io::outcome<machine_stream>> machine<Card>::connect(io::ipv6_endpoint to,
                                                         io::cancel_token stop) {
  const bool waited = co_await until(needed::way_to, stop, to.address());
  if (!waited)
    co_return std::unexpected(io::error::canceled);
  if (!has(needed::way_to, to.address()))
    raise<connection_failure>(errc::network_unreachable);
  if (is_own(to.address()))
    to = {self_.neighbor(), to.port()};
  auto made = co_await stack_.tcp6_connect(to, stop);
  if (!made)
    co_return std::unexpected(made.error());
  co_return machine_stream(std::move(*made));
}

template <machine_card Card>
void machine<Card>::check_place(const io::ipv6_address& at) const {
  if (detail::is_loopback(at))
    raise<invalid_argument>(errc::unsupported);
  if (!is_own(at))
    raise<invalid_argument>(errc::address_unavailable);
}
template <machine_card Card>
machine_listener machine<Card>::listen(const io::ipv6_endpoint& at) {
  check_place(at.address());
  if (at.port() != 0)
    return machine_listener(stack_.tcp6_listen(at.port()));
  // The stack gives no free port to a listener: a random one of those that are nobody's (RFC
  // 6335 6), or the next that is free.
  auto port = static_cast<std::uint16_t>(0xc000 | (random::make_key(chance_).k0 & 0x3fff));
  for (std::size_t tries = 0; tries < stack_.limits().listeners; ++tries) {
    try {
      return machine_listener(stack_.tcp6_listen(port));
    } catch (const state_conflict&) { // taken: address_in_use
      port = static_cast<std::uint16_t>(0xc000 | (port + 1));
    }
  }
  return machine_listener(stack_.tcp6_listen(port)); // more than there are listeners
}
template <machine_card Card>
typename machine<Card>::socket_type machine<Card>::bind(const io::ipv6_endpoint& at) {
  check_place(at.address());
  return socket_type(*this, at);
}

} // namespace vtr::net
