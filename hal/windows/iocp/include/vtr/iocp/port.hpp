// The I/O completion port backend (decision 0211): Windows' overlapped sockets under the
// async-io concepts.
//
// A port is an io::blocking_event_source: poll() takes the completions that are ready,
// wait(deadline) blocks until one arrives or the deadline passes. Every operation lives in
// the port's op_table (vtr/io/growing_op_table.hpp): its slot holds the lease and everything
// else Windows reads or writes (the OVERLAPPED, the buffer descriptors, the address) until
// the terminal completion, whatever became of the coroutine that started it. A port belongs
// to one thread and needs no executor.
//
// Windows completes an operation either inside the call that starts it or later through the
// port. Both are delivered from poll(): the first kind waits on the port's own list, so a
// coroutine never continues inside the call and a stream that is always ready does not keep
// the thread from its other work.
//
// Lifetime: before a port is destroyed, each of its sockets is closed or destroyed, or has
// no operation in flight. A coroutine that waits in connect or accept holds such a socket.
// Closing a socket cancels its operations, and destroying the port then blocks until Windows
// has finished with their buffers, and delivers their ends. A socket that is still open with
// an operation is a panic: that operation may never end. So is an operation that a coroutine
// starts then on an open socket.
//
// No Windows header is included here: Windows' types are held as sized storage, checked in
// src/native.hpp.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vtr/core/failure.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/growing_op_table.hpp>
#include <vtr/io/slot_awaiter.hpp>
#include <vtr/time/time.hpp>

namespace vtr::iocp {

// QueryPerformanceCounter as a vtr::time::clock: monotonic, in the counter's steps (100 ns
// where it runs at 10 MHz, as on most machines). Port deadlines are on this clock. It
// multiplies by a scale of 32 fractional bits, rounded down: exact where the frequency
// divides 2^32 * 1e9, else behind the exact quotient by at most 1 ns, and 1 ns more for each
// 2^32 ticks since boot (6e-12 of the time at 24 MHz). It lasts 292 years from boot.
struct monotonic_clock {
  [[nodiscard]] time::instant now() const noexcept;
};
static_assert(time::clock<monotonic_clock>);

// The io::error for a Windows error code: a Winsock code (WSAECONNRESET) or the code of the
// same failure as a completion reports it (ERROR_NETNAME_DELETED).
io::error from_win32(std::uint32_t code) noexcept;

// Windows' own number, which a failure to open, bind or set up a socket carries beside its
// errc: `why.is(iocp::windows_code{10013})`; its detail() is the number, and its domain's name
// "Windows". WSAEACCES (10013) is address_in_use here: another program has the port for itself, or
// Windows keeps it back (`netsh int ipv4 show excludedportrange protocol=udp`).
enum class windows_code : std::uint16_t {};
errc to_errc(windows_code code) noexcept;
// Says what to_errc does.
const char* describe_windows_code(std::uint16_t code) noexcept;
inline constexpr error_domain windows_domain{"Windows", &describe_windows_code};
constexpr const error_domain& domain_of(windows_code) noexcept { return windows_domain; }

// A SOCKET, and the value that is none.
using native_socket = std::uintptr_t;
inline constexpr native_socket no_socket = ~native_socket{0};

// A sockaddr_in or sockaddr_in6, as Windows takes it.
struct socket_address {
  alignas(4) std::array<std::byte, 28> bytes{};
  std::int32_t size = 0;
};
socket_address to_native(const io::ipv4_endpoint& ep) noexcept;
socket_address to_native(const io::ipv6_endpoint& ep) noexcept;
// The endpoint in a sockaddr of `E`'s family; the unspecified one for another family.
template <io::endpoint E>
E from_native(std::span<const std::byte> address) noexcept;
template <>
io::ipv4_endpoint from_native<io::ipv4_endpoint>(std::span<const std::byte> address) noexcept;
template <>
io::ipv6_endpoint from_native<io::ipv6_endpoint>(std::span<const std::byte> address) noexcept;

class port;
class socket_handle;
struct op_payload;
using op_slot = io::growing_op_slot<op_payload>;

// Per-operation state, kept in the slot so it outlives abandoned callers.
struct op_payload {
  // The socket the operation was started on, null once that socket is closed; op_next links
  // the socket's other operations. A socket that moves updates it (socket_handle).
  socket_handle* owner = nullptr;
  op_slot* op_next = nullptr;
  bool socket_closed = false; // canceled because its socket was closed: reports closed
  bool cancel_asked = false;  // canceled by its token or its awaiter's destruction
  // On the port's list of operations that ended inside the call that started them.
  bool ready = false;
  op_slot* ready_next = nullptr;
  std::int64_t ready_result = 0;
  bool shutdown_after = false;        // a send: shut the write side down once all is sent
  bool nodelay = false;               // an accept: the listener's option for the stream
  native_socket accepted = no_socket; // an accept's socket, until a stream owns it
  std::uint32_t wanted = 0;           // the bytes a transfer asked for
  // Runs at the terminal completion, before the slot completes and whether or not anyone
  // waits; returns the result to complete with. Results are a byte count, or a Windows
  // error code negated.
  std::int64_t (*on_terminal)(op_slot& s, std::int64_t result) noexcept = nullptr;
  // What Windows reads and writes until the terminal completion (src/native.hpp).
  alignas(8) std::array<std::byte, 248> native{};
};

// Counters a port keeps, for tests and benchmarks; only the port writes them.
struct port_stats {
  std::uint64_t dequeues = 0;   // GetQueuedCompletionStatusEx calls
  std::uint64_t packets = 0;    // operations' completions taken from Windows
  std::uint64_t immediate = 0;  // operations that ended inside the call that started them
  std::uint64_t cancels = 0;    // CancelIoEx calls
  std::uint64_t timer_arms = 0; // deadlines given to the timer
};

// What ends a wait at its deadline.
enum class wait_timer : std::uint8_t {
  // A high-resolution timer: about 0.5 ms late. Windows before 10 version 1803 has none,
  // and the port uses the tick there.
  high_resolution,
  // The wait's own timeout, which Windows rounds up to its clock tick, 15.6 ms unless some
  // program shortened it.
  system_tick,
};

// Another queue of completions served by the port's loop, so that one thread waits for both:
// an I/O ring's. The queue owns it, withdraws it before it dies, and is asked again only
// after it calls port::serve again. A program that uses none pays one test for null per pass.
struct packet_source {
  // At the start of a pass: hand Windows what was queued since the last one and deliver what
  // has completed. True when it delivered something. When it did not and `blocking`, the
  // port is about to sleep: ask Windows for a packet (its key this object's address) when
  // completions are still to come.
  bool (*pass)(packet_source&, bool blocking) noexcept = nullptr;
  // Its packet arrived: deliver what has completed. True when there was something.
  bool (*packet)(packet_source&) noexcept = nullptr;
  packet_source* next = nullptr; // the port's list
  bool listed = false;           // on the port's list
};

// The port. Its operation slots grow with the load; an operation that cannot get one fails
// at once with no_buffer_space (decision 0124). Code that uses one takes `port&`.
class port {
public:
  using table_type = io::growing_op_table<op_payload>;

  // Slots from the system pages (alloc::pages), or from `pages`, which outlives the port.
  // Throws: io_failure when Windows refuses the port, its timer or Winsock;
  // invalid_argument (unsupported) when a socket provider without real handles is installed
  // (a layered one: completions would be reported twice).
  port();
  explicit port(io::op_page_source pages, wait_timer timer = wait_timer::high_resolution);
  port(const port&) = delete;
  port& operator=(const port&) = delete;
  ~port();

  // blocking_event_source. wait() returns as long after `deadline` as timer() says, never
  // before it unless something completed or an earlier deadline's timer fired. With nothing
  // in flight and no deadline it blocks for good: only a doorbell being waited on
  // (vtr/iocp/doorbell.hpp) lets another thread end it.
  bool poll() noexcept;
  void wait(time::instant deadline) noexcept;
  [[nodiscard]] wait_timer timer() const noexcept {
    return timer_ != nullptr ? wait_timer::high_resolution : wait_timer::system_tick;
  }

  // Asks Windows to end the operation in `slot` early; its completion arrives later.
  void cancel(op_slot& slot) noexcept;

  table_type& table() noexcept { return table_; }
  // Fired each time a socket of the port is closed, an accept's unused one included, for a
  // wait for a free descriptor (io::accept_loop). A registration runs once; register again
  // after it fired. Not fired when opening a socket fails half way: what it gives back is
  // what it had just taken, and waking whoever tried would make it try again for good.
  [[nodiscard]] io::cancel_token descriptor_freed() noexcept { return freed_.token(); }
  // Operations Windows still holds.
  [[nodiscard]] std::size_t in_flight() const noexcept { return in_flight_; }
  [[nodiscard]] const port_stats& stats() const noexcept { return stats_; }

  // For the backend's own operations (src/): the call that started `slot` said it is under
  // way, or that it ended with `result`; a socket joins the port; a socket was closed.
  void pending() noexcept { ++in_flight_; }
  void ended(op_slot& slot, std::int64_t result) noexcept;
  [[nodiscard]] bool attach(native_socket socket) noexcept;
  void closed() noexcept;
  // The extension functions of an address family's sockets (void*: src/native.hpp).
  struct extensions {
    void* connect = nullptr;
    void* receive_message = nullptr;
  };
  [[nodiscard]] const extensions& functions(bool v6) const noexcept { return functions_[v6]; }

  // For a packet_source: its pass() runs in the next poll or wait; it is forgotten, with no
  // packet of its own left on the port; a packet it asked for is, or no longer is, to come;
  // the port's handle.
  void serve(packet_source& source) noexcept;
  void withdraw(packet_source& source) noexcept;
  void packet_due() noexcept { ++packets_due_; }
  void packet_withdrawn() noexcept { --packets_due_; }
  // Called from a blocking pass(): the wait under way ends by `at`, for a source with a
  // deadline of its own. One that is listed again is passed after it.
  void wake_by(time::instant at) noexcept {
    if (at < source_deadline_)
      source_deadline_ = at;
  }
  [[nodiscard]] void* handle() const noexcept { return port_; }

private:
  // Runs pass() of the sources listed now. True when one delivered something.
  bool pass_sources(bool blocking) noexcept;
  // Delivers what is here without waiting, the sources' passes apart.
  bool take_ready() noexcept;
  // Takes what Windows has queued, waiting up to `milliseconds`.
  bool take(std::uint32_t milliseconds) noexcept;
  bool deliver_ready() noexcept;
  void deliver(op_slot& s, std::int64_t result) noexcept;
  // Makes the timer end a wait at `deadline`: false when it could not be set.
  bool arm(time::instant deadline) noexcept;
  void open(wait_timer timer);
  void open_timer();
  void close() noexcept;

  // Handles (null until opened): the port, and with a high-resolution timer that timer and
  // the object that queues a packet on the port when it fires.
  void* port_ = nullptr;
  void* timer_ = nullptr;
  void* timer_packet_ = nullptr;
  bool winsock_ = false;                       // WSAStartup succeeded
  bool timer_waited_ = false;                  // timer_packet_ is waiting for the timer
  time::instant armed_ = time::instant::max(); // the timer's deadline, max when none is set
  extensions functions_[2]{};                  // by family: IPv4, IPv6
  std::size_t in_flight_ = 0;
  op_slot* ready_head_ = nullptr;
  op_slot* ready_tail_ = nullptr;
  packet_source* sources_ = nullptr; // whose pass() is due
  packet_source* passing_ = nullptr; // whose pass() is due in the pass under way
  std::size_t packets_due_ = 0;      // sources' packets still to come
  time::instant source_deadline_ = time::instant::max(); // wake_by's earliest, in a wait
  table_type table_;
  port_stats stats_{};
  io::cancel_source freed_; // descriptor_freed()'s; fired and reset by closed()
};
static_assert(io::blocking_event_source<port>);

// Owns a socket on a port, and knows the operations in flight on it.
class socket_handle {
public:
  socket_handle() noexcept = default;
  socket_handle(port& on, native_socket socket) noexcept : port_(&on), socket_(socket) {}
  socket_handle(socket_handle&& other) noexcept { take(other); }
  socket_handle& operator=(socket_handle&& other) noexcept {
    if (this != &other) {
      close();
      take(other);
    }
    return *this;
  }
  ~socket_handle() { close(); }
  // Cancels the operations in flight, which complete as closed, and closes the socket at
  // once. Windows operations hold the socket itself, not its number, so a number reused
  // meanwhile is no hazard.
  void close() noexcept;

  [[nodiscard]] native_socket socket() const noexcept { return socket_; }
  [[nodiscard]] port& owner() const noexcept { return *port_; }
  [[nodiscard]] bool valid() const noexcept { return socket_ != no_socket; }

  // The write side. `lost`: a send was canceled when Windows had taken part of it and would
  // not say how much, so nothing may follow it (decision 0211 item 7).
  enum class write_side : std::uint8_t { open, shut, lost };
  [[nodiscard]] write_side output() const noexcept { return output_; }
  void set_output(write_side side) noexcept { output_ = side; }

  // For the backend's operations: `slot` starts on this socket; its terminal completion.
  void track(op_slot& slot) noexcept;
  void untrack(op_slot& slot) noexcept;

private:
  void take(socket_handle& o) noexcept;

  port* port_ = nullptr; // kept after a move or close: owner() stays usable
  native_socket socket_ = no_socket;
  op_slot* ops_ = nullptr;
  write_side output_ = write_side::open;
};

// Common pieces of the operation policies (slot_awaiter Ops).
struct ops_base {
  using backend_type = port;
  using table_type = port::table_type;
  static table_type& table(port& on) noexcept { return on.table(); }
  static void cancel(port& on, op_slot& slot) noexcept { on.cancel(slot); }
};

} // namespace vtr::iocp
