// The network of one core of net::run_on_every_core (vtr/net/every_core.hpp, decision 0289): its
// system's, with a loop of its own, and with what the cores have together:
//
//   net.core().index()        // which one it is, from 0
//   net.core().first()        // for what only one of them does
//   net.core().share_of(90)   // its part of a number that is the whole program's
//   net.core().end_all()      // the stop of all
//
// Listeners at one address are one port, which all cores that accept there serve: each connection
// goes to the core that has the fewest, and from one that computes to one that has time. While a
// core listens and nobody accepts, who comes waits, as at one listener of a system. A listener's
// end_all() closes the port on all cores. All other calls are the system's network's own.
#pragma once

#include <algorithm>
#include <concepts>
#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <list>
#include <new>
#include <optional>
#include <type_traits>
#include <utility>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/error.hpp>
#include <vtr/net/detail/doors.hpp>
#include <vtr/sync/sync.hpp>
#include <vtr/time/time.hpp>

namespace vtr::net {

template <class System>
class on_core;

// One connection of a core: the system's stream, which tells when it has ended, so that the next
// one goes to the core with the fewest. It ends on its core's thread, before its network. It is no
// system's stream to others: one that was moved into that would be open and in no count.
template <class System>
class core_stream : private System::network::stream_type {
  using below = typename System::network::stream_type;
  using seat_type = typename detail::doors<System>::seat_type;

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
  explicit core_stream(below&& made) noexcept : below(std::move(made)) {}
  // One that was accepted. `counted`: null for one that is in no count.
  core_stream(below&& made, seat_type* counted, bool one_too_many) noexcept
      : below(std::move(made)), counted_(counted), one_too_many_(one_too_many) {}
  core_stream(core_stream&& other) noexcept
      : below(static_cast<below&&>(other)), counted_(std::exchange(other.counted_, nullptr)),
        one_too_many_(other.one_too_many_) {}
  core_stream& operator=(core_stream&& other) noexcept {
    if (this != &other) {
      ended();
      below::operator=(static_cast<below&&>(other));
      counted_ = std::exchange(other.counted_, nullptr);
      one_too_many_ = other.one_too_many_;
    }
    return *this;
  }
  ~core_stream() { ended(); }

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

// What a core has at one port. The network owns it, and its listener uses it.
template <class System>
struct core_door {
  using shared = doors<System>;
  core_door(exec::executor& loop, shared& of, typename shared::port& there, std::size_t core)
      : all(&of), at(&there), seat(&there.seat_of(core)), index(core), waiting(loop) {}

  // Takes the next one for who waits here. One in each turn of the loop: what is taken stays with
  // this core, and what waits in the seat can still go to another.
  bool poll() noexcept {
    if (woken || closed)
      return false;
    if (at->hears_end(index)) {
      leave();
      return true;
    }
    if (waiting.empty())
      return false;
    if (!given && !failure) { // else one that was woken for it ended before it ran
      typename shared::arrival thing;
      bool counts = false;
      if (seat->take(thing, counts))
        given = thing;
      else if (!(failure = at->take_failure()))
        return false;
    }
    woken = true;
    waiting.wake_one();
    return true;
  }
  // Whether it looks for connections now. Otherwise what comes waits in the seat.
  [[nodiscard]] bool looks() const noexcept { return joined && !waiting.empty(); }

  // Somebody waits here now: for the first time, or again.
  void join() noexcept {
    if (std::exchange(joined, true) && !std::exchange(away, false))
      return;
    seat->join();
    all->news(); // the keeper may hold a connection that nobody was there for
  }
  // Before the core sleeps: nobody waits here, so what comes goes to others.
  void nobody_waits() noexcept {
    if (joined && !closed && !std::exchange(away, true))
      seat->away();
  }
  void leave() noexcept {
    if (std::exchange(closed, true))
      return;
    if (joined)
      seat->leave();
    if (given) { // it was woken for this one and has not taken it
      if (!given->one_too_many)
        seat->ended();
      System::drop(std::exchange(given, std::nullopt)->connection);
      at->count_dropped();
    }
    all->leave(index, *at);
    waiting.wake_all();
  }

  shared* all;
  typename shared::port* at;
  typename shared::seat_type* seat;
  std::size_t index;
  sync::wait_list waiting;
  std::optional<typename shared::arrival> given; // for the accept that was woken
  std::optional<io::error> failure;              // likewise
  std::size_t accepts = 0;                       // that are there, waiting or not
  bool woken = false;                            // one of them, and it has not run yet
  bool joined = false;                           // since the first accept
  bool away = false;                             // since a sleep with no accept
  bool closed = false;
  bool gone = false; // its listener is; the network forgets it once `accepts` is 0
};

} // namespace detail

// A listener of a core (see the top of this file). With one core it is the system's own.
template <class System>
class core_listener {
  using below = typename System::network::listener_type;
  using door_type = detail::core_door<System>;

public:
  using stream_type = core_stream<System>;
  using endpoint_type = io::ipv6_endpoint;

  // Of a program on one core.
  explicit core_listener(below&& alone) : alone_(std::move(alone)) {}
  core_listener(typename System::network& net, door_type& at) noexcept : net_(&net), door_(&at) {}
  core_listener(core_listener&& other) noexcept
      : alone_(std::move(other.alone_)), net_(other.net_),
        door_(std::exchange(other.door_, nullptr)) {}
  core_listener& operator=(core_listener&& other) noexcept {
    if (this != &other) {
      let_go();
      alone_ = std::move(other.alone_);
      net_ = other.net_;
      door_ = std::exchange(other.door_, nullptr);
    }
    return *this;
  }
  ~core_listener() { let_go(); }

  // The next connection. From the first call on this core gets some.
  class accepting : sync::wait_awaiter_base {
    using direct = decltype(std::declval<below&>().accept(io::cancel_token{}));

  public:
    accepting(core_listener& of, io::cancel_token stop) : net_(of.net_), door_(of.door_) {
      if (of.alone_)
        direct_.emplace(*of.alone_, stop);
      stop_ = stop;
      if (door_ != nullptr)
        ++door_->accepts;
    }
    accepting(const accepting&) = delete;
    accepting& operator=(const accepting&) = delete;
    ~accepting() {
      if (door_ == nullptr)
        return;
      --door_->accepts;
      if (w.granted)
        door_->woken = false;
    }
    bool await_ready() {
      if (direct_)
        return direct_->it.await_ready();
      return door_ == nullptr || door_->closed;
    }
    template <class Promise>
    bool await_suspend(std::coroutine_handle<Promise> waiter) {
      if (direct_) {
        using given = decltype(direct_->it.await_suspend(waiter));
        if constexpr (std::is_void_v<given>) {
          direct_->it.await_suspend(waiter);
          return true;
        } else {
          return direct_->it.await_suspend(waiter);
        }
      }
      door_->join();
      return door_->waiting.enqueue(w, waiter, stop_);
    }
    io::outcome<stream_type> await_resume() {
      if (direct_) {
        auto got = direct_->it.await_resume();
        if (!got)
          return std::unexpected(got.error());
        return stream_type(std::move(*got));
      }
      if (w.canceled)
        return std::unexpected(io::error::canceled);
      if (door_ == nullptr || door_->closed)
        return std::unexpected(io::error::closed);
      if (const auto why = std::exchange(door_->failure, std::nullopt)) {
        if (!io::is_accept_outcome(*why))
          io::raise_failure(*why);
        return std::unexpected(*why);
      }
      const auto thing = *std::exchange(door_->given, std::nullopt);
      return stream_type(System::open(*net_, thing.connection),
                         thing.one_too_many ? nullptr : door_->seat, thing.one_too_many);
    }

  private:
    struct made_by {
      made_by(below& from, io::cancel_token stop) : it(from.accept(stop)) {}
      direct it;
    };
    typename System::network* net_;
    door_type* door_;
    io::cancel_token stop_;
    std::optional<made_by> direct_;
  };

  // As the system's listener's: the stream, `canceled`, `closed`, `no_descriptors` and the others.
  accepting accept(io::cancel_token stop = {}) { return accepting(*this, stop); }
  [[nodiscard]] io::ipv6_endpoint local_endpoint() const {
    if (alone_)
      return alone_->local_endpoint();
    return door_ == nullptr ? io::ipv6_endpoint{} : door_->at->local_endpoint();
  }
  // At most so many connections at a time, on all cores together: a stream beyond them says
  // one_too_many(). False on one core, where who accepts counts them itself.
  bool most(std::uint64_t connections) noexcept {
    if (door_ == nullptr)
      return false;
    door_->at->most(connections);
    return true;
  }
  // How many were open there, on all cores, when an accept failed as the last one did; for a line
  // that says so. Nothing on one core, where who accepts counts them itself.
  [[nodiscard]] std::optional<std::uint64_t> open_at_failure() const noexcept {
    if (door_ == nullptr)
      return {};
    return door_->at->open_then();
  }
  // For net::together only (vtr/net/together.hpp), which has the contract.
  template <class T>
  detail::held_as<T>* hold(detail::release_of_held& how) try {
    if (door_ == nullptr) {
      how = {nullptr, [](void*, detail::held_together&) noexcept { return true; }};
      return new detail::held_as<T>(1);
    }
    how = {door_->all, [](void* of, detail::held_together& it) noexcept {
             return static_cast<detail::doors<System>*>(of)->let_go(it);
           }};
    return door_->all->template hold<T>(*door_->at);
  } catch (const std::bad_alloc&) {
    raise<out_of_space>(errc::no_buffer_space);
  }
  void close() noexcept {
    if (alone_)
      alone_->close();
    if (door_ != nullptr)
      door_->leave();
  }
  // close(), of the listeners of all cores there: each of the others learns it at its accept, which
  // gives `closed`. A core whose listener comes only afterwards learns it at its first accept. So
  // a program that listens there again on every core, round by round, has each end once on each.
  // Nothing when this one is closed.
  void end_all() noexcept {
    if (door_ != nullptr && !door_->closed)
      door_->all->end(door_->index, *door_->at);
    close();
  }

private:
  void let_go() noexcept {
    if (door_ == nullptr)
      return;
    door_->leave();
    std::exchange(door_, nullptr)->gone = true;
  }
  std::optional<below> alone_;
  typename System::network* net_ = nullptr;
  door_type* door_ = nullptr; // the network's; null with one core, and once moved from
};

namespace detail {

// The arguments of the program on one core, for the question whether an object is one of them.
struct lent_arguments {
  const void* of = nullptr; // null when nobody said which there are
  bool (*has)(const void* of, const void* object) noexcept = nullptr;
};

// What the network of a core has beside its system's. That one goes first, and coroutines that
// nobody counts end meanwhile, which may have a listener or the stop.
template <class System>
struct beside_network {
  doors<System>* all_; // the run's; null on one core
  std::size_t index_;
  std::size_t free_ports_ = 0; // listens with port 0
  bool not_the_first_ = false; // what `listen` threw last was another core's failure before
  bool by_key_ = false;        // Ctrl-C ended a program on one core
  lent_arguments given_{};
  io::cancel_source ending_{}; // the stop of all, seen here
  io::cancel_source quiet_{};  // ends `bell_`
  std::list<core_door<System>> doors_{};
  std::optional<task<void>> bell_{};
};

} // namespace detail

// What a core knows of all of them. Of its network, which outlives it.
template <class System>
class core_of_all {
public:
  explicit core_of_all(detail::beside_network<System>& own) noexcept : own_(&own) {}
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
  detail::beside_network<System>* own_;
};

// See the top of this file. It belongs to its core's thread. A function that is given one takes it
// as `auto&` or as net::core_network&: as the system's network it would listen for itself.
template <class System>
class on_core : detail::beside_network<System>, public System::network {
  using below = typename System::network;
  using shared = detail::doors<System>;
  using beside = detail::beside_network<System>;
  using beside::all_;
  using beside::bell_;
  using beside::by_key_;
  using beside::doors_;
  using beside::ending_;
  using beside::free_ports_;
  using beside::given_;
  using beside::index_;
  using beside::not_the_first_;
  using beside::quiet_;

public:
  using endpoint_type = io::ipv6_endpoint;
  using stream_type = core_stream<System>;
  using listener_type = core_listener<System>;

  // `all` is null for a program on one core. Throws: as the system's network.
  template <class... Below>
  explicit on_core(shared* all, std::size_t index, Below&&... args)
      : beside{.all_ = all, .index_ = index}, below(std::forward<Below>(args)...) {
    if (all_ != nullptr) {
      bell_.emplace(hear(*this));
      bell_->handle().resume();
    }
  }
  on_core(const on_core&) = delete;
  on_core& operator=(const on_core&) = delete;
  ~on_core() {
    ending_.request_cancel(); // for who still waits for it
    if (!bell_)
      return;
    quiet_.request_cancel();
    exec::event_loop(this->loop(), [&] { return bell_->done(); }, static_cast<below&>(*this));
  }

  [[nodiscard]] core_of_all<System> core() noexcept { return core_of_all<System>(*this); }
  // For who runs the program (vtr/net/every_core.hpp), before it begins.
  void lends(detail::lent_arguments these) noexcept { given_ = these; }

  // As the system's network's.
  task<io::outcome<stream_type>> connect(io::ipv6_endpoint to, io::cancel_token stop = {}) {
    auto made = co_await below::connect(to, stop);
    if (!made)
      co_return std::unexpected(made.error());
    co_return stream_type(std::move(*made));
  }
  // As the system's network's, for all cores that listen there (the top of this file). With port
  // 0 the first call of each core is one port, the second another. A port that cannot be opened
  // fails on every core that asks for it; who asks again tries it anew. Throws: as the system's;
  // out_of_space (no_buffer_space) without memory.
  listener_type listen(const io::ipv6_endpoint& at) {
    if (all_ == nullptr)
      return listener_type(below::listen(at));
    const bool free = at.port() == 0;
    not_the_first_ = false;
    auto& there = all_->listen(index_, at, free ? free_ports_ : 0, &not_the_first_);
    try {
      auto& mine = doors_.emplace_back(this->loop(), *all_, there, index_);
      free_ports_ += free ? 1 : 0; // one that failed is none: the next call is for the same port
      return listener_type(*this, mine);
    } catch (const std::bad_alloc&) {
      all_->leave(index_, there);
      raise<out_of_space>(errc::no_buffer_space);
    }
  }
  // As the system's network's, and for all cores: one that asks after another has heard of it, or
  // after core().end_all(), learns it at once.
  task<bool> ctrl_c(io::cancel_token stop = {})
    requires requires(below& net) { net.ctrl_c(stop); }
  {
    if (all_ != nullptr && all_->ending())
      co_return true;
    if (ending_.requested())
      co_return true;
    bool heard = false;
    {
      io::linked_cancel_source either(stop);
      const forward too(ending_.token(), either.source());
      heard = co_await below::ctrl_c(either.token());
    }
    if (heard) {
      by_key_ = true;
      if (all_ != nullptr)
        all_->key_pressed();
      core().end_all();
    }
    co_return heard || ending_.requested();
  }

  // The source of events that the loop polls and waits on.
  bool poll() noexcept {
    bool progress = below::poll();
    if (all_ != nullptr)
      progress |= look();
    return progress;
  }
  void wait(time::instant deadline) noexcept {
    if (all_ == nullptr)
      return below::wait(deadline);
    if (!may_sleep())
      return;
    all_->dealt(index_).idle(true);
    below::wait(deadline);
    all_->dealt(index_).idle(false);
    awake();
  }

  // --- the parts of poll() and wait(), for a simulation with all cores on one loop

  // What came from the others.
  bool look() noexcept {
    bool progress = false;
    if (all_->ending() && !ending_.requested()) {
      ending_.request_cancel();
      progress = true;
    }
    for (auto it = doors_.begin(); it != doors_.end();) {
      if (it->gone && it->accepts == 0) {
        it = doors_.erase(it);
        continue;
      }
      progress |= it->poll();
      ++it;
    }
    return progress;
  }
  // False when there is something to look at after all.
  bool may_sleep() noexcept {
    for (auto it = doors_.begin(); it != doors_.end(); ++it) {
      if (!it->looks()) {
        it->nobody_waits();
        continue;
      }
      if (it->seat->prepare_sleep())
        continue;
      while (it != doors_.begin())
        if ((--it)->looks())
          it->seat->awake();
      return false;
    }
    return true;
  }
  void awake() noexcept {
    for (auto& one : doors_)
      if (one.looks())
        one.seat->awake();
  }

private:
  // Hands a stop on.
  struct forward : io::cancel_registration {
    forward(io::cancel_token from, io::cancel_source& to) noexcept : to_(&to) {
      from.register_callback(*this, [](io::cancel_registration* self) noexcept {
        static_cast<forward*>(self)->to_->request_cancel();
      });
    }
    io::cancel_source* to_;
  };
  // Waits for the bell as long as the network lives: it is there to wake the loop.
  static task<void> hear(on_core& me) {
    while (!me.quiet_.requested()) {
      bool heard = false;
      try {
        co_await me.all_->bell_of(me.index_).wait(static_cast<below&>(me), me.quiet_.token());
        heard = true;
      } catch (...) { // no memory for its frame
      }
      if (!heard) // the core looks for itself each millisecond until there is some
        (void)co_await me.loop().sleep_for(time::milliseconds(1), me.quiet_.token());
    }
  }
};

} // namespace vtr::net
