// A program on every core of this Linux system (decision 0289):
//
//   int main() try {
//     sync::guarded<house> home;
//     net::run_on_every_core(
//         [](auto& net, auto& home) { return answer_the_door(net, home); }, home);
//   } catch (const vtr::failure& e) { ... }
//
// examples/ticket_machine.cpp is a whole one. A web server is written the same way, with
// web::serve in the program (vtr/web/serve.hpp).
//
// What the program may be given, and what does not compile, is in vtr/net/every_core.hpp; what
// its network has beside net::system_network's calls, in vtr/net/on_core.hpp.
//
// Every core is every processor that this process may use: those of its affinity (taskset, a
// container's set), and no more than its share of time (docker --cpus, a unit's CPUQuota),
// rounded up. Each has a thread, the caller's among them, and one more only accepts connections.
// The threads are not bound to processors. With one core there is no other thread at all, and
// all is as with net::run.
#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <poll.h>
#include <span>
#include <utility>
#include <vtr/coro/task.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/error.hpp>
#include <vtr/net/every_core.hpp>
#include <vtr/net/run_cores.hpp>
#include <vtr/net/system_network.hpp>
#include <vtr/time/time.hpp>

namespace vtr::net {

namespace detail {

// An eventfd: any thread rings it, and it outlives all of them.
class counted_bell {
public:
  // Throws: out_of_space (no_descriptors, no_buffer_space).
  counted_bell();
  counted_bell(const counted_bell&) = delete;
  counted_bell& operator=(const counted_bell&) = delete;
  ~counted_bell();
  void ring() noexcept;

protected:
  int fd_;
};

// What Linux has of its own below the cores of a program (vtr/net/detail/doors.hpp).
struct linux_cores {
  using network = system_network;
  static constexpr io::error would_wait = io::error::canceled; // which no accept gives

  // The descriptor of a connection that no ring knows yet: whoever has this one closes it.
  struct passed {
    int fd = -1;
  };
  static system_stream open(system_network& net, passed one) noexcept {
    return {net.ring(), one.fd};
  }
  static void drop(passed one) noexcept;

  using shared_socket = system_socket;
  static shared_socket bind_shared(system_network& net, const io::ipv6_endpoint& at,
                                   std::size_t /*core*/, std::size_t cores) {
    return net.bind(at,
                    cores > 1 ? system_socket::sharing::with_cores : system_socket::sharing::alone);
  }

  class door {
  public:
    // Throws: as system_network::listen.
    explicit door(const io::ipv6_endpoint& at);
    door(const door&) = delete;
    door& operator=(const door&) = delete;
    ~door() { close(); }
    std::expected<passed, io::error> accept() noexcept;
    [[nodiscard]] io::ipv6_endpoint local_endpoint() const noexcept;
    void close() noexcept;

  private:
    friend struct linux_cores;
    int fd_; // -1 once closed
  };

  class bell : public counted_bell {
    friend struct linux_cores;
  };
  class ear {
  public:
    ear(system_network& net, bell& hears) noexcept : net_(net), bell_(hears) {}
    task<void> wait(io::cancel_token stop);

  private:
    system_network& net_;
    bell& bell_;
  };
  using watched = ::pollfd;
  struct sleep : counted_bell {
    void wait(std::span<door* const> doors, std::span<watched> room,
              std::optional<time::duration> most) noexcept;
  };

  static time::instant now() noexcept { return uring::monotonic_clock().now(); }
  static void tell_still_runs(std::size_t core) noexcept;
  static void tell_dropped(std::uint64_t count, const io::ipv6_endpoint& at) noexcept;
};

// run_on_threads (vtr/net/run_cores.hpp), with std::thread.
void run_threads(doors<linux_cores>& all, core_body body, void* with);

} // namespace detail

// The network of each core.
using core_network = on_core<detail::linux_cores>;

// How many cores run_on_every_core takes now; 1 at least.
[[nodiscard]] std::size_t usable_cores() noexcept;

// See the top of this file; on `cores.cores` at most. Throws: what the program throws on the core
// where it throws first, and what one_each's constructors do; as system_network's constructor;
// out_of_space when there is no thread, descriptor or memory for another core; invalid_argument
// for at_most{0}.
template <class Program, class... Args>
void run_on_every_core(at_most cores, const Program& program, Args&&... args) {
  detail::run_cores<detail::linux_cores>(cores, usable_cores(), &detail::run_threads, program,
                                         std::forward<Args>(args)...);
}
// The same on every core.
template <class Program, class... Args>
  requires(!std::same_as<Program, at_most>)
void run_on_every_core(const Program& program, Args&&... args) {
  run_on_every_core(at_most{SIZE_MAX}, program, std::forward<Args>(args)...);
}

} // namespace vtr::net
