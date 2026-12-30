// A program on every core of this Windows system (decision 0289):
//
//   int main() try {
//     sync::guarded<house> home;
//     net::run_on_every_core(
//         [](auto& net, auto& home) { return answer_the_door(net, home); }, home);
//   } catch (const vtr::failure& e) { ... }
//
// It is the call of net-linux, whose examples/ticket_machine.cpp is a whole program, for here
// too. A web server is written the same way, with web::serve in the program
// (vtr/web/serve.hpp).
//
// What the program may be given, and what does not compile, is in vtr/net/every_core.hpp; what
// its network has beside net::system_network's calls, in vtr/net/on_core.hpp.
//
// Every core is every processor that this process may use: those of its affinity (`start
// /affinity`, a job's), or of its CPU sets, and no more than the share of time that a job
// leaves it, rounded up. Each has a thread, the caller's among them, and one more only accepts
// connections. The threads are not bound to processors. With one core there is no other thread
// at all, and all is as with net::run.
#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <utility>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/error.hpp>
#include <vtr/iocp/doorbell.hpp>
#include <vtr/iocp/port.hpp>
#include <vtr/iocp/unattached.hpp>
#include <vtr/net/cores_socket.hpp>
#include <vtr/net/every_core.hpp>
#include <vtr/net/run_cores.hpp>
#include <vtr/net/system_network.hpp>
#include <vtr/time/time.hpp>

namespace vtr::net {

namespace detail {

// What Windows has of its own below the cores of a program (vtr/net/detail/doors.hpp).
struct windows_cores {
  using network = system_network;
  static constexpr io::error would_wait = iocp::unattached_listener::nobody;

  // The socket of a connection that no port knows yet: whoever has this one closes it.
  struct passed {
    iocp::native_socket socket = iocp::no_socket;
  };
  // Closed already when Windows does not attach it: its first read throws `closed`.
  static system_network::stream_type open(system_network& net, passed one) noexcept;
  static void drop(passed one) noexcept { iocp::discard(one.socket); }

  using shared_socket = cores_socket;
  static shared_socket bind_shared(system_network& net, const io::ipv6_endpoint& at,
                                   std::size_t core, std::size_t cores) {
    return {net.port(), net.loop(), at, core, cores};
  }

  class door {
  public:
    // Throws: as system_network::listen.
    explicit door(const io::ipv6_endpoint& at)
        : listener_(listen_beside_udp(at, [](const io::ipv6_endpoint& there) {
            return iocp::unattached_listener(there, 65'535, {.nodelay = true});
          })) {}
    std::expected<passed, io::error> accept() noexcept;
    [[nodiscard]] io::ipv6_endpoint local_endpoint() const noexcept {
      return listener_.local_endpoint();
    }
    void close() noexcept { listener_.close(); }

  private:
    friend struct windows_cores;
    iocp::unattached_listener listener_;
    bool announced_ = false; // whether it sets the keeper's event
  };

  using bell = iocp::ringer;
  class ear {
  public:
    ear(system_network& net, bell& hears) : bell_(iocp::doorbell::open(net.port(), hears)) {}
    iocp::doorbell::wait_awaiter wait(io::cancel_token stop) noexcept { return bell_.wait(stop); }

  private:
    iocp::doorbell bell_;
  };
  struct watched {};
  // One event for all doors and the rings: whoever is woken looks at everything.
  class sleep {
  public:
    // Throws: io_failure or out_of_space when Windows refuses the event.
    sleep();
    sleep(const sleep&) = delete;
    sleep& operator=(const sleep&) = delete;
    ~sleep();
    void ring() noexcept;
    void wait(std::span<door* const> doors, std::span<watched> room,
              std::optional<time::duration> most) noexcept;

  private:
    void* event_; // auto-reset
    // Ends the waits that are to end by themselves, to the half millisecond. Null before Windows
    // 10 1803, which has none so fine: they end with the clock's tick then, each 15.6 ms.
    void* timer_;
  };

  static time::instant now() noexcept { return iocp::monotonic_clock().now(); }
  static void tell_still_runs(std::size_t core) noexcept;
  static void tell_dropped(std::uint64_t count, const io::ipv6_endpoint& at) noexcept;
};

// run_on_threads (vtr/net/run_cores.hpp), with std::thread.
void run_threads(doors<windows_cores>& all, core_body body, void* with);

// How many cores a program has, of `allowed` processors, on a computer with `all` of them, when
// a job gives it `share` ten-thousandths of the computer's time; 10,000 is all of it.
constexpr std::size_t cores_of(std::size_t allowed, std::size_t all, std::uint32_t share) noexcept {
  constexpr std::size_t whole = 10'000;
  const std::size_t paid = (all * share + whole - 1) / whole;
  const std::size_t least = allowed < paid ? allowed : paid;
  return least != 0 ? least : 1;
}

} // namespace detail

// The network of each core.
using core_network = on_core<detail::windows_cores>;

// How many cores run_on_every_core takes now; 1 at least. On a computer with more than 64
// processors Windows puts them into groups: from Windows 11 and Server 2022 on a program that
// nobody has restricted has all of them, before that those of its own group.
[[nodiscard]] std::size_t usable_cores() noexcept;

// See the top of this file; on `cores.cores` at most. Throws: what the program throws on the core
// where it throws first, and what one_each's constructors do; as system_network's constructor;
// out_of_space when there is no thread, handle or memory for another core; invalid_argument for
// at_most{0}.
template <class Program, class... Args>
void run_on_every_core(at_most cores, const Program& program, Args&&... args) {
  detail::run_cores<detail::windows_cores>(cores, usable_cores(), &detail::run_threads, program,
                                           std::forward<Args>(args)...);
}
// The same on every core.
template <class Program, class... Args>
  requires(!std::same_as<Program, at_most>)
void run_on_every_core(const Program& program, Args&&... args) {
  run_on_every_core(at_most{SIZE_MAX}, program, std::forward<Args>(args)...);
}

} // namespace vtr::net
