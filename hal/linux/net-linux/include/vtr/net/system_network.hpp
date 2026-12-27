// The network of this Linux system as one object (decision 0261, A), and the program that
// runs on it:
//
//   int main() try {
//     net::run([&](auto& net) { return show_trains(net, "Utrecht"); });
//   } catch (const vtr::failure& e) { // no sockets here, or what show_trains throws
//     std::fprintf(stderr, "%s\n", e.what());
//     return 1;
//   }
//
// It is a net::network (vtr/net/network.hpp), whose calls are described there, over io_uring.
// It also has what an operating system knows: the authorities that it trusts, and the time.
#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/dns/system_resolver.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/net/network.hpp>
#include <vtr/net/run.hpp>
#include <vtr/net/secret_file.hpp>
#include <vtr/net/system_neighborhood.hpp>
#include <vtr/random/system.hpp>
#include <vtr/time/time.hpp>
#include <vtr/uring/net6.hpp>
#include <vtr/uring/ring.hpp>
#include <vtr/x509/system_anchors.hpp>

namespace vtr::net {

// Why a Linux system gives no sockets through io_uring. `too_old` and `left_out` are an
// io_failure, as is `forbidden`; `no_memory` is out_of_space.
enum class system_error : std::uint8_t {
  left_out,  // the kernel has no io_uring at all
  too_old,   // it has one from before Linux 5.11, or without an operation that is needed
  forbidden, // it has one, and this process may not use it
  no_memory, // it has one, and no memory or descriptor for another ring
};

constexpr error_list<system_error, 4> errors_of(system_error) noexcept {
  using enum system_error;
  return {"network",
          {{left_out, "no sockets: this system's kernel has no io_uring (Linux 5.1 brought it)"},
           {too_old, "no sockets: this system's kernel is too old (they need Linux 5.11)"},
           {forbidden, "no sockets: io_uring is forbidden here, by a container's rules or by the "
                       "setting kernel.io_uring_disabled"},
           {no_memory, "no sockets: there is no memory or descriptor left for io_uring"}}};
}

// The time of day as the system has it, for tls::clock_ref.
struct system_time {
  // Milliseconds since 1970 (UTC).
  [[nodiscard]] std::uint64_t unix_ms() const noexcept;
};

// A Linux system's network. It belongs to the thread that made it, does not move, and
// outlives what is made from it. A machine without IPv6 reaches IPv4 addresses with connect;
// its listeners and UDP sockets are IPv6 ones, and throw there.
class system_network {
public:
  using endpoint_type = io::ipv6_endpoint;
  using stream_type = uring::tcp6_stream;
  using listener_type = uring::tcp6_listener;
  using socket_type = uring::udp6_socket;
  using resolver_type = dns::system_resolver;

  // Throws: io_failure (left_out, too_old, forbidden) and out_of_space (no_memory), all
  // system_error.
  system_network();
  // First lets coroutines that nobody counts (vtr::start_detached) end, whose operation is over
  // or whose stream is closed, for a second at most. One that still waits then, for a time or on
  // an open stream or socket, is a panic. It must not start another operation when one has ended.
  ~system_network();
  system_network(const system_network&) = delete;
  system_network& operator=(const system_network&) = delete;

  [[nodiscard]] exec::executor& loop() noexcept { return loop_; }
  // As uring::connect; an IPv6 address on a machine that has none is network_unreachable.
  task<io::outcome<stream_type>> connect(io::ipv6_endpoint to, io::cancel_token stop = {});
  // As uring::tcp6_listener::listen.
  listener_type listen(const io::ipv6_endpoint& at) {
    return listener_type::listen(ring_, at, 128, {.nodelay = true});
  }
  // As uring::udp6_socket::bind.
  socket_type bind(const io::ipv6_endpoint& at) { return socket_type::bind(ring_, at); }
  [[nodiscard]] random::system_source& entropy() noexcept { return chance_; }
  // Throws: as dns::system_resolver's constructor (a file that cannot be read).
  [[nodiscard]] resolver_type resolver() { return resolver_type(ring_, loop_, chance_); }
  // The links on which neighbors are, for net::machine_name (vtr/net/system_neighborhood.hpp).
  [[nodiscard]] system_neighborhood neighborhood(const link_choice& which = {}) {
    return {ring_, loop_, which};
  }

  // The authorities that this system trusts, read anew by each call, which blocks for a
  // millisecond or two. Throws: as x509::system_anchors (no list).
  [[nodiscard]] static x509::certificate_list authorities() { return x509::system_anchors(); }
  [[nodiscard]] system_time& wall_clock() noexcept { return time_; }

  // Waits for the person at the console to end the program, with Ctrl-C or `kill`: true then,
  // false once `stop` is. While a call waits, the first such signal does nothing else, and the
  // next one ends the program at once, as every one does when no call waits. A signal that is
  // ignored (nohup) or that the program handles itself stays so, and is not heard here. Throws:
  // out_of_space (no_descriptors, no_buffer_space).
  task<bool> ctrl_c(io::cancel_token stop = {});
  // Prints a line for that person, on the standard output. It is lost when nobody reads there
  // and the pipe is full.
  void tell(std::string_view line) noexcept;

  // The first bytes of the file `path`, which has a secret of the program's, into `out`; nothing
  // when there is no such file. For a small one when the program starts: it blocks. Throws:
  // io_failure (secret_file_error::cannot_read).
  [[nodiscard]] static std::optional<secret_file> read_secret(std::string_view path,
                                                              std::span<std::byte> out);
  // Writes the file, for this user alone to read. After a failure or a power cut it is the old
  // one or the new one, whole. Throws: io_failure (secret_file_error::cannot_write).
  static void write_secret(std::string_view path, std::span<const std::byte> bytes);
  // A program that is killed meanwhile leaves its part beside the file, `path` with sixteen
  // digits and ".new" behind it: nobody uses it again, and it may be removed.
  //
  // While it lives, whoever else asks for the lock of this file gets none: another program, or
  // another thread or call of this one. So nobody writes between a look at the file and a write.
  class secret_lock {
  public:
    secret_lock(secret_lock&& other) noexcept : directory_(std::exchange(other.directory_, -1)) {}
    secret_lock& operator=(secret_lock&&) = delete;
    ~secret_lock();

  private:
    friend class system_network;
    explicit secret_lock(int directory) noexcept : directory_(directory) {}
    int directory_; // of the file, locked by flock; negative when there is none
  };
  // Does not wait: nothing when somebody has it. Where the file's directory cannot be locked, as
  // on NFS, everybody gets one that keeps nobody out. One lock serves a whole directory.
  [[nodiscard]] static std::optional<secret_lock> lock_secret(std::string_view path);

  // The ring below, for what this object has no call for: a file, another socket.
  [[nodiscard]] uring::ring& ring() noexcept { return ring_; }

  // The source of events that the loop polls and waits on.
  bool poll() noexcept { return ring_.poll(); }
  void wait(time::instant deadline) noexcept { ring_.wait(deadline); }

private:
  uring::monotonic_clock clock_;
  exec::executor loop_{clock_};
  uring::ring ring_; // after the loop, so that it goes before: it resumes who still waits on it
  [[no_unique_address]] random::system_source chance_;
  [[no_unique_address]] system_time time_;
  bool has_ipv6_; // found out once, when it is made
};
static_assert(network<system_network>);

// Runs a program on this system's network: net::run (vtr/net/run.hpp) with a system_network
// that it makes. Throws: as system_network's constructor; what launch and its task throw.
template <std::invocable<system_network&> Launch>
auto run(Launch&& launch) {
  return run_on<system_network>(std::forward<Launch>(launch));
}

} // namespace vtr::net
