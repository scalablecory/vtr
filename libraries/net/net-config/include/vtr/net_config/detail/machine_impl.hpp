// net::machine's member functions (machine.hpp).
#pragma once

#include <algorithm>
#include <cstdint>
#include <exception>
#include <optional>
#include <span>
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
// After this a lookup asks again that no name server could answer, and after twice as long each
// time. A failure is remembered as long at least (RFC 9520 3.2).
inline constexpr time::duration machine_name_pause = time::seconds(1);
// How long a DHCP server has to say that an address still holds, before the machine takes it that
// it is in another network. With IPv6 alone a router has it, which may answer the second question,
// 5 s on, after 3.5 s more: MIN_DELAY_BETWEEN_RAS and MAX_RA_DELAY_TIME (RFC 4861 6.2.6).
inline constexpr time::duration machine_confirm_within = time::seconds(10);
// How long the last bytes of connections that the program has closed have at the end.
inline constexpr time::duration machine_drain_within = time::seconds(1);
// How long the machine waits before it asks again when it had no memory for asking.
inline constexpr time::duration machine_retry_pause = time::seconds(1);

inline const machine_config& valid_or_thrown(const machine_config& config) {
  if (const auto refused = config.refused())
    raise<invalid_argument>(*refused);
  return config;
}
} // namespace detail

template <machine_card Card>
template <class Board>
stack_config machine<Card>::settings(Board& on, Card& card) {
  if constexpr (requires { on.start(card); })
    on.start(card);
  auto&& chance = on.entropy();
  stack_config made{
      .secret = random::make_key(chance), .mac = card.mac(), .tcp = {.nodelay = true}};
  if constexpr (sharing_card<Card>) {
    made.flow_share = static_cast<std::uint8_t>(card.core());
    made.flow_shares = static_cast<std::uint8_t>(card.all().cores());
  }
  return made;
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
      stack_(settings_, config.all_limits(),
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
  if constexpr (io::bounded_packet_device<Card>) {
    // What send() drops itself needs no place.
    static constexpr card_calls calls{
        .has_room = [](void* self, std::size_t frames, const io::ipv6_address* to) noexcept {
          machine& its = *static_cast<machine*>(self);
          return !its.cable_ || its.has_new_mac() ||
                 (to != nullptr && *to == its.self_.neighbor()) || its.card_.has_room(frames);
        }};
    stack_.attach(&machine::send, this, card_.capabilities(), &calls);
  } else {
    stack_.attach(&machine::send, this, card_.capabilities());
  }
  if constexpr (sharing_card<Card>)
    if (has_card())
      tell_others();
}

// --- events ---------------------------------------------------------------------------------
template <machine_card Card>
bool machine<Card>::poll() noexcept {
  bool progress = poll_(board_);
  if constexpr (requires { card_.poll(); })
    progress |= card_.poll();
  if constexpr (sharing_card<Card>) {
    progress |= meet_others();
    progress |= self_.deliver([this](std::span<const std::byte> frame) noexcept {
      return card_.leads_own(stack_, frame, loop_->now());
    });
  } else {
    progress |= self_.deliver();
  }
  progress |= stack_.poll();
  return progress || !self_.empty();
}
template <machine_card Card>
void machine<Card>::wait(time::instant deadline) noexcept {
  deadline = std::min(deadline, stack_.next_deadline());
  if constexpr (requires { card_.next_deadline(); })
    deadline = std::min(deadline, card_.next_deadline());
  if constexpr (sharing_card<Card>)
    if (!card_.may_sleep())
      return;
  wait_(board_, deadline);
  if constexpr (sharing_card<Card>)
    card_.awake();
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
  // From an address that is no longer the card's: a switch may drop it, or shut the port.
  if (on.has_new_mac())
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
  // Nobody has looked at the cable since the machine was made, or left.
  (void)card_.link_changed();
  seen_cable_ = cable_ = card_.link_up() && card_.ready();
  cable_moved_ = asking_since_;
  ended_all_ = false;
  confirm_until_.reset();
  begin_with_names();
  const bool again = std::exchange(has_run_, true);
  try {
    if (has_card()) {
      if constexpr (sharing_card<Card>)
        begin(receiving_,
              sorting_receive_loop(
                  stack_, card_, frames_,
                  [this](std::span<const std::byte> frame, bool checksum_ok) noexcept {
                    return !self_.forged(frame) &&
                           card_.leads(stack_, frame, checksum_ok, loop_->now());
                  },
                  stop_receiving_->token()),
              "net::machine receives");
      else
        begin(receiving_, receive_loop(stack_, guarded_, frames_, stop_receiving_->token()),
              "net::machine receives");
      begin(asking_, keep(four_, stop_asking_->token()), "net::machine asks for an address");
      begin(asking6_, keep(six_, stop_asking_->token()), "net::machine asks for an IPv6 address");
    }
    begin(watching_, watch(), "net::machine watches the cable");
  } catch (...) { // out of memory: ends those that have begun, and tells
    stop_asking_->request_cancel();
    stop_receiving_->request_cancel();
    exec::event_loop(*loop_, [&] { return has_left(); }, *this);
    phase_ = phase::idle;
    throw;
  }
  if constexpr (sharing_card<Card>)
    if (!has_card())
      return hear_of_network();
  if (again) { // nobody has looked at the cable since the last time
    stack_.look_at_link(false, link_);
    forget_network();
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
    if constexpr (sharing_card<Card>)
      if (!has_card()) { // core 0 looks at the cable, and tells what it sees
        stack_.look_at_link(has_cable(), link_);
        (void)co_await loop_->sleep_for(io::link_look_period, nudge_->token());
        continue;
      }
    if (const std::optional<bool> moved = card_.link_changed())
      cable_moved(*moved);
    if (cable_ && !card_.ready()) // a card that is gone has no cable
      cable_moved(false);
    if constexpr (changing_card<Card>)
      if (cable_ && has_new_mac())
        take_new_mac();
    if (given_up_on_cable() && !ended_all_) {
      ended_all_ = true;
      forget_network();
    }
    stack_.look_at_link(cable_, link_);
    look_at_confirmation();
    if constexpr (sharing_card<Card>)
      tell_others();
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
  const time::instant now = loop_->now();
  // Before the first cable nothing that the machine has said was heard.
  const bool for_a_moment =
      seen_cable_ && !ended_all_ && now - cable_moved_ < config_.cable_patience;
  if (in && !for_a_moment)
    forget_network(); // while nothing goes out yet
  cable_ = in;
  cable_moved_ = now;
  confirm_until_.reset();
  if (!in) {
    ended_all_ = false;
    return;
  }
  seen_cable_ = true;
  asking_since_ = now;
  if (!for_a_moment)
    return;
  had_four_ = !four_.now().address.is_any();
  had_six_ = !six_.now().address.is_any();
  leases_before_ = four_.leases();
  told_before_ = stack_.ipv6_stats()->router_advertisements;
  confirm_until_ = now + detail::machine_confirm_within;
  if (had_four_)
    four_.cable_back();
  else
    four_.cable_in();
  six_.cable_back();
  stack_.ask_routers_again(detail::machine_confirm_within, link_);
}

// The machine is in another network, or may be: what it had from the last one goes, with not a
// frame more from its addresses, and it asks as at the start.
template <machine_card Card>
void machine<Card>::forget_network() noexcept {
  const bool in = std::exchange(cable_, false);
  confirm_until_.reset();
  stack_.end_connections();
  stack_.configure({});
  if (const address_state6 six = six_.now(); six.from_server)
    stack_.remove_ipv6_address(six.address);
  stack_.ask_routers_again({}, link_);
  four_.cable_in();
  six_.cable_in();
  asking_since_ = loop_->now();
  begin_with_names();
  ++network_;
  cable_ = in;
}

// The adapter was replaced, perhaps between two looks at the cable. To the DHCP server the machine
// is another client now (RFC 2131 2), to a DHCPv6 server and in its own IPv6 addresses the same: a
// DUID, made of the first adapter's address, stays when the network hardware changes (RFC 8415 11).
// A name is asked for again, as after any cable that is put in, which tells the others of the new
// address (RFC 6762 8.4).
template <machine_card Card>
void machine<Card>::take_new_mac() noexcept {
  const io::mac_address mac = card_.mac();
  six_.new_mac(mac);
  forget_network(); // with not a frame from the old address
  four_.new_mac(mac);
  stack_.set_mac(mac);
  self_.new_mac();
  cable_moved_ = asking_since_;
}

// After a short time without the cable: a server that says no, or none that answers, tells that
// the machine is in another network.
template <machine_card Card>
void machine<Card>::look_at_confirmation() noexcept {
  if (!confirm_until_ || !cable_)
    return;
  if (!had_four_) {
    look_at_routers();
    return;
  }
  const bool lost = four_.now().address.is_any();
  if (!lost && four_.leases() != leases_before_)
    confirm_until_.reset();
  else if (lost || loop_->now() >= *confirm_until_)
    forget_network();
}
// The same with an IPv6 address alone: the network stays if a router tells of a prefix, or if the
// address is a server's and a router speaks at all. A router that tells of no prefix says nothing
// about the others. The stack has shortened the time of all that they told before.
template <machine_card Card>
void machine<Card>::look_at_routers() noexcept {
  bool told = false, from_router = false;
  for (const v6::address_slot& each : stack_.ipv6_addresses())
    if (each.state != v6::address_state::unused && each.autoconfigured) {
      from_router = true;
      told |= each.valid_until > link_.known_until;
    }
  if (told) { // what is not told again meanwhile ends with its time
    confirm_until_.reset();
    return;
  }
  if (loop_->now() < *confirm_until_)
    return;
  confirm_until_.reset();
  const bool spoke = stack_.ipv6_stats()->router_advertisements != told_before_;
  if (had_six_ && (from_router || !spoke || !six_.now().from_server))
    forget_network();
}

// --- addresses ------------------------------------------------------------------------------
template <machine_card Card>
std::optional<connect_error> machine<Card>::trouble() const noexcept {
  if (phase_ != phase::working)
    return connect_error::not_running;
  if (!cable_)
    return connect_error::no_cable;
  if (!own_address())
    return connect_error::no_address;
  // With an IPv6 address alone, for who has just waited in vain for an IPv4 one.
  if (missed_four_at_ && loop_->now() - *missed_four_at_ < time::seconds(1) &&
      four_.now().address.is_any() && !(tried_at_ && *tried_at_ >= *missed_four_at_))
    return connect_error::no_address;
  if (!has_name_server())
    return connect_error::no_name_server;
  return std::nullopt;
}

template <machine_card Card>
bool machine<Card>::has_name_server() const noexcept {
  const auto any = [](const auto& state) {
    return std::ranges::any_of(state.name_servers,
                               [&](const auto& server) { return detail::can_ask(state, server); });
  };
  return any(four_.now()) || any(six_.now());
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
// Silence, also about what was offered, tells nothing for as long as the machine's patience lasts,
// since messages may have been lost, and all afterwards. An address of the other family makes
// that no shorter: who asks here has no use for it, and who has one does not ask.
template <machine_card Card>
bool machine<Card>::may_come(needed what) const noexcept {
  const bool at_first = loop_->now() - asking_since_ < config_.patience;
  const auto comes = [&](address_trouble now) {
    const bool silent = now == address_trouble::silence || now == address_trouble::unconfirmed;
    return now == address_trouble::pending || (at_first && silent);
  };
  const bool four = comes(four_.now().trouble);
  const bool six = comes(six_.now().trouble);
  return what == needed::ipv4 ? four : what == needed::ipv6 ? six : four || six;
}

// Whether it is clear that the machine won't have it for now. One without any address waits for one
// as long as its patience lasts, and not at all when nobody asks for one any more.
template <machine_card Card>
bool machine<Card>::in_vain(needed what, const io::ipv6_address& to,
                            time::instant patient_until) const noexcept {
  const needed asked_for = what != needed::way_to ? what
                           : to.is_v4_mapped()    ? needed::ipv4
                                                  : needed::ipv6;
  // To itself it needs no cable, only its own address there, which is checked for a second.
  const bool to_itself = what == needed::way_to && is_own(to);
  return phase_ != phase::working || (given_up_on_cable() && !to_itself) ||
         loop_->now() >= patient_until || (own_address() && !may_come(asked_for));
}

// Until the machine has it, or waits in vain; false when `stop` came first.
template <machine_card Card>
task<bool> machine<Card>::until(needed what, io::cancel_token stop, io::ipv6_address to) {
  const time::instant patient_until = loop_->now() + config_.patience;
  for (bool waited = false; !stop.requested(); waited = true) {
    if (phase_ == phase::working && has(what, to))
      co_return true;
    // Never at once: who tries again as soon as it fails would let nothing else run.
    if (in_vain(what, to, patient_until) && waited)
      co_return true;
    (void)co_await loop_->sleep_for(detail::machine_look_period, stop);
  }
  co_return false;
}

template <machine_card Card>
task<void> machine<Card>::wait_for_way(std::span<const io::ipv6_endpoint> to_any,
                                       io::cancel_token stop) {
  const auto has_way = [this](const io::ipv6_endpoint& to) {
    return has(needed::way_to, to.address());
  };
  const time::instant patient_until = loop_->now() + config_.patience;
  const auto hopeless = [&](const io::ipv6_endpoint& to) {
    return in_vain(needed::way_to, to.address(), patient_until);
  };
  while (!stop.requested() && !std::ranges::any_of(to_any, has_way) &&
         !std::ranges::all_of(to_any, hopeless))
    (void)co_await loop_->sleep_for(detail::machine_look_period, stop);
}

// Nothing is known of the name servers of this network yet.
template <machine_card Card>
void machine<Card>::begin_with_names() noexcept {
  names_heard_ = last_name_turn_ = false;
  next_name_question_ = {};
  name_pause_ = detail::machine_name_pause;
}

template <machine_card Card>
auto machine<Card>::next_to_ask() noexcept -> const name_turn* {
  const name_turn* least = nullptr;
  for (const name_turn& each : name_turns_)
    if (least == nullptr || each.turns < least->turns)
      least = &each;
  return least;
}

// Waits until the lookup of `mine`, which no name server could answer just now, asks again: when
// its turn has come, or at once when another lookup has shown that the line is up. A failure is
// remembered until `held_until` (RFC 9520 3.2), and nobody is asked before. The turn after which
// the next would come later than the machine's patience is everybody's who waits, and a failure
// after it is believed.
template <machine_card Card>
auto machine<Card>::ask_names_again(name_turn& mine, time::instant held_until,
                                    io::cancel_token stop) -> task<name_retry> {
  const std::uint32_t here = network_;
  const time::instant rested = loop_->now() + detail::machine_name_pause;
  const bool has_a_turn = !last_name_turn_;
  name_turns_.push_back(mine);
  next_name_question_ = std::max({next_name_question_, held_until, rested});
  for (; !stop.requested(); (void)co_await loop_->sleep_for(detail::machine_look_period, stop)) {
    const time::instant now = loop_->now();
    // The network is another one also when nobody waits for the cable any more.
    const bool elsewhere = network_ != here || phase_ != phase::working;
    if (next_name_question_ - asking_since_ > config_.patience) // nobody has a later turn
      last_name_turn_ = true;
    bool asks = elsewhere || (names_heard_ ? now >= rested : last_name_turn_ && has_a_turn);
    if (!asks && !names_heard_) {
      if (last_name_turn_)
        break;
      if (now >= next_name_question_ && next_to_ask() == &mine) {
        asks = true;
        ++mine.turns;
        name_pause_ = name_pause_ * 2;
        next_name_question_ = now + name_pause_;
      }
    }
    if (asks) {
      intrusive_list<name_turn>::erase(mine);
      co_return name_retry::now;
    }
  }
  intrusive_list<name_turn>::erase(mine);
  co_return stop.requested() ? name_retry::stopped : name_retry::believed;
}

// --- connections and sockets --------------------------------------------------------------------
template <machine_card Card>
task<io::outcome<machine_stream>> machine<Card>::connect(io::ipv6_endpoint to,
                                                         io::cancel_token stop) {
  const bool waited = co_await until(needed::way_to, stop, to.address());
  if (!waited)
    co_return std::unexpected(io::error::canceled);
  if (phase_ != phase::working || !has(needed::way_to, to.address()))
    raise<connection_failure>(errc::network_unreachable);
  if (is_own(to.address()))
    to = {self_.neighbor(), to.port()};
  else
    tried_at_ = loop_->now();
  if constexpr (requires { card_.brings_answers(stack_, to); })
    card_.brings_answers(stack_, to);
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
template <machine_card Card>
std::string_view machine<Card>::hold_datagrams(socket_type& on, std::size_t bytes,
                                               std::span<char>) noexcept {
  if (on.socket_.hold_datagrams(bytes / frames_.buffer_size()))
    return {};
  return "there is no memory to hold more than eight UDP datagrams while this program is busy; the "
         "rest is lost then";
}

} // namespace vtr::net
