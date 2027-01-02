// The wait of a receive_stream (receive_stream.hpp) over received_pieces: when it is over and
// how, its cancel, and who is told. What is left to a backend is how its system is asked for
// more (`receiving`'s virtual functions). Windows' two streams are made of it
// (vtr/iocp/receive.hpp, vtr/rio/receive.hpp).
//
// A backend keeps its state in an object derived from `receiving` that lives until its system
// has ended the last operation; the stream is a handle to it. It never resumes the reader from
// inside one of the stream's calls, only from its loop, by resume_if_over().
#pragma once

#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vtr/core/panic.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/completion.hpp>
#include <vtr/io/receive_stream.hpp>
#include <vtr/io/received_pieces.hpp>

namespace vtr::io {

class receive_wait;

// What a stream has received, and the one wait for more of it.
class receiving {
public:
  // `pages` gives the joined blocks; it outlives every lease of take().
  explicit receiving(op_page_source pages) noexcept : pages_(pages) {}
  receiving(const receiving&) = delete;
  receiving& operator=(const receiving&) = delete;

  received_pieces pieces;
  std::uint32_t most_unread = 0; // a wait for as many or more says `full`
  error failure{};               // the connection's: waits for more throw it
  bool ended = false;            // the peer's output, after what is in `pieces`
  bool closed = false;           // the stream is: waits throw closed

  // All of `pieces` lies together then (received_pieces::join).
  void join(std::size_t room = 0) noexcept { pieces.join(pages_, room); }
  // A wait goes on and nothing more is there: no pool's buffer stays (received_pieces::settle).
  void settle() noexcept { pieces.settle(pages_); }
  // Whether a wait is out. Without one the reader may be looking at the bytes, which stay where
  // they are then.
  [[nodiscard]] bool waited_for() const noexcept { return waiter_ != nullptr; }
  // Whether a wait goes on that `pieces` and the flags don't end.
  [[nodiscard]] bool wants_more() noexcept;
  // Resumes the reader if its wait is over. True when it did; the stream may be gone then.
  bool resume_if_over() noexcept;
  // Ends the wait because the system can't be asked now: it throws no_buffer_space.
  bool refuse() noexcept;

protected:
  virtual ~receiving() = default; // virtual for GCC, which warns since receive_wait can reach it

private:
  friend class receive_wait;
  // Sees to it that the system tells of more bytes, or of the end, if it is not asked already.
  // False when it took no question; `failure` may say why.
  [[nodiscard]] virtual bool ask() noexcept = 0;
  // The wait was canceled: resume_if_over() is to run from the loop soon.
  virtual void stop_asking() noexcept = 0;
  // The wait was destroyed. What comes is the next one's.
  virtual void nobody_waits() noexcept = 0;

  [[nodiscard]] bool is_over(receive_wait& wait) noexcept;

  op_page_source pages_;
  receive_wait* waiter_ = nullptr;
};

// The awaiter of wait(beyond, stop). At most one on a stream.
class receive_wait : cancel_registration {
public:
  receive_wait(receiving* from, std::size_t beyond, cancel_token stop) noexcept
      : from_(from), beyond_(beyond), stop_(stop) {}
  receive_wait(const receive_wait&) = delete;
  receive_wait& operator=(const receive_wait&) = delete;
  ~receive_wait() {
    if (!waits_)
      return;
    from_->waiter_ = nullptr;
    from_->nobody_waits();
  }

  // Panics while another wait is out, and on a stream that was moved from.
  [[nodiscard]] bool await_ready() noexcept {
    VTR_ASSERT(from_ != nullptr);
    if (from_->waiter_ != nullptr)
      vtr::panic("receive_stream: a wait began while another is out");
    canceled_ = stop_.requested();
    if (from_->is_over(*this))
      return true;
    if (from_->ask())
      return false;
    if (!from_->is_over(*this))
      failure_ = error::no_buffer_space;
    return true;
  }
  void await_suspend(std::coroutine_handle<> reader) noexcept {
    reader_ = reader;
    waits_ = true;
    from_->waiter_ = this;
    stop_.register_callback(*this, &cancel);
  }
  arrival await_resume() const {
    if (failure_ != error{})
      raise_failure(failure_);
    return said_;
  }

private:
  friend class receiving;
  static void cancel(cancel_registration* wait) noexcept {
    auto& canceled = *static_cast<receive_wait*>(wait);
    canceled.canceled_ = true;
    canceled.from_->stop_asking();
  }

  receiving* from_; // alive while `waits_`
  std::size_t beyond_;
  cancel_token stop_;
  std::coroutine_handle<> reader_;
  arrival said_ = arrival::data;
  error failure_{};    // what await_resume throws
  bool waits_ = false; // the coroutine is suspended, and from_ knows this
  bool canceled_ = false;
};

inline bool receiving::is_over(receive_wait& wait) noexcept {
  if (closed) {
    wait.failure_ = error::closed;
  } else if (pieces.size() > wait.beyond_) {
    if (pieces.first().size() <= wait.beyond_)
      join();
    wait.said_ = arrival::data;
  } else if (ended) {
    if (pieces.first().size() != pieces.size())
      join();
    wait.said_ = arrival::ended;
  } else if (failure != error{}) {
    wait.failure_ = failure;
  } else if (wait.beyond_ >= most_unread) {
    wait.said_ = arrival::full;
  } else if (wait.canceled_) {
    wait.said_ = arrival::canceled;
  } else {
    return false;
  }
  return true;
}

inline bool receiving::wants_more() noexcept { return waiter_ != nullptr && !is_over(*waiter_); }

inline bool receiving::resume_if_over() noexcept {
  if (waiter_ == nullptr || !is_over(*waiter_))
    return false;
  receive_wait& done = *std::exchange(waiter_, nullptr);
  done.waits_ = false;
  done.unregister();
  done.reader_.resume();
  return true;
}

inline bool receiving::refuse() noexcept {
  receive_wait& done = *std::exchange(waiter_, nullptr);
  done.failure_ = error::no_buffer_space;
  done.waits_ = false;
  done.unregister();
  done.reader_.resume();
  return true;
}

} // namespace vtr::io
