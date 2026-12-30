// What the network of one core of net::run_on_every_core (vtr/net/every_core.hpp, decision 0289)
// has whatever the cores are made of, a system's threads (vtr/net/on_core.hpp) or the processors
// of a machine without a system (net-config's vtr/net_config/every_core.hpp): core(), which knows
// of all of them, and a stream that is counted. For who writes such a network.
#pragma once

#include <algorithm>
#include <cstddef>
#include <utility>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/concepts.hpp>

namespace vtr::net {

// One connection of a core: the network's stream `Below`, which tells the `Seat` that counts it
// when it has ended. It ends on its core, before its network. It is no `Below` to others: one that
// was moved into that would be open and in no count.
template <class Below, class Seat>
class counted_stream : private Below {
  using below = Below;
  using seat_type = Seat;

public:
  using endpoint_type = io::ipv6_endpoint;
  using below::local_endpoint;
  using below::peer_endpoint;
  using below::read;
  using below::shutdown_write;
  using below::write;
  using below::write_gather;
  using below::write_owned;

  // One that this machine opened; it is in no count.
  explicit counted_stream(below&& made) noexcept : below(std::move(made)) {}
  // One that was accepted. `counted`: null for one that is in no count.
  counted_stream(below&& made, seat_type* counted, bool one_too_many) noexcept
      : below(std::move(made)), counted_(counted), one_too_many_(one_too_many) {}
  counted_stream(counted_stream&& other) noexcept
      : below(static_cast<below&&>(other)), counted_(std::exchange(other.counted_, nullptr)),
        one_too_many_(other.one_too_many_) {}
  counted_stream& operator=(counted_stream&& other) noexcept {
    if (this != &other) {
      ended();
      below::operator=(static_cast<below&&>(other));
      counted_ = std::exchange(other.counted_, nullptr);
      one_too_many_ = other.one_too_many_;
    }
    return *this;
  }
  ~counted_stream() { ended(); }

  void close() noexcept {
    below::close();
    ended();
  }
  void abort() noexcept
    requires io::abortable_stream<below>
  {
    below::abort();
    ended();
  }
  // It came when the port had as many as its listener's `most` allows: to be told so and closed.
  [[nodiscard]] bool one_too_many() const noexcept { return one_too_many_; }

private:
  void ended() noexcept {
    if (seat_type* const of = std::exchange(counted_, nullptr))
      of->ended();
  }
  seat_type* counted_ = nullptr; // the run's; null once it has ended
  bool one_too_many_ = false;
};

namespace detail {

// The arguments of the program on one core, for the question whether an object is one of them.
struct lent_arguments {
  const void* of = nullptr; // null when nobody said which there are
  bool (*has)(const void* of, const void* object) noexcept = nullptr;
};

// What a core has of all of them. `All`, which they share: doors<System> (detail/doors.hpp), or an
// image's.
template <class All>
struct one_of_all {
  All* all_; // the run's; null on one core
  std::size_t index_;
  std::size_t free_ports_ = 0; // listens with port 0
  bool not_the_first_ = false; // what `listen` threw last was another core's failure before
  bool by_key_ = false;        // Ctrl-C ended a program on one core
  lent_arguments given_{};
  io::cancel_source ending_{}; // the stop of all, seen here
};

} // namespace detail

// What a core knows of all of them. Of its network, which outlives it.
template <class All>
class core_of_all {
public:
  explicit core_of_all(detail::one_of_all<All>& own) noexcept : own_(&own) {}
  [[nodiscard]] std::size_t index() const noexcept { return own_->index_; }
  [[nodiscard]] std::size_t count() const noexcept {
    return own_->all_ == nullptr ? 1 : own_->all_->cores();
  }
  // One of them, for a letter that is to be sent once.
  [[nodiscard]] bool first() const noexcept { return index() == 0; }
  // This core's part of what the program may have: the parts of all make `whole`, but each has
  // one at least.
  [[nodiscard]] std::size_t share_of(std::size_t whole) const noexcept {
    return std::max<std::size_t>(1, whole / count() + (index() < whole % count() ? 1 : 0));
  }
  // Every core's stop: ctrl_c() is true, and stop() requested, on this core when it returns.
  void end_all() noexcept {
    if (own_->all_ != nullptr)
      own_->all_->end_all();
    own_->ending_.request_cancel();
  }
  // Once end_all was called, somebody pressed Ctrl-C and a core heard of it, or a core's program
  // has thrown.
  [[nodiscard]] io::cancel_token stop() const noexcept { return own_->ending_.token(); }

  // --- for a server on all cores, as web::serve is one

  // Whether Ctrl-C was why the stop came, and not the program.
  [[nodiscard]] bool stopped_by_key() const noexcept {
    return own_->all_ == nullptr ? own_->by_key_ : own_->all_->by_key();
  }
  // Whether what listen() threw here last is what another core heard before, which says so to the
  // person at the console.
  [[nodiscard]] bool failed_elsewhere() const noexcept { return own_->not_the_first_; }
  // Whether the object lies in one of the program's arguments, as net::run_on_every_core gave them.
  // One that does not was made by the program: the other cores have others.
  [[nodiscard]] bool is_argument(const void* object) const noexcept {
    return own_->given_.of == nullptr || own_->given_.has(own_->given_.of, object);
  }
  // True for the first who asks, on all cores: for a mistake of the program's that each core finds
  // when it starts, and that is told to the person at the console once.
  [[nodiscard]] bool tells_mistake() const noexcept {
    return own_->all_ == nullptr || own_->all_->tells_mistake();
  }
  // Calls `use()`, which is short and does not throw, while no other core is in such a call: for
  // the one person at the console, whom servers at several ports tell something.
  void in_turn(auto&& use) const noexcept {
    if (own_->all_ == nullptr)
      use();
    else
      own_->all_->in_turn(use);
  }

private:
  detail::one_of_all<All>* own_;
};

} // namespace vtr::net
