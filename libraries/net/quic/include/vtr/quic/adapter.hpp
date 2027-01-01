// Runs QUIC over any io::datagram_socket and io::timer_service (decision 0063): a client
// connection, or a server endpoint with its connection slots, on one socket. Each turn it
// lets the application act (the handler), sends what the connections have, then waits for
// a datagram until the earliest connection timer, and feeds what arrives or fires what is
// due. wake() ends a wait early, for writes made outside the handler. A server's work depends
// on the connections that something happens to, not on how many there are.
//
// A datagram that the socket fails to send (no route, a refusal that ICMP reports, which
// anybody can forge, or, from an io::whole_datagram_socket, one that is too large for the link)
// is lost, as on the way, and counted in driver_stats::socket_errors: its
// connection sends it again by its own timer, and nobody waits for it. After a failed receive
// the next one is begun 1 ms later, doubling to 1 s (to 16 ms when the socket had no room);
// what ICMP reports of an earlier datagram takes no wait the first time and 1 ms after that.
// Turns, timers and sending go on meanwhile.
//
// An empty datagram pool is answered at once (decision 0124), never waited out: a datagram
// to send stays with its connection, which sends it at a later turn, and the driver
// goes on to its wait; a datagram to receive is received into the driver's one reserve
// buffer and dropped (QUIC tolerates loss), so the driver suspends on the next receive
// completion, not on a timer, and does not spin while the pool stays empty. A send the
// socket refuses for want of space (no_buffer_space) is dropped the same way. Both are
// counted in driver_stats::no_buffer. The reserve is taken from the pool at the first wait
// that finds a buffer and held until the driver is destroyed.
//
// A socket that says whether its card has room (room_to_send(), as net::udp_socket has it) is
// asked before a datagram is made, since a connection notes what it makes as sent: without room
// none is made, nothing is lost, and it is counted in driver_stats::no_buffer as a missing buffer
// is. Nobody is told when room comes back: a connection that found neither is tried again when a
// datagram comes, at wake(), and 1 ms later, doubling to 16 ms.
//
// A server's socket holds only so much of what comes while the server works. From a socket that
// can hand out what waits (io::waiting_datagram_socket), serve takes it into memory of its own
// whenever it has worked for a tenth of a millisecond without a look, and serves it in its
// order (detail/backlog.hpp: at most 8 MiB, 64 KiB once it was needed). Nothing wakes the
// server for it, and a handler is not interrupted. With another socket none of it is there.
//
// Over a socket whose sends cost less together (io::together_datagram_socket), serve has up to 16
// datagrams on their way, of one connection or of several, and goes on meanwhile. A connection's
// turn is over when its last one has its answer, as without it (detail/together.hpp). Each of the
// 16 places takes a coroutine's frame from `frames` when it is first needed.
//
// One socket: the connection's local path index is always 0 here. Client migration to a
// second socket is the connection's API (migrate) and is not wired in this driver.
#pragma once

#include <coroutine>
#include <cstdint>
#include <new>
#include <optional>
#include <span>
#include <type_traits>
#include <utility>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/rounds.hpp>
#include <vtr/io/sends_together.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/io/whole_datagrams.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/quic/connection.hpp>
#include <vtr/quic/detail/backlog.hpp>
#include <vtr/quic/endpoint.hpp>

namespace vtr::quic {

inline path_address to_path(const io::ipv4_endpoint& e) noexcept;
inline path_address to_path(const io::ipv6_endpoint& e) noexcept;
template <class E>
E from_path(const path_address& p) noexcept;

// What a driver did; written only by its own coroutines.
struct driver_stats {
  std::uint64_t datagrams_in = 0, datagrams_out = 0, truncated = 0;
  // Datagrams dropped for want of a buffer (received into the reserve, a send not made or
  // refused with no_buffer_space), and waits begun with no buffer at all.
  std::uint64_t no_buffer = 0;
  std::uint64_t socket_errors = 0;
  std::uint64_t turns = 0; // server: handler and send-loop runs (one slot each)
};

template <io::datagram_socket Socket, io::timer_service Timers,
          class Frames = vtr::alloc::default_pool>
class driver {
  static_assert(vtr::frame_allocator_source<Frames>);

public:
  using endpoint_type = typename Socket::endpoint_type;
  // Of a server: so many turns before it looks at the socket again, so that many due timers do
  // not keep it from receiving. After a datagram it is fewer, since more may be there, but two:
  // one for the datagram's connection, and one of those that wait, whose number so sinks.
  static constexpr unsigned turns_between_looks = 64;
  static constexpr unsigned turns_after_datagram = 2;
  // How long at most it waits before it tries again to send, when it had no buffer, or to
  // receive, when the socket had none.
  static constexpr time::duration longest_hold = time::milliseconds(16);
  // The same after a receive that failed for another reason.
  static constexpr time::duration longest_rest = time::seconds(1);
  // The shortest wait without a receive. One that is over at once would not suspend, and while
  // turns wait the executor's other tasks would never run.
  static constexpr time::duration shortest_pause = time::microseconds(50);

  driver(Socket& s, Timers& t, buffer_pool& pool, driver_stats& stats,
         Frames& frames = vtr::default_frames) noexcept
      : sock_(&s), timers_(&t), pool_(&pool), stats_(&stats), frames_(frames) {}

  [[nodiscard]] decltype(auto) coroutine_frame_allocator() const noexcept { return frames_.get(); }

  // Has the client connection, or every connection of the endpoint, a turn soon: its handler
  // runs again and what it has is sent. Of a server only this one, wake(connection), costs the
  // same for any number of connections.
  void wake() noexcept {
    all_ = true;
    end_wait();
  }
  // The same for one connection of the endpoint that serve runs, for who writes to it or
  // closes it outside its own turn, or has something for the handler to do there: without it
  // that waits until a datagram or a timer of that connection's. One that ended meanwhile gets
  // no turn; when a new client has its slot, that one gets a needless one.
  void wake(connection& which) noexcept {
    if (serving_ != nullptr)
      serving_->ready(which);
    end_wait();
  }

  // Whether datagrams that serve made are on their way to the socket, in `sent` and `missed`
  // besides those that they tell of: a `stop` would take them back. Never over a socket whose
  // sends are waited for one by one.
  [[nodiscard]] bool sends_pending() const noexcept {
    if constexpr (sends_together)
      return on_the_way_ != 0;
    else
      return false;
  }

  // Runs a client connection (already connect()ed) until it is closed or `stop`.
  // `handler(connection&)` runs every turn: poll events, read, write.
  template <class Handler>
  vtr::task<void> run(connection& c, Handler& handler, io::cancel_token stop);

  // Serves an endpoint until `stop`, by turns: a connection has one when a datagram went to
  // it, its timer is due, or wake() asked for it, and `handler(connection&)` runs at its
  // start. Nothing is done for the others, whose number does not matter. A datagram's connection
  // is next; then those whose timers are due and those that were woken go by turns
  // (endpoint::next_turn). After at most turns_between_looks turns the socket is looked at,
  // however many more are due.
  //
  // When there was no buffer to send with (the pool's, or the socket's no_buffer_space), the
  // connection keeps its turn and those behind it wait, until a datagram finds a buffer to be
  // received into, a wake(), or 1 ms, doubling to longest_hold; due timers go on meanwhile.
  //
  // A connection its timer closed (the idle timeout, or the end of closing or draining) gets
  // one more run, so the handler sees its closed event: a closed slot is not run again, and
  // without that run a silent peer's state would outlive its connection. A datagram never
  // closes a server's connection at once (a stateless reset drains it). The connections
  // accepted advertise the pool's buffer size as their receive limit
  // (endpoint::limit_receive). A handler with `sent(connection&) noexcept` is told after each
  // turn, once the socket has taken what that turn packed (what
  // connection::send_ended and unsent then say of a stream was sent). One with
  // `missed(connection&) noexcept` is told just before when the socket did not take one of these
  // datagrams: what was in it counts as lost, and goes again. In both, endpoint::any_ready says
  // whether any connection, this one too, has more to send now. With Timers that run the tasks too
  // (io::gives_rounds), one with `gathers(connection&) noexcept` is asked after a turn that sent
  // all there was whether the connection waits for a round: then it has its next turn when all
  // tasks that are ready have had one. It is asked each time, and bounds their number. The driver
  // lets them run only when no other connection has a turn to come and no datagram waits at the
  // socket; a datagram or a timer of the connection's own ends its wait too. Over a socket with
  // several sends on their way, one with `all_sent() noexcept` is told when the last of all has
  // its answer and its connection has gone, so that `sent` tells nobody. A handler without them
  // pays nothing.
  template <class Handler>
  vtr::task<void> serve(endpoint& ep, Handler& handler, io::cancel_token stop);

private:
  // A wait's end: a datagram in `in`; the timer, wake() or stop; a failure (counted; no receive
  // begins before receive_at_); a datagram received into the reserve and dropped (counted).
  enum class wait_result : std::uint8_t { datagram, timeout, failed, dropped };
  // How a turn's sending ended: nothing is left; more is, after so many datagrams that the
  // others are next; or there was no buffer, here or in the socket (or `stop`).
  enum class send_end : std::uint8_t { all, more, held };

  // wake(connection)'s endpoint, while serve runs.
  struct serving_scope {
    serving_scope(driver& on, endpoint& ep) noexcept : of(on) { of.serving_ = &ep; }
    serving_scope(const serving_scope&) = delete;
    serving_scope& operator=(const serving_scope&) = delete;
    ~serving_scope() { of.serving_ = nullptr; }
    driver& of;
  };

  void end_wait() noexcept {
    woken_ = true;
    if (waiting_)
      waiting_->request_cancel();
  }

  // A server connection's handler and its due timers. False: the idle timeout closed it.
  template <class Handler>
  bool take_turn(Handler& handler, connection& c, time::instant now);
  // Whether the next wait has a buffer to receive into besides the reserve.
  bool can_receive() noexcept;
  // Whether no datagram waits, here or at the socket, which is looked at.
  static constexpr bool keeps_backlog = io::waiting_datagram_socket<Socket>;
  bool nothing_came() noexcept
    requires keeps_backlog;
  // `buffer` with these octets instead of its own, or an empty lease when they do not fit.
  static vtr::lease refilled(vtr::lease buffer, std::span<const std::byte> with) noexcept;
  // Whether the socket takes a datagram now, as far as it can say.
  bool has_room() const noexcept;
  // The connection's next datagram, in a buffer of its own, and where it goes. An empty lease:
  // there is none, and `ended` says why; what found no buffer, or no room, stays with the
  // connection.
  vtr::lease next_datagram(connection& c, endpoint_type& to, send_end& ended) noexcept;
  // Datagrams of one connection in a row before the others are next.
  static constexpr int most_datagrams = 64;

  // The two things that run and serve await, objects in their frames and no coroutines, so that
  // neither takes memory once it runs: with a frame for each, one that is refused would end
  // the server for all its connections.
  //
  // Sends one datagram. Its value: whether the socket took it, and when not, whether the next may
  // go: not without a buffer in the socket, or after `stop` (held). One that failed for another
  // reason is lost, which concerns only its own connection. It is no endless loop: a lost
  // datagram counts as sent, so the congestion window ends it. Of a probe of the path's size that
  // is lost it says yes: nothing of a stream was in it.
  enum class taken : std::uint8_t { yes, lost, held };
  class sending;
  // Waits for a datagram until `at` (or a wake()); with the pool empty, receives into the
  // reserve and drops what comes (the header comment). After a failed receive it only waits,
  // until the next may begin. Its value: how it ended.
  class waiting;
  // serve's datagrams on their way, several at once over a socket that gains by it; without one
  // each send is waited for.
  static constexpr bool sends_together = io::together_datagram_socket<Socket>;
  template <class Handler>
  class together;
  struct one_by_one {
    explicit constexpr one_by_one(const auto&...) noexcept {}
  };
  // What a receive brought: into `in`, or counted.
  wait_result received(io::completion<io::datagram_info<endpoint_type>> got, bool dropping,
                       vtr::lease& in) noexcept;

  // After a receive that failed with `why`: when the next may begin.
  void rest(io::error why) noexcept;

  Socket* sock_;
  Timers* timers_;
  buffer_pool* pool_;
  driver_stats* stats_;
  [[no_unique_address]] vtr::alloc::held_allocator<Frames> frames_;
  endpoint* serving_ = nullptr; // while serve runs
  io::cancel_source* waiting_ = nullptr;
  bool woken_ = false;    // the next wait ends at once
  bool all_ = false;      // server: every connection has a turn
  bool asks_ = false;     // next_datagram's last one is a probe; for the `sending` made of it
  bool reported_ = false; // the last receive failed with what ICMP says (rest)
  // No receive begins before it (rest), and how long the next failure moves it.
  time::instant receive_at_ = time::instant::min();
  time::duration backoff_ = time::milliseconds(1);
  // The buffer a wait receives into when the pool is empty (the datagram is dropped); taken
  // by the first wait that finds one, lent to each such receive and taken back from it.
  vtr::lease reserve_;
  endpoint_type source_{};
  // What serve took from the socket and has not looked at yet.
  [[no_unique_address]] typename detail::backlog_of<Socket>::type backlog_;
  // Datagrams on their way over a socket that takes several; written by `together` alone.
  [[no_unique_address]] std::conditional_t<sends_together, std::uint8_t, one_by_one> on_the_way_{};
};

} // namespace vtr::quic

#include <vtr/quic/detail/adapter_impl.hpp> // IWYU pragma: export
#include <vtr/quic/detail/together.hpp>     // IWYU pragma: export
