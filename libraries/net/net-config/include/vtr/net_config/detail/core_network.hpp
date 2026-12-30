// The network of one core of net::run_on_every_core on a machine without an operating system
// (vtr/net_config/every_core.hpp): a net::machine of its own on the card that all have
// (core_card.hpp), and what the cores have together. It has what net::on_core has on a system with
// threads (vtr/net/on_core.hpp), so a program and a server on all cores are the same for both.
//
// Each core listens for itself; which of them gets a connection follows from the addresses and
// ports of both ends (vtr/net/steering.hpp).
#pragma once

#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <new>
#include <optional>
#include <utility>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/error.hpp>
#include <vtr/net/core_parts.hpp>
#include <vtr/net/together.hpp>
#include <vtr/net_config/detail/core_card.hpp>
#include <vtr/net_config/detail/crew.hpp>
#include <vtr/net_config/detail/machine_sharing.hpp>
#include <vtr/net_config/machine.hpp>
#include <vtr/random/siphash.hpp>

namespace vtr::net {

namespace detail {

// A listener of a core. With one core it is the machine's own.
class crew_listener {
public:
  using stream_type = counted_stream<machine_stream, crew::port>;
  using endpoint_type = io::ipv6_endpoint;

  explicit crew_listener(machine_listener alone) noexcept : own_(std::move(alone)) {}
  crew_listener(machine_listener made, crew& all, crew::port& at) noexcept
      : own_(std::move(made)), all_(&all), at_(&at) {}
  crew_listener(crew_listener&& other) noexcept
      : own_(std::move(other.own_)), all_(other.all_), at_(std::exchange(other.at_, nullptr)),
        open_(std::exchange(other.open_, false)) {}
  crew_listener& operator=(crew_listener&& other) noexcept {
    if (this != &other) {
      close();
      own_ = std::move(other.own_);
      all_ = other.all_;
      at_ = std::exchange(other.at_, nullptr);
      open_ = std::exchange(other.open_, false);
    }
    return *this;
  }
  ~crew_listener() { close(); }

  // As the machine's listener's.
  class accepting {
  public:
    accepting(crew_listener& of, io::cancel_token stop) noexcept
        : at_(of.at_), wait_(of.own_.accept(stop)) {}
    bool await_ready() noexcept { return wait_.await_ready(); }
    bool await_suspend(std::coroutine_handle<> waiter) noexcept {
      return wait_.await_suspend(waiter);
    }
    io::outcome<stream_type> await_resume() {
      auto got = wait_.await_resume();
      if (!got) {
        if (at_ != nullptr)
          at_->accept_failed();
        return std::unexpected(got.error());
      }
      if (at_ == nullptr)
        return stream_type(std::move(*got));
      const bool one_too_many = at_->came();
      return stream_type(std::move(*got), one_too_many ? nullptr : at_, one_too_many);
    }

  private:
    crew::port* at_;
    machine_listener::accept_awaiter wait_;
  };
  accepting accept(io::cancel_token stop = {}) noexcept { return {*this, stop}; }
  [[nodiscard]] io::ipv6_endpoint local_endpoint() const noexcept { return own_.local_endpoint(); }

  // As net::core_listener's of the same names.
  bool most(std::uint64_t connections) noexcept {
    if (at_ == nullptr)
      return false;
    at_->most(connections);
    return true;
  }
  [[nodiscard]] std::optional<std::uint64_t> open_at_failure() const noexcept {
    if (at_ == nullptr)
      return {};
    return at_->open_then();
  }
  template <class T>
  held_as<T>* hold(release_of_held& how) try {
    if (at_ == nullptr) {
      how = {nullptr, [](void*, held_together&) noexcept { return true; }};
      return new held_as<T>(1);
    }
    how = {all_,
           [](void* of, held_together& it) noexcept { return static_cast<crew*>(of)->let_go(it); }};
    return all_->template hold<T>(*at_);
  } catch (const std::bad_alloc&) {
    raise<out_of_space>(errc::no_buffer_space);
  }
  void close() noexcept {
    if (!std::exchange(open_, false))
      return;
    own_.close();
    if (at_ != nullptr)
      all_->leave(*at_);
  }

private:
  machine_listener own_;
  crew* all_ = nullptr;
  crew::port* at_ = nullptr; // null with one core, and once moved from
  bool open_ = true;
};

} // namespace detail

// See the top of this file. It belongs to its core. A program takes it as `auto&`.
template <class Card>
class core_machine : detail::one_of_all<detail::crew>, public machine<detail::core_card<Card>> {
  using below = machine<detail::core_card<Card>>;
  using mine = detail::one_of_all<detail::crew>;
  using mine::all_;
  using mine::ending_;
  using mine::free_ports_;
  using mine::index_;
  using mine::not_the_first_;

public:
  using endpoint_type = io::ipv6_endpoint;
  using stream_type = detail::crew_listener::stream_type;
  using listener_type = detail::crew_listener;
  class socket_type;

  // `on` is this core's board (every_core.hpp). Throws: as net::machine.
  template <class Board>
  core_machine(detail::crew& all, std::size_t index, Board& on, const machine_config& config)
      : mine{.all_ = &all, .index_ = index}, below(on, config) {
    if (all.cores() == 1) // known since the machine has started its card
      all_ = nullptr;
  }
  ~core_machine() { ending_.request_cancel(); } // for who still waits for it

  [[nodiscard]] core_of_all<detail::crew> core() noexcept {
    return core_of_all<detail::crew>(*this);
  }
  // For who runs the program, before it begins.
  void lends(detail::lent_arguments these) noexcept { mine::given_ = these; }
  // For the same, at the end: whether frames of the others still wait for the card, on core 0.
  [[nodiscard]] bool has_to_send() noexcept { return below::card().has_to_send(); }
  // The frames between the cores, of all of them.
  [[nodiscard]] detail::crew_counts between_cores() noexcept {
    return below::card().all().counts();
  }

  // As net::machine's.
  task<io::outcome<stream_type>> connect(io::ipv6_endpoint to, io::cancel_token stop = {}) {
    auto made = co_await below::connect(to, stop);
    if (!made)
      co_return std::unexpected(made.error());
    co_return stream_type(std::move(*made));
  }
  // As net::machine's, for all cores that listen there. With port 0 the first call of each core is
  // one port, the second another. Throws: as net::machine's; out_of_space (no_buffer_space) without
  // room for one more port.
  listener_type listen(const io::ipv6_endpoint& at) {
    not_the_first_ = false;
    if (all_ == nullptr)
      return listener_type(below::listen(at));
    const bool free = at.port() == 0;
    const std::size_t nth = free ? free_ports_ : 0;
    try {
      detail::crew::port& there = all_->listen(at, nth, random::make_key(below::entropy()).k0);
      try {
        listener_type made(below::listen({at.address(), there.number()}), *all_, there);
        free_ports_ += free ? 1 : 0; // one that failed is none: the next call is for the same port
        return made;
      } catch (...) {
        all_->leave(there);
        throw;
      }
    } catch (...) {
      not_the_first_ = all_->refused(index_, at, nth);
      throw;
    }
  }
  // As net::machine's. A port has one socket on the whole machine. Throws: as net::machine's, and
  // state_conflict (address_in_use) also when it is another core's.
  socket_type bind(const io::ipv6_endpoint& at) {
    if (all_ == nullptr)
      return socket_type(below::bind(at), nullptr, 0);
    if (at.port() == 0) { // one of this core's own share, or the next there that nobody has
      const std::size_t cores = all_->cores(), share = (65536 - steering_ephemeral_min) / cores;
      const std::uint64_t chance = random::make_key(below::entropy()).k0;
      const std::size_t lowest =
          steering_ephemeral_min + (index_ + cores - steering_ephemeral_min % cores) % cores;
      for (std::size_t i = 0; i < share; ++i) {
        const auto number = static_cast<std::uint16_t>(lowest + (chance + i) % share * cores);
        if (all_->take_udp(number, index_))
          try {
            return socket_type(below::bind({at.address(), number}), all_, number);
          } catch (const state_conflict&) { // a socket of the stack's own has it
            all_->give_udp(number);
          } catch (...) {
            all_->give_udp(number);
            throw;
          }
      }
      raise<state_conflict>(errc::address_in_use);
    }
    if (!all_->take_udp(at.port(), index_))
      raise<state_conflict>(errc::address_in_use);
    try {
      return socket_type(below::bind(at), all_, at.port());
    } catch (...) {
      all_->give_udp(at.port());
      throw;
    }
  }
  // This core's UDP socket at the address and port of a listener of all cores: for HTTP/3 beside
  // HTTP/1.1. A sender's core follows from the addresses and ports of both ends, as a connection's
  // does. While that core has no socket there, the next one that has gets the datagram; so all
  // cores open theirs before one of them reads. When one core closes its own, the senders of the
  // others stay where they are. A datagram in fragments is lost there, and counted. A core's first
  // call takes memory for the frames that it sends (crew_wide).
  // Throws: as net::machine's bind; out_of_space (no_buffer_space) also without that memory;
  // state_conflict (address_in_use) also when a core has bound the port alone; invalid_argument
  // (invalid_argument) on several cores for a port from 49152 on, all of whose senders one core
  // would have.
  socket_type bind_beside(const listener_type& at) {
    not_the_first_ = false;
    const io::ipv6_endpoint where = at.local_endpoint();
    if (all_ == nullptr)
      return socket_type(below::bind(where), nullptr, 0);
    if (where.port() >= steering_ephemeral_min)
      raise<invalid_argument>(errc::invalid_argument);
    constexpr std::size_t over_udp = SIZE_MAX; // no `nth` of a listener's
    try {
      if (!all_->take_udp_beside(where.port()))
        raise<state_conflict>(errc::address_in_use);
      try {
        all_->widen(index_); // for its answers
        return socket_type(below::bind(where), all_, where.port(), true);
      } catch (...) {
        all_->give_udp_beside(where.port());
        throw;
      }
    } catch (...) {
      not_the_first_ = all_->refused(index_, where, over_udp);
      throw;
    }
  }

  bool poll() noexcept {
    const bool progress = below::poll();
    if (all_ == nullptr || !all_->ending() || ending_.requested())
      return progress;
    ending_.request_cancel();
    return true;
  }
};

// The machine's socket, which gives its port back for all cores when it is closed.
template <class Card>
class core_machine<Card>::socket_type : public below::socket_type {
  using base = typename below::socket_type;

public:
  socket_type() noexcept = default;
  // `beside`: other cores have one there too.
  socket_type(base made, detail::crew* all, std::uint16_t number, bool beside = false) noexcept
      : base(std::move(made)), all_(all), number_(number), beside_(beside) {}
  socket_type(socket_type&& other) noexcept
      : base(static_cast<base&&>(other)), all_(std::exchange(other.all_, nullptr)),
        number_(other.number_), beside_(other.beside_) {}
  socket_type& operator=(socket_type&& other) noexcept {
    if (this != &other) {
      give_back();
      base::operator=(static_cast<base&&>(other));
      all_ = std::exchange(other.all_, nullptr);
      number_ = other.number_;
      beside_ = other.beside_;
    }
    return *this;
  }
  ~socket_type() { give_back(); }
  void close() noexcept {
    base::close();
    give_back();
  }

private:
  void give_back() noexcept {
    detail::crew* const all = std::exchange(all_, nullptr);
    if (all == nullptr)
      return;
    if (beside_)
      all->give_udp_beside(number_);
    else
      all->give_udp(number_);
  }
  detail::crew* all_ = nullptr; // null with one core, and once it is closed
  std::uint16_t number_ = 0;
  bool beside_ = false; // from bind_beside
};

} // namespace vtr::net
