// Every core of a made-up machine, for a test of a program that is written for
// net::run_on_every_core (decision 0289):
//
//   net::testing::made_up_network net;
//   net::testing::made_up_cores cores(net, 4);
//   cores.stands_still(2, 100_ms);              // it computes, from the first moment on
//   cores.run([](auto& net, auto& home) { return answer_the_door(net, home); }, home);
//
// The program is given what net::run_on_every_core gives it, and the connections are dealt out by
// the same code. But there is one thread: the cores take turns on the network's loop, in one
// order, and in the network's time. So a run is the same each time, and two cores are never at the
// same object at the same moment: a race between them does not show here. What each core has of its
// own (net::one_each) ends when the programs of all have ended.
#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <exception>
#include <expected>
#include <functional>
#include <list>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>
#include <vtr/coro/task.hpp>
#include <vtr/crypto/cpu_features.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/error.hpp>
#include <vtr/net/every_core.hpp>
#include <vtr/net/network.hpp>
#include <vtr/net/run_cores.hpp>
#include <vtr/net/testing/made_up_network.hpp>
#include <vtr/net/testing/made_up_shared_socket.hpp>
#include <vtr/sync/sync.hpp>
#include <vtr/time/time.hpp>

namespace vtr::net::testing {

namespace detail {

// One core's view of the machine's network: the same calls.
class made_up_core {
public:
  using endpoint_type = made_up_network::endpoint_type;
  using stream_type = made_up_network::stream_type;
  using listener_type = made_up_network::listener_type;
  using socket_type = made_up_network::socket_type;
  using resolver_type = made_up_network::resolver_type;

  explicit made_up_core(made_up_network& machine) noexcept : machine_(&machine) {}
  [[nodiscard]] exec::executor& loop() noexcept { return machine_->loop(); }
  task<io::outcome<made_up_stream>> connect(io::ipv6_endpoint to, io::cancel_token stop = {}) {
    return machine_->connect(to, stop);
  }
  made_up_listener listen(const io::ipv6_endpoint& at) { return machine_->listen(at); }
  made_up_socket bind(const io::ipv6_endpoint& at) { return machine_->bind(at); }
  [[nodiscard]] static std::string_view hold_datagrams(const made_up_socket& on, std::size_t bytes,
                                                       std::span<char> room) noexcept {
    return made_up_network::hold_datagrams(on, bytes, room);
  }
  [[nodiscard]] made_up_chance& entropy() noexcept { return machine_->entropy(); }
  [[nodiscard]] made_up_resolver resolver() noexcept { return machine_->resolver(); }
  [[nodiscard]] made_up_neighborhood neighborhood(const link_choice& which = {}) noexcept {
    return machine_->neighborhood(which);
  }
  [[nodiscard]] x509::certificate_list authorities() { return machine_->authorities(); }
  [[nodiscard]] made_up_time& wall_clock() noexcept { return machine_->wall_clock(); }
  [[nodiscard]] crypto::cpu_features crypto_features() const noexcept {
    return machine_->crypto_features();
  }
  task<bool> ctrl_c(io::cancel_token stop = {}) { return machine_->ctrl_c(stop); }
  void tell(std::string_view line) noexcept { machine_->tell(line); }
  [[nodiscard]] std::optional<secret_file> read_secret(std::string_view path,
                                                       std::span<std::byte> out) {
    return machine_->read_secret(path, out);
  }
  void write_secret(std::string_view path, std::span<const std::byte> bytes) {
    machine_->write_secret(path, bytes);
  }
  using secret_lock = made_up_network::secret_lock;
  [[nodiscard]] static std::optional<secret_lock> lock_secret(std::string_view path) noexcept {
    return made_up_network::lock_secret(path);
  }
  bool poll() noexcept { return machine_->poll(); }
  void wait(time::instant deadline) noexcept { machine_->wait(deadline); }
  // For a sync::mailbox of the core, to which the others send.
  friend sim::doorbell doorbell_for(made_up_core& net) { return doorbell_for(*net.machine_); }

private:
  made_up_network* machine_;
};

// The made-up system below the cores (vtr/net/detail/doors.hpp). One machine at a time.
struct made_up_system {
  using network = made_up_core;
  static inline made_up_network* machine = nullptr;
  // Accepts that fail next, in all doors together.
  static inline std::deque<io::error> failures;
  static constexpr io::error would_wait = io::error::canceled; // which no accept gives

  // A connection between the door and its core, which copies this.
  struct passed {
    made_up_stream* stream = nullptr; // its own
  };
  static made_up_stream open(made_up_core& /*net*/, passed thing) {
    made_up_stream it = std::move(*thing.stream);
    delete thing.stream;
    return it;
  }
  using shared_socket = made_up_shared_socket;
  static shared_socket bind_shared(made_up_core& /*net*/, const io::ipv6_endpoint& at,
                                   std::size_t /*core*/, std::size_t /*cores*/) {
    return {*machine, at};
  }
  static void drop(passed thing) noexcept {
    thing.stream->abort();
    delete thing.stream;
  }

  class door {
  public:
    explicit door(const io::ipv6_endpoint& at)
        : listener_(machine->listen(at)), at_(listener_.local_endpoint()), takes_(take(*this)) {
      takes_.handle().resume();
    }
    door(const door&) = delete;
    door& operator=(const door&) = delete;
    ~door() { close(); }
    std::expected<passed, io::error> accept() noexcept {
      if (!failures.empty() && !there_.empty()) {
        const io::error why = failures.front();
        failures.pop_front();
        return std::unexpected(why);
      }
      if (there_.empty())
        return std::unexpected(would_wait);
      const passed next = there_.front();
      there_.pop_front();
      return next;
    }
    [[nodiscard]] io::ipv6_endpoint local_endpoint() const noexcept { return at_; }
    [[nodiscard]] bool somebody() const noexcept { return !there_.empty(); }
    void close() noexcept {
      listener_.close(); // which ends `takes_`, at the loop's next turn at the latest
      for (const passed one : std::exchange(there_, {}))
        drop(one);
    }
    [[nodiscard]] bool quiet() const noexcept { return takes_.done(); }

  private:
    static task<void> take(door& me) {
      for (;;) {
        auto got = co_await me.listener_.accept();
        if (!got)
          co_return;
        me.there_.push_back({new made_up_stream(std::move(*got))});
      }
    }
    made_up_listener listener_;
    io::ipv6_endpoint at_;
    std::deque<passed> there_;
    task<void> takes_;
  };

  // The loop looks at every core in each of its turns.
  struct bell {
    void ring() noexcept {}
  };
  struct ear {
    ear(made_up_core& on, bell&) noexcept : net(on) {}
    task<void> wait(io::cancel_token stop) {
      sync::event never(net.loop());
      (void)co_await never.wait(stop);
    }
    made_up_core& net;
  };
  struct watched {};
  struct sleep {
    void ring() noexcept { rung = true; }
    void wait(std::span<door* const>, std::span<watched>, std::optional<time::duration>) noexcept {}
    static inline bool rung = false;
  };
  static time::instant now() noexcept { return machine->loop().now(); }
  static void tell_still_runs(std::size_t core) noexcept {
    machine->tell("still runs: core " + std::to_string(core));
  }
  static void tell_dropped(std::uint64_t count, const io::ipv6_endpoint& at) noexcept {
    machine->tell("closed unanswered: " + std::to_string(count) + " at port " +
                  std::to_string(at.port()));
  }
};

} // namespace detail

// The network that the program is given in made_up_cores::run.
using made_up_core_network = on_core<detail::made_up_system>;

// See the top of this file. It ends before its network.
class made_up_cores {
  using system = detail::made_up_system;
  using shared = net::detail::doors<system>;

public:
  made_up_cores(made_up_network& machine, std::size_t cores) : machine_(&machine), of_(cores) {
    system::failures.clear(); // of a test before
    detail::made_up_udp_ports::hash = {};
    detail::made_up_udp_ports::shown.clear();
  }
  made_up_cores(const made_up_cores&) = delete;
  made_up_cores& operator=(const made_up_cores&) = delete;

  // From now on this core computes for so long, and takes nothing that it is given meanwhile. The
  // tasks that it has go on.
  void stands_still(std::size_t core, time::duration so_long) {
    of_.at(core).still_until = machine_->loop().now() + so_long;
  }
  // The core's program begins only after that time.
  void starts_late(std::size_t core, time::duration after) { of_.at(core).starts_after = after; }
  // Which core hears a sender at a UDP port of all: the one with the number hash % cores, in the
  // order in which they bound. Without this the hash is the sender's port.
  static void udp_hash(std::function<std::size_t(const io::ipv6_endpoint&)> hash) {
    detail::made_up_udp_ports::hash = std::move(hash);
  }
  // From now on what comes there from a port of this machine shows another one, as when a router
  // forgets which one it had given; what goes to the old one is lost.
  static void udp_port_changes(std::uint16_t from, std::uint16_t to) {
    detail::made_up_udp_ports::shown[from] = to;
  }
  // The next accept fails so, for all that a program can see.
  void next_accept_fails(io::error why) { system::failures.push_back(why); }

  // As net::run_on_every_core, on this network. Throws: as that.
  template <class Program, class... Args>
  void run(const Program& program, Args&&... args) {
    net::detail::check_program<made_up_core_network, Program, Args&&...>();
    std::tuple<net::detail::lent<Args>...> given{std::forward<Args>(args)...};
    using network = net::detail::network_of_core<system, Args...>;
    using own_type = net::detail::given_here<network, net::detail::lent<Args>...>;
    system::machine = machine_;
    shared all(of_.size());
    std::list<network> nets;
    std::list<std::optional<own_type>> owns;
    std::vector<task<void>> programs;
    for (std::size_t i = 0; i < of_.size(); ++i) {
      network& net = nets.emplace_back(&all, i, *machine_);
      programs.push_back(one(all, i, net, owns.emplace_back(), of_[i], program, given));
    }
    turns<network> each{this, &all, &nets, {}};
    for (auto& program_of : programs)
      program_of.handle().resume();
    exec::executor& loop = machine_->loop();
    exec::event_loop(
        loop,
        [&] {
          for (const auto& program_of : programs)
            if (!program_of.done())
              return false;
          return loop.stats().live_tasks == 0;
        },
        *machine_, each);
    owns.clear();
    nets.clear();
    all.close_all();
    exec::event_loop(loop, [&] { return !loop.has_ready(); }, *machine_);
    detail::made_up_udp_ports::all.clear();
    all.rethrow();
  }

private:
  struct core_state {
    time::instant still_until{};
    time::duration starts_after{};
  };
  // What the threads of the cores and of the keeper do, one after the other.
  template <class Network>
  struct turns {
    made_up_cores* of;
    shared* all;
    std::list<Network>* nets;
    std::optional<time::instant> due; // the keeper's next look

    bool poll() noexcept {
      bool progress = false;
      const time::instant now = system::now();
      std::size_t i = 0;
      for (Network& net : *nets) {
        const std::size_t core = i++;
        all->dealt(core).idle(false);
        if (now < of->of_[core].still_until)
          continue;
        net.awake();
        const bool found = net.look();
        progress |= found;
        if (!found && net.may_sleep())
          all->dealt(core).idle(true);
      }
      if (std::exchange(system::sleep::rung, false) || (due && now >= *due) || somebody_there()) {
        const auto again = all->round();
        due.reset();
        if (again)
          due = now + *again;
        progress = true;
      }
      return progress;
    }
    [[nodiscard]] time::instant next_deadline() const noexcept {
      time::instant first = due.value_or(time::instant::max());
      for (const core_state& core : of->of_)
        if (system::now() < core.still_until && core.still_until < first)
          first = core.still_until;
      return first;
    }
    [[nodiscard]] bool somebody_there() const noexcept {
      for (const auto* door : all->asked())
        if (door->somebody())
          return true;
      return false;
    }
  };

  template <class Network, class Own, class Program, class... Kept>
  static task<void> one(shared& all, std::size_t index, Network& net, std::optional<Own>& own,
                        const core_state& how, const Program& program, std::tuple<Kept...>& given) {
    if (how.starts_after != time::duration::zero())
      (void)co_await net.loop().sleep_for(how.starts_after);
    try {
      own.emplace(net, given);
      co_await own->start(net, program);
    } catch (...) {
      all.failed(std::current_exception());
    }
    all.finished(index);
  }

  made_up_network* machine_;
  std::vector<core_state> of_;
};

} // namespace vtr::net::testing
