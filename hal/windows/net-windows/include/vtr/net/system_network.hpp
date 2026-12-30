// The network of this Windows system as one object (decision 0261, A), and the program that
// runs on it:
//
//   int main() try {
//     net::run([&](auto& net) { return show_trains(net, "Utrecht"); });
//   } catch (const vtr::failure& e) { // no sockets here, or what show_trains throws
//     std::fprintf(stderr, "%s\n", e.what());
//     return 1;
//   }
//
// It is a net::network (vtr/net/network.hpp), whose calls are described there, over a
// completion port. It also has what an operating system knows: the authorities that it
// trusts, and the time. net-linux has a header of the same path and names; in CMake the
// component `net-system` is the one of the two for the system that is built for.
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
#include <vtr/crypto/cpu_features.hpp>
#include <vtr/dns/system_resolver.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/iocp/doorbell.hpp>
#include <vtr/iocp/net.hpp>
#include <vtr/iocp/port.hpp>
#include <vtr/net/free_port.hpp>
#include <vtr/net/network.hpp>
#include <vtr/net/run.hpp>
#include <vtr/net/secret_file.hpp>
#include <vtr/net/system_neighborhood.hpp>
#include <vtr/random/system.hpp>
#include <vtr/time/time.hpp>
#include <vtr/x509/system_anchors.hpp>

namespace vtr::net {

// Why a Windows system gives no sockets, each an io_failure.
enum class system_error : std::uint8_t {
  replaced, // another program's layer stands in the place of Windows' own sockets
  refused,  // Windows gives no completion port, timer or socket
};

constexpr error_list<system_error, 2> errors_of(system_error) noexcept {
  using enum system_error;
  return {"network",
          {{replaced, "no sockets: another program on this computer has put itself in the place of "
                      "Windows' own (a \"layered service provider\", as old filters and VPNs "
                      "install)"},
           {refused, "no sockets: Windows gives this program none"}}};
}

// The time of day as the system has it, for tls::clock_ref.
struct system_time {
  // Milliseconds since 1970 (UTC); 0 when the clock is set to a day before that.
  [[nodiscard]] std::uint64_t unix_ms() const noexcept { return unix_ns() / 1'000'000; }
  // The same in nanoseconds, which Windows tells in steps of 100.
  [[nodiscard]] std::uint64_t unix_ns() const noexcept;
};

namespace detail {
// A UDP socket at any port of `at`'s address, which nobody reads; for its number.
class held_udp_port {
public:
  explicit held_udp_port(const io::ipv6_endpoint& at) noexcept;
  held_udp_port(const held_udp_port&) = delete;
  held_udp_port& operator=(const held_udp_port&) = delete;
  ~held_udp_port();
  // 0 when Windows gave none.
  [[nodiscard]] std::uint16_t port() const noexcept { return port_; }

private:
  iocp::native_socket socket_;
  std::uint16_t port_ = 0;
};
// listen_at_free_port for a listener that `listen(at)` opens.
template <class Listen>
auto listen_beside_udp(const io::ipv6_endpoint& at, Listen listen) {
  return listen_at_free_port(
      at, [](const io::ipv6_endpoint& there) { return held_udp_port(there); }, listen);
}
} // namespace detail

// A Windows system's network. It belongs to the thread that made it, does not move, and
// outlives what is made from it. A machine without IPv6 reaches IPv4 addresses with connect;
// its listeners and UDP sockets are IPv6 ones, and throw there.
class system_network {
public:
  using endpoint_type = io::ipv6_endpoint;
  using stream_type = iocp::tcp6_stream;
  using listener_type = iocp::tcp6_listener;
  using socket_type = iocp::udp6_socket;
  using resolver_type = dns::system_resolver;

  // Throws: io_failure (system_error: replaced, refused).
  system_network();
  // First lets coroutines that nobody counts (vtr::start_detached) end, whose operation is over
  // or whose stream is closed, for a second at most. One that still waits then, for a time or on
  // an open stream or socket, is a panic. It must not start another operation when one has ended.
  ~system_network();
  system_network(const system_network&) = delete;
  system_network& operator=(const system_network&) = delete;

  [[nodiscard]] exec::executor& loop() noexcept { return loop_; }
  // As iocp::connect; an IPv6 address on a machine that has none is network_unreachable.
  // Windows goes on asking where it is refused, so connection_refused takes two seconds.
  task<io::outcome<stream_type>> connect(io::ipv6_endpoint to, io::cancel_token stop = {});
  // As iocp::tcp6_listener::listen. On an address that others can reach, Windows' firewall
  // may ask the person at the screen whether they may. Its queue is the longest that Windows
  // allows: 65,535 connections may wait for an accept. At port 0 the number is free for UDP too
  // (vtr/net/free_port.hpp).
  listener_type listen(const io::ipv6_endpoint& at) {
    constexpr int longest = 65'535;
    return detail::listen_beside_udp(at, [this](const io::ipv6_endpoint& there) {
      return listener_type::listen(port_, there, longest, {.nodelay = true});
    });
  }
  // Why an accept found no room, for a person. Windows has no limit on a program's sockets.
  [[nodiscard]] static std::string_view why_full(io::error, std::span<char>) noexcept {
    return "Windows has no memory for another one";
  }
  // As iocp::udp6_socket::bind.
  socket_type bind(const io::ipv6_endpoint& at) { return socket_type::bind(port_, at); }
  // For a server that has one socket for all its clients: asks Windows to hold `bytes` of the
  // datagrams that come while the program is busy; a new socket holds 64 KiB. Empty, or in
  // `room` a line for a person when it holds fewer. Windows has no setting that forbids it.
  [[nodiscard]] static std::string_view hold_datagrams(const socket_type& on, std::size_t bytes,
                                                       std::span<char> room) noexcept;
  [[nodiscard]] random::system_source& entropy() noexcept { return chance_; }
  // Throws: as dns::system_resolver's constructor (settings or a file that cannot be read).
  [[nodiscard]] resolver_type resolver() { return resolver_type(port_, loop_, chance_); }
  // The links on which neighbors are, for net::machine_name (vtr/net/system_neighborhood.hpp).
  // Windows' firewall may ask the person at the screen when one of its sockets is made.
  [[nodiscard]] system_neighborhood neighborhood(const link_choice& which = {}) {
    return {port_, loop_, which};
  }

  // The authorities that this system trusts, read anew by each call, which blocks for some
  // milliseconds. Throws: as x509::system_anchors (no list).
  [[nodiscard]] static x509::certificate_list authorities() { return x509::system_anchors(); }
  [[nodiscard]] system_time& wall_clock() noexcept { return time_; }
  // The processor's instructions for AES-GCM, which TLS and QUIC have to be told of: without them
  // they run portable code, some thirty times slower. The first call asks the processor, which a
  // virtual machine pays for dearly; the others read what is kept, so it may be called for each
  // connection.
  [[nodiscard]] static crypto::cpu_features crypto_features() noexcept;

  // Waits for the person at the console to end the program, with Ctrl-C or Ctrl-Break: true
  // then, false once `stop` is. While a call waits, the first one does nothing else, and the
  // next one ends the program at once, as every one does when no call waits. Closing the window
  // ends it too. Throws: as iocp::doorbell::open.
  task<bool> ctrl_c(io::cancel_token stop = {});
  // Prints a line for that person, on the standard output. While they mark text in the console's
  // window, Windows holds the program up here.
  void tell(std::string_view line) noexcept;

  // The first bytes of the file `path` (UTF-8), which has a secret of the program's, into `out`;
  // nothing when there is no such file. For a small one when the program starts: it blocks.
  // `mend` has two lines for the command prompt where they help, with the file's whole path and
  // this user's name. Throws: io_failure (secret_file_error::cannot_read, no_file);
  // std::bad_alloc.
  [[nodiscard]] static std::optional<secret_file> read_secret(std::string_view path,
                                                              std::span<std::byte> out);
  // Writes the file, for this user, the system and the administrators to read. After a failure
  // or a power cut it is the old one or the new one, whole. Throws: io_failure
  // (secret_file_error::cannot_write).
  static void write_secret(std::string_view path, std::span<const std::byte> bytes);
  // When `path` is a link, the file that it leads to is written, and the link stays. A program
  // that is killed meanwhile leaves its part beside the file, `path` with sixteen digits and
  // ".new" behind it: nobody uses it again, and a write that comes a minute later removes it.
  //
  // While it lives, whoever else asks for the lock of this file gets none: another program, or
  // another thread or call of this one. So nobody writes between a look at the file and a write.
  class secret_lock {
  public:
    secret_lock(secret_lock&& other) noexcept : held_(std::exchange(other.held_, nullptr)) {}
    secret_lock& operator=(secret_lock&&) = delete;
    ~secret_lock();

  private:
    friend class system_network;
    // The lock of the library `secrets`, whose names a program that keeps none does not get here.
    struct held;
    explicit secret_lock(held* lock) noexcept : held_(lock) {}
    held* held_; // its own; null when there is none
  };
  // Does not wait: nothing when somebody has it. Where there can be no lock, as in a folder where
  // this program may make no file, everybody gets one that keeps nobody out. One lock serves a
  // whole folder, for programs with the library `secrets` too. It is a file there, hidden and
  // empty, `.vtr-secrets-lock`, which stays. Throws: std::bad_alloc.
  [[nodiscard]] static std::optional<secret_lock> lock_secret(std::string_view path);

  // The completion port below, for what this object has no call for: a file, another socket.
  [[nodiscard]] iocp::port& port() noexcept { return port_; }

  // The source of events that the loop polls and waits on.
  bool poll() noexcept { return port_.poll(); }
  void wait(time::instant deadline) noexcept { port_.wait(deadline); }
  // For sync::mailbox and sync::workers. Throws: as the port's own.
  friend iocp::doorbell doorbell_for(system_network& net) { return doorbell_for(net.port_); }

private:
  iocp::monotonic_clock clock_;
  exec::executor loop_{clock_};
  iocp::port port_; // after the loop, so that it goes before: it resumes who still waits on it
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
