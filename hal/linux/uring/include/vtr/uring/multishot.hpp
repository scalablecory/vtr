// Multishot accept (IORING_OP_ACCEPT with IORING_ACCEPT_MULTISHOT, Linux 5.19): a listener
// whose accepts come from one request in the kernel, which completes once per connection
// (each CQE flagged IORING_CQE_F_MORE) until the kernel ends it (a CQE without the flag:
// an error, a cancel, or the kernel's own reasons). The request's slot stays pending across
// those completions (io::op_table_base::more); its last completion ends it, and the next
// accept that finds nothing queued submits it again.
//
// Connections the kernel completes while no accept is waiting are held in a queue of the
// listener's, in arrival order, at most `limit` (the server's connection limit, so the
// queue never holds more than the server could serve at once); its memory comes from the
// ring's page source as it fills, doubling. A connection past the limit, or one the page
// source refuses room for, is closed at once and counted (multishot_stats::overflow,
// refused): nothing waits (decision 0124), and the queue is never unbounded. A queued
// connection's descriptor is the listener's until an accept takes it; close() closes them.
//
// accept's values and throws are tcp_listener's; the request's last completion's error (ENOMEM,
// ...) is the value or throw of the accept that finds it, after the connections queued before it;
// EMFILE and ENFILE only when none was queued, since those held descriptors themselves: with some,
// the accept after the last of them submits the request again. One accept at a time per listener (a
// second while one waits panics). A canceled accept asks the kernel to end the request (its last
// completion resumes the accept, canceled); connections already queued stay for the next accept.
//
// Closing the listener closes its queued connections; an accept waiting then completes
// closed. A request still in the kernel is abandoned when no accept waits: a connection
// it completes after that is closed, and its slot freed, at its last completion (no slot
// leaks). The descriptor itself is closed by the ring after that completion
// (ring::close_fd). descriptor_freed() is the ring's (io::accept_loop).
//
// The ring must outlive the listener. Single-threaded, as the ring.
#pragma once

#include <coroutine>
#include <cstdint>
#include <utility>
#include <vtr/core/failure.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/error.hpp>
#include <vtr/uring/net.hpp>
#include <vtr/uring/net6.hpp>

namespace vtr::uring {

// A multishot listener's counters; only the listener writes them.
struct multishot_stats {
  std::uint64_t submissions = 0; // multishot requests submitted (one, plus one per rearm)
  std::uint64_t accepted = 0;    // connections the kernel completed
  std::uint64_t overflow = 0;    // closed at once: the queue held `limit` already
  std::uint64_t refused = 0;     // closed at once: the page source refused the queue room
  std::uint32_t queued = 0;      // connections in the queue now
  std::uint32_t queue_peak = 0;  // the most the queue held at once
};

// The state of a multishot listener (the header comment), apart from its socket: the
// request's slot, the queue and the waiting accept. Lives on the heap, so a listener can
// move while the request is in the kernel; the listener's close hands it over to the
// waiting accept, if any, which frees it when it resumes or is destroyed.
class multishot_queue {
public:
  // Null when memory is refused. `fd` is the listening socket's (the listener keeps it).
  static multishot_queue* create(ring& owner, int fd, std::uint32_t limit) noexcept;
  multishot_queue(const multishot_queue&) = delete;
  multishot_queue& operator=(const multishot_queue&) = delete;

  // For the accept awaiter. ready(): a connection, or the request's end, to take now.
  [[nodiscard]] bool ready() const noexcept;
  // Submits the request when none is in the kernel and registers `waiter` for its next
  // completion. no_buffer_space when no slot or SQE could be had (nothing registered);
  // closed after close(). Panics when an accept already waits.
  [[nodiscard]] io::result<void> suspend(std::coroutine_handle<> waiter) noexcept;
  // What the accept gets: a queued descriptor, else the request's end (its error;
  // canceled, or closed after close()), else no_buffer_space (resumed for a connection
  // that was then closed: overflow or refused). Frees the queue when the listener closed.
  [[nodiscard]] io::result<int> take() noexcept;
  // The waiting accept's token was canceled: asks the kernel to end the request.
  void cancel() noexcept;
  // The waiting accept was destroyed before it resumed.
  void forget() noexcept;
  // The listener's close (the header comment); `this` may be freed.
  void close() noexcept;

  [[nodiscard]] const multishot_stats& stats() const noexcept { return stats_; }

private:
  multishot_queue(ring& owner, int fd, std::uint32_t limit) noexcept
      : ring_(&owner), fd_(fd), limit_(limit) {}
  ~multishot_queue();

  // Every completion of the request (ring::reap: the slot's on_terminal); ctx is the queue,
  // or null once the request was abandoned.
  static void on_completion(void* ctx, std::int64_t res) noexcept;
  void push(int fd) noexcept;
  bool grow() noexcept;
  void end_slot() noexcept;  // a completed request's slot goes back to the table
  void drop_slot() noexcept; // closed with no accept waiting: end or abandon the request
  void destroy_if_done() noexcept;

  ring* ring_;
  int fd_;
  std::uint32_t limit_;
  ring::table_type::slot* slot_ = nullptr; // the request's, pending or completed; null when none
  int* queue_ = nullptr;                   // capacity_ descriptors, from the ring's page source
  std::uint32_t capacity_ = 0;
  std::uint32_t head_ = 0; // the oldest queued descriptor's index
  int ended_ = 0;          // the errno of the request's last completion, not yet taken
  bool waiting_ = false;   // an accept is suspended on the slot
  bool closed_ = false;    // the listener closed; the waiting accept frees this
  multishot_stats stats_{};
};

// multishot_listener's accept: values and throws as tcp_listener's (the header comment).
template <class Stream>
class multishot_accept : io::cancel_registration {
public:
  multishot_accept(multishot_queue* queue, ring& owner, io::cancel_token token) noexcept
      : queue_(queue), ring_(&owner), token_(token) {}
  multishot_accept(const multishot_accept&) = delete;
  multishot_accept& operator=(const multishot_accept&) = delete;
  ~multishot_accept() {
    unregister();
    if (suspended_)
      queue_->forget();
  }

  bool await_ready() noexcept {
    if (token_.requested())
      return early(io::error::canceled);
    if (queue_ == nullptr)
      return early(io::error::closed);
    return queue_->ready();
  }
  bool await_suspend(std::coroutine_handle<> waiter) noexcept {
    if (auto r = queue_->suspend(waiter); !r)
      return !early(r.error());
    suspended_ = true;
    (void)token_.register_callback(*this, &on_cancel);
    return true;
  }
  // Throws: io_failure (and the rest of raise_failure's kinds) for a code that is not one
  // of accept's values.
  io::outcome<Stream> await_resume() {
    unregister();
    suspended_ = false;
    io::error code = early_;
    if (!has_early_) {
      auto fd = queue_->take();
      if (fd)
        return Stream(*ring_, *fd); // options come from the listener
      code = fd.error();
    }
    if (!io::is_outcome(code) && !io::is_accept_outcome(code))
      io::raise_failure(code);
    return std::unexpected(code);
  }

private:
  bool early(io::error code) noexcept {
    has_early_ = true;
    early_ = code;
    return true;
  }
  static void on_cancel(io::cancel_registration* self) noexcept {
    static_cast<multishot_accept*>(self)->queue_->cancel();
  }

  multishot_queue* queue_; // null: the listener was closed before this accept
  ring* ring_;
  io::cancel_token token_;
  io::error early_ = io::error::io_failure; // the code when has_early_ (no queue take)
  bool has_early_ = false;
  bool suspended_ = false; // registered with the queue, not yet resumed
};

// A listener (tcp_listener or tcp6_listener) whose accepts are multishot (the header
// comment): io::stream_listener, its streams the listener's.
template <class Listener>
class multishot_listener {
public:
  using stream_type = typename Listener::stream_type;
  using endpoint_type = typename Listener::endpoint_type;

  // Takes over `listener` (listening), its queue at most `limit` connections (at least 1).
  // Throws: out_of_space (no_space) when the queue's state cannot be allocated (the socket
  // is closed then).
  multishot_listener(Listener&& listener, std::uint32_t limit)
      : inner_(std::move(listener)),
        queue_(multishot_queue::create(inner_.owner(), inner_.fd(), limit)) {
    if (queue_ == nullptr)
      vtr::raise<vtr::out_of_space>(vtr::errc::no_space);
  }
  multishot_listener(multishot_listener&& other) noexcept
      : inner_(std::move(other.inner_)), queue_(std::exchange(other.queue_, nullptr)) {}
  multishot_listener& operator=(multishot_listener&& other) noexcept {
    if (this != &other) {
      close();
      inner_ = std::move(other.inner_);
      queue_ = std::exchange(other.queue_, nullptr);
    }
    return *this;
  }
  multishot_listener(const multishot_listener&) = delete;
  multishot_listener& operator=(const multishot_listener&) = delete;
  ~multishot_listener() { close(); }

  multishot_accept<stream_type> accept(io::cancel_token token = {}) noexcept {
    return {queue_, inner_.owner(), token};
  }
  [[nodiscard]] endpoint_type local_endpoint() const noexcept { return inner_.local_endpoint(); }
  // The ring's: fired each time it closes a descriptor (io::accept_loop).
  [[nodiscard]] io::cancel_token descriptor_freed() noexcept {
    return inner_.owner().descriptor_freed();
  }
  // Closes the queued connections and the socket (the header comment).
  void close() noexcept {
    if (queue_ != nullptr)
      std::exchange(queue_, nullptr)->close();
    inner_.close();
  }
  // Null after close() or a move.
  [[nodiscard]] const multishot_stats* stats() const noexcept {
    return queue_ != nullptr ? &queue_->stats() : nullptr;
  }

private:
  Listener inner_;
  multishot_queue* queue_; // the state (the header comment); null once closed or moved from
};

static_assert(io::stream_listener<multishot_listener<tcp_listener>>);
static_assert(io::stream_listener<multishot_listener<tcp6_listener>>);

} // namespace vtr::uring
