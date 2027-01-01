// net::machine: the network of a computer without an operating system, as one object (decision
// 0261). It has the card, the TCP/IP stack, an address from the network, the watch on the cable
// and the names, and is a net::network, so a program for it is the program for Linux:
//
//   net::machine net(board, {.hostname = "fridge-3"});
//   net::run(net, [](auto& on) { return report(on); });
//
// `board` is what the computer has below its card (net::board): on it depend the card's type and
// the machine's.
//
// The program needs to know nothing of addresses. net::run starts asking for them, IPv4 from a
// DHCP server and IPv6 from the routers or their server, and gives them back at the end. A
// connect or a lookup before the first address waits for it, for `patience` at most. When it
// cannot be, net::connect says why: no_cable, no_address, no_name_server. After the end of
// net::run it says not_running, to a task that nobody waited for.
//
// A cable that is out for less than `cable_patience` ends nothing: what is open goes on when it is
// back, as long as the DHCP server, or with IPv6 alone a router, says that it is the same network.
// Otherwise all ends as after a longer time. A cable that is out for longer ends what is open, with
// connection_aborted, and connects fail at once until it is back; then the machine asks for its
// addresses as at the start, since it may be in another network. So it does at once when the card
// has another hardware address (changing_card).
#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vtr/allocators/pages.hpp>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/intrusive.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/dns/resolver.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/link_change.hpp>
#include <vtr/net/connect.hpp>
#include <vtr/net/network.hpp>
#include <vtr/net/stack.hpp>
#include <vtr/net/tcp_buffer_pools.hpp>
#include <vtr/net_config/any_address6.hpp>
#include <vtr/net_config/detail/machine_stream.hpp>
#include <vtr/net_config/detail/self_reach.hpp>
#include <vtr/net_config/leased_address.hpp>
#include <vtr/net_config/machine_config.hpp> // IWYU pragma: export
#include <vtr/net_config/resolver.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/random/entropy.hpp>
#include <vtr/random/siphash.hpp>
#include <vtr/time/time.hpp>

namespace vtr::net {

// A network card that knows whether its cable is in: `link_up()` as of the last look. It may have
// `poll()` and `next_deadline()`, which the machine calls then. A driver whose timers do not end
// has them on a loop of its own: net::run takes each on the board's for a coroutine that sleeps.
template <class C>
concept machine_card = io::packet_device<C> && io::link_device<C> && requires(const C& card) {
  { card.link_up() } -> std::convertible_to<bool>;
};

// One whose mac() is another when the adapter behind it has been replaced: it says so with
// `static constexpr bool mac_may_change = true`. The machine takes the new address then, and is a
// new one to the DHCP server. mac() may be zero until there is an adapter, the cable being out.
template <class C>
concept changing_card = machine_card<C> && C::mac_may_change;

// One whose board knows the processor: `static crypto::cpu_features crypto_features() noexcept`
// says what it has for AES-GCM. The machine then has the same function, as a system's network has,
// for TLS and QUIC on it; without one they run portable code, some thirty times slower. It may be
// called for each connection, so the card asks the processor once and keeps the answer: a virtual
// machine pays dearly for the question.
template <class C>
concept knowing_card = machine_card<C> && requires {
  { C::crypto_features() } noexcept;
};

// One that each core of a machine has for itself, with one address for all of them:
// net::run_on_every_core makes it (vtr/net_config/every_core.hpp, detail/core_card.hpp).
template <class C>
concept sharing_card = machine_card<C> && requires {
  typename C::shared_ipv4;
  typename C::shared_ipv6;
};

// What a machine is made from, below its network: the events, with the executor on them, random
// numbers, and the network card. `make_card` gives a card that takes its buffers from `frames`;
// a card that has to be started where it lies has `start(card)` in its board. With
// `tell(line)`, a board has a place for the lines of net::machine::tell.
//
// A device's program, which runs until it is switched off, asks its board for `off()`: a token
// (io::cancel_token) that the device's switch requests, or an empty one where the switch cuts the
// power. The machine does not need it, so a board without one is a board, for programs that end
// by themselves; every board of this repository has it.
template <class B>
concept board = io::blocking_event_source<B> && machine_card<typename B::card_type> &&
                requires(B& on, buffer_pool& frames) {
                  { on.loop() } noexcept -> std::same_as<exec::executor&>;
                  requires random::entropy_source<decltype(on.entropy())>;
                  { on.make_card(frames) } -> std::same_as<typename B::card_type>;
                };

namespace detail {
// What a machine on such a card asks for its addresses.
template <class Card>
struct machine_addresses {
  using ipv4 = leased_address;
  using ipv6 = any_address6;
};
template <sharing_card Card>
struct machine_addresses<Card> {
  using ipv4 = typename Card::shared_ipv4;
  using ipv6 = typename Card::shared_ipv6;
};
} // namespace detail

// What a machine's resolver is made of.
template <class Card>
using machine_names = resolver<typename detail::machine_addresses<Card>::ipv4,
                               typename detail::machine_addresses<Card>::ipv6>;

// One per card. It belongs to one core, stays where it is, and outlives all that is made from it.
template <machine_card Card>
class machine {
public:
  class resolver_type;
  class socket_type;
  using card_type = Card;
  using stream_type = machine_stream;
  using listener_type = machine_listener;
  using endpoint_type = io::ipv6_endpoint;
  using ipv4_type = typename detail::machine_addresses<Card>::ipv4;
  using ipv6_type = typename detail::machine_addresses<Card>::ipv6;

  // Nobody else is on this machine: a server that listens only for programs beside it has none.
  static constexpr bool has_loopback = false;

  // Starts the card. `on` must outlive this. Throws: `invalid_argument` with the
  // machine_config_error that names the field of a config that is not valid, `io_failure` when the
  // board has no random numbers, `out_of_space` without memory for the tables, and what the card
  // throws.
  template <board Board>
    requires std::same_as<Card, typename Board::card_type>
  explicit machine(Board& on, const machine_config& config = {});
  machine(const machine&) = delete;
  machine& operator=(const machine&) = delete;
  // It has left before (net::run sees to it).
  ~machine() { VTR_ASSERT(has_left()); }

  // As net::network says, with these differences.
  //
  // connect waits for the first address, `patience` at most. A machine that has one waits for one
  // of the other family only while it is asked for, not when nobody gave any. It throws
  // `connection_failure` (`network_unreachable`) when there is none; trouble() has the reason.
  // A lookup waits likewise for a name server, and then until its answer can be connected to.
  //
  // listen and bind take the unspecified address or one of the machine's own, and are reached
  // at every one of them. Throws also: `invalid_argument`, `unsupported` for a loopback address,
  // `address_unavailable` for another's.
  [[nodiscard]] exec::executor& loop() noexcept { return *loop_; }
  [[nodiscard]] random::entropy_ref& entropy() noexcept { return chance_; }
  task<io::outcome<machine_stream>> connect(io::ipv6_endpoint to, io::cancel_token stop = {});
  machine_listener listen(const io::ipv6_endpoint& at);
  socket_type bind(const io::ipv6_endpoint& at);
  // For a server that has one socket for all its clients: `on` holds `bytes` of the datagrams that
  // come while the program is busy, each counted as the 2 KiB of its frame; a new socket holds
  // eight. It can be somewhat more than `bytes`: 4.3 MiB for 4 of datagrams of 2,020 bytes, and a
  // datagram put together from fragments takes up to 128 KiB. The memory is taken as they come, and
  // only while there is enough for the rest of the machine (udp_socket::hold_datagrams). Empty, or
  // a line for a person when there is none.
  [[nodiscard]] std::string_view hold_datagrams(socket_type& on, std::size_t bytes,
                                                std::span<char> room = {}) noexcept;
  [[nodiscard]] resolver_type resolver() { return resolver_type(*this); }
  // The processor's instructions for AES-GCM, where the card says them.
  [[nodiscard]] static auto crypto_features() noexcept
    requires knowing_card<Card>
  {
    return Card::crypto_features();
  }
  bool poll() noexcept;
  void wait(time::instant deadline) noexcept;

  // What is wrong with this machine, if something is, the first of: not_running, no_cable,
  // no_address, no_name_server.
  [[nodiscard]] std::optional<connect_error> trouble() const noexcept;
  // The address that others reach this machine at now, an IPv4 one mapped, if it has one.
  [[nodiscard]] std::optional<io::ipv6_address> own_address() const noexcept;
  // Waits as connect does, until the machine has an address to reach one of `to_any` from, or it is
  // clear that it won't get one, or `stop`. For who connects with less patience than the machine
  // has: dns::over_tls asks its name servers then. `to_any` is read until the task has ended.
  task<void> wait_for_way(std::span<const io::ipv6_endpoint> to_any, io::cancel_token stop = {});
  // Whether the cable is in, and since when it is, or is not. A card with another hardware address
  // counts as a cable that has just been put in.
  [[nodiscard]] bool has_cable() const noexcept { return cable_; }
  [[nodiscard]] time::instant cable_since() const noexcept { return cable_moved_; }
  // A line for the person at the machine: goes where the board puts it, or nowhere.
  void tell(std::string_view line) noexcept {
    if (tell_ != nullptr)
      tell_(board_, line);
  }

  // For net::run: begins to ask for addresses and to watch the cable; ends all of it, giving
  // open connections a second for their last bytes and the addresses back; whether that is done.
  // It takes some 10 s at most. Another start may follow.
  // Throws: `out_of_space` when there is no memory for it; nothing is begun then.
  void start();
  void leave() noexcept;
  [[nodiscard]] bool has_left() const noexcept { return under_way_ == 0; }

  // The parts, for who needs more than a network has.
  [[nodiscard]] stack& tcp_ip() noexcept { return stack_; }
  [[nodiscard]] Card& card() noexcept { return card_; }
  [[nodiscard]] const ipv4_type& ipv4() const noexcept { return four_; }
  [[nodiscard]] const ipv6_type& ipv6() const noexcept { return six_; }

private:
  // Counts a task that the machine has begun.
  struct counted : detached_hook {
    machine* of = nullptr;
  };
  enum class phase : std::uint8_t { idle, working, leaving };
  static constexpr stack_protocols protocols{.ipv6 = true};

  template <class Board>
  static stack_config settings(Board& on, Card& card);
  static io::result<void> send(void* self, lease frame, std::uint32_t segment_size) noexcept;

  void begin(counted& hook, task<void> work, const char* name);
  template <class Address>
  task<void> keep(Address& address, io::cancel_token stop);
  task<void> watch();
  void cable_moved(bool in) noexcept;
  void look_at_confirmation() noexcept;
  void look_at_routers() noexcept;
  void forget_network() noexcept;
  // Whether the card has another hardware address than the stack; and takes it.
  [[nodiscard]] bool has_new_mac() const noexcept {
    if constexpr (changing_card<Card>)
      return card_.mac() != stack_.mac();
    else
      return false;
  }
  void take_new_mac() noexcept;
  [[nodiscard]] bool still_sending() const noexcept;

  // On a sharing_card (detail/machine_sharing.hpp). Whether this core has the card itself, and so
  // asks for the addresses and looks at the cable; with a card of its own a machine always does.
  [[nodiscard]] bool has_card() const noexcept {
    if constexpr (sharing_card<Card>)
      return card_.first();
    else
      return true;
  }
  bool meet_others() noexcept;     // what they sent, and what is new
  void tell_others() noexcept;     // what the network is, on the core with the card
  void hear_of_network() noexcept; // the same, on another

  // The cable has been out for so long that nobody waits for it.
  [[nodiscard]] bool given_up_on_cable() const noexcept {
    return !cable_ && loop_->now() - cable_moved_ >= config_.cable_patience;
  }
  [[nodiscard]] bool is_own(const io::ipv6_address& at) const noexcept;
  [[nodiscard]] bool has_address_for(const io::ipv6_address& to) const noexcept;
  [[nodiscard]] bool has_name_server() const noexcept; // one that it has an address to ask from
  // What a call may have to wait for; `way_to` is for one address.
  enum class needed : std::uint8_t { name_server, ipv4, ipv6, way_to };
  [[nodiscard]] bool has(needed what, const io::ipv6_address& to = {}) const noexcept;
  [[nodiscard]] bool in_vain(needed what, const io::ipv6_address& to,
                             time::instant patient_until) const noexcept;
  task<bool> until(needed what, io::cancel_token stop, io::ipv6_address to = {});
  [[nodiscard]] bool may_come(needed what) const noexcept;
  void check_place(const io::ipv6_address& at) const;

  // A lookup whose name servers could not say, before any has said anything in this network. Such
  // lookups ask again in turn, who has asked least first, and all together at the last turn that is
  // within the machine's patience: a name that is broken for good is then in nobody's way. The
  // list has those that wait; one that asks, ends or is destroyed is off it.
  struct name_turn : auto_unlink_hook {
    std::uint8_t turns = 0; // that it had
  };
  [[nodiscard]] const name_turn* next_to_ask() noexcept; // nullptr when nobody waits
  enum class name_retry : std::uint8_t { stopped, believed, now };
  task<name_retry> ask_names_again(name_turn& mine, time::instant held_until,
                                   io::cancel_token stop);
  void begin_with_names() noexcept;

  machine_config config_;
  exec::executor* loop_;
  random::entropy_ref chance_;
  void* board_;
  bool (*poll_)(void*) noexcept;
  void (*wait_)(void*, time::instant) noexcept;
  void (*tell_)(void*, std::string_view) noexcept = nullptr;

  paged_buffer_pool<> frames_{2048};
  Card card_;
  stack_config settings_;
  tcp_buffer_pools<> buffers_{settings_};
  protocol_stack<protocols> stack_;
  detail::self_reach self_{stack_};
  detail::guarded_card<Card> guarded_{card_, self_};
  ipv4_type four_;
  ipv6_type six_;

  counted receiving_{}, asking_{}, asking6_{}, watching_{};
  std::size_t under_way_ = 0; // of these four
  phase phase_ = phase::idle;
  std::optional<io::cancel_source> stop_receiving_, stop_asking_, nudge_; // made by each start()
  bool cable_ = false;      // whether it is in, as of the last look
  bool has_run_ = false;    // start() was called before
  bool seen_cable_ = false; // it was in, since start()
  bool ended_all_ = false;  // since it came out
  time::instant cable_moved_{};
  time::instant asking_since_{}; // when it started, or began to ask again
  std::uint32_t network_ = 0;    // how often it has forgotten a network: a resolver does too
  // When a lookup last ended with an IPv4 address and none here to use it from, and when a
  // connect last went out. The former explains a failure unless the latter does.
  std::optional<time::instant> missed_four_at_, tried_at_;
  // After a short time without the cable, while the network is asked whether it is the same one:
  // until when. The DHCP server is, how often it had said so before, or without an IPv4 address
  // the routers, how many advertisements had come.
  std::optional<time::instant> confirm_until_;
  bool had_four_ = false, had_six_ = false;
  std::uint32_t leases_before_ = 0;
  std::uint64_t told_before_ = 0;
  v6::link_watch link_; // the stack's, of the same cable
  // Whether a name server of this network has said something of a name: then it has a line, and
  // one that cannot say is believed. Until then, the lookups that wait, when the next one asks,
  // how long after that the one after it, and whether the last turn has come.
  bool names_heard_ = false;
  bool last_name_turn_ = false;
  intrusive_list<name_turn> name_turns_;
  time::instant next_name_question_{};
  time::duration name_pause_{};
};
namespace detail {
// What a program on every core of a machine is given: a machine, and more.
template <class Net>
concept made_from_machine = std::derived_from<Net, machine<typename Net::card_type>>;
} // namespace detail

template <board Board>
machine(Board&) -> machine<typename Board::card_type>;
template <board Board>
machine(Board&, const machine_config&) -> machine<typename Board::card_type>;

// Finds names as net::resolver does, and before the machine knows a name server waits for one,
// three seconds longer than for an address at most. A home router that was switched on with the
// machine gives it an address at once, and says SERVFAIL or REFUSED until its own line is up. So
// as long as no name server of this network has said anything of a name, such a lookup asks again
// after 1, 2, 4, 8 and 16 s, within `patience` after the start or the cable's return: the last time
// some 36 s after it.
template <machine_card Card>
class machine<Card>::resolver_type : public machine_names<Card> {
  using names = machine_names<Card>;
  friend typename detail::resolver_sockets<true>::resolver;

public:
  explicit resolver_type(machine& on)
      : names(on.stack_, *on.loop_, {.seed = random::make_key(on.chance_)}, on.four_, on.six_),
        machine_(&on), network_(on.network_) {}

  // For who has another address of `host`: gives this one also when it cannot be connected to
  // yet, and so does not wait for that.
  task<dns::result> resolve_more(const char* host, std::uint16_t type, io::cancel_token stop) {
    return look_up(dns::host_text(host), type, stop, false);
  }

private:
  task<dns::result> look_up(dns::host_text host, std::uint16_t type, io::cancel_token stop,
                            bool to_connect = true) {
    const time::instant began = machine_->loop_->now();
    dns::result found{.code = dns::status::no_servers};
    std::uint32_t asked_in = 0; // the network of this lookup's last try: another may look up beside
    name_turn turn;
    bool again = false;
    do {
      if (!this->known(host, type, {})) {
        const bool waited = co_await machine_->until(needed::name_server, stop);
        if (!waited)
          co_return dns::result{.code = dns::status::canceled};
        if (machine_->given_up_on_cable() || machine_->phase_ != phase::working)
          co_return dns::result{.code = dns::status::no_servers};
      }
      if (network_ != machine_->network_) { // what the last one's servers said may be wrong here
        network_ = machine_->network_;
        this->flush();
      }
      asked_in = network_;
      const std::uint64_t answers = this->stats().answers;
      found = co_await names::look_up(host, type, stop);
      if (asked_in != machine_->network_) {
        // A server of a network that the machine has left meanwhile could not answer.
        again = found.code != dns::status::ok && found.code != dns::status::canceled;
        continue;
      }
      machine_->names_heard_ |= this->stats().answers != answers;
      again = false;
      if (found.code == dns::status::server_failure && !machine_->names_heard_) {
        const auto then = co_await machine_->ask_names_again(turn, found.expires, stop);
        if (then == name_retry::stopped)
          co_return dns::result{.code = dns::status::canceled};
        again = then == name_retry::now;
        // Another lookup has shown that the line is up, so that failure is no news any more.
        if (again && machine_->names_heard_ && machine_->loop_->now() < found.expires)
          this->flush();
      }
    } while (again);
    // An address that cannot be used yet is not given yet: who gets it connects at once, with
    // less patience than a DHCP server needs.
    if (found.code == dns::status::ok && found.count != 0 && to_connect) {
      const auto its_own = type == dns::type_a ? needed::ipv4 : needed::ipv6;
      const bool waited = co_await machine_->until(its_own, stop);
      if (!waited)
        co_return dns::result{.code = dns::status::canceled};
      // No use without one, unless an IPv6 address of the same host was tried meanwhile.
      if (its_own == needed::ipv4 && !machine_->has(its_own) &&
          !(machine_->tried_at_ && *machine_->tried_at_ >= began))
        machine_->missed_four_at_ = machine_->loop_->now();
    }
    co_return found;
  }

  machine* machine_;
  std::uint32_t network_; // the machine's, at the last lookup
};

// A UDP socket, which also reaches the sockets of its own machine.
template <machine_card Card>
class machine<Card>::socket_type {
public:
  using endpoint_type = io::ipv6_endpoint;
  socket_type() noexcept = default;

  // What receive_from gives to be awaited.
  class receive_awaiter {
  public:
    receive_awaiter(socket_type& on, lease into, io::cancel_token stop) noexcept
        : on_(&on), wait_(on.socket_.receive_from(std::move(into), stop)) {}
    bool await_ready() noexcept { return wait_.await_ready(); }
    bool await_suspend(std::coroutine_handle<> caller) noexcept {
      return wait_.await_suspend(caller);
    }
    io::completion<io::datagram_info<io::ipv6_endpoint>> await_resume() {
      auto got = wait_.await_resume();
      if (got.status && got.status->source.address() == on_->machine_->self_.neighbor())
        got.status->source = {on_->at_home(), got.status->source.port()};
      return got;
    }

  private:
    socket_type* on_;
    udp6_socket::receive_awaiter wait_;
  };
  receive_awaiter receive_from(lease into, io::cancel_token stop = {}) noexcept {
    return {*this, std::move(into), stop};
  }
  udp_socket::send_awaiter send_to(lease datagram, io::ipv6_endpoint to,
                                   io::cancel_token stop = {}) noexcept {
    if (machine_->is_own(to.address()))
      to = {machine_->self_.neighbor(), to.port()};
    return socket_.send_to(std::move(datagram), to, stop);
  }
  // As udp_socket's. Of the card, whomever the datagram is for.
  [[nodiscard]] bool room_to_send() const noexcept { return socket_.room_to_send(); }
  // The address that it was bound to, and its port.
  [[nodiscard]] io::ipv6_endpoint local_endpoint() const noexcept {
    return {bound_, socket_.local_endpoint().port()};
  }
  void close() noexcept { socket_.close(); }

private:
  friend machine;
  socket_type(machine& on, const io::ipv6_endpoint& at)
      : machine_(&on), bound_(at.address()), socket_(on.stack_.udp6_bind(at.port())) {}
  // Whom a datagram of this machine's comes from.
  [[nodiscard]] io::ipv6_address at_home() const noexcept {
    return detail::is_unspecified(bound_) ? machine_->own_address().value_or(bound_) : bound_;
  }

  machine* machine_ = nullptr;
  io::ipv6_address bound_{};
  udp6_socket socket_;
};

} // namespace vtr::net

#include <vtr/net_config/detail/machine_impl.hpp>
