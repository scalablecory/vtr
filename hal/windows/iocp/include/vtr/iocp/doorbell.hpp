// A doorbell that any thread rings to wake the thread owning a port (decisions 0029 and
// 0214): `vtr/uring/doorbell.hpp`'s counterpart, with its names. An event is tied to the port
// while a wait is pending, so a thread asleep in port::wait wakes when another one rings.
// Rings are counted, so a ring before the wait is not lost, and rings before one wake wake it
// once. A program without a doorbell pays nothing for it.
//
// Use it with sync::wake_flag so producers ring only when the consumer is about to sleep:
//   producer: inbox.try_push(m); if (flag.should_ring()) bell.ring();
//   consumer: nothing drained -> flag.prepare_sleep(); still nothing -> co_await bell.wait();
//             flag.awake();
//
// Destroy or move it only when no thread can ring it any more. A producer rings after its
// push, so the consumer may drain the message and stop before the ring: count the producers
// out first.
#pragma once

#include <atomic>
#include <coroutine>
#include <cstdint>
#include <utility>
#include <vtr/io/cancel.hpp>
#include <vtr/iocp/port.hpp>

namespace vtr::iocp {

// What a doorbell is rung by, for a program whose threads ring before the port is there, or
// after it is gone: it belongs to no port, and to no thread. Rings that no wait took stay in it
// for the next doorbell that is opened on it.
class ringer {
public:
  // Throws: io_failure or out_of_space when Windows refuses the event.
  ringer();
  ringer(const ringer&) = delete;
  ringer& operator=(const ringer&) = delete;
  ~ringer();
  // Any thread, any time; it cannot fail and allocates nothing.
  void ring() noexcept;

private:
  friend class doorbell;
  void* event_;                        // auto-reset
  std::atomic<std::uint64_t> rung_{0}; // since the last completed wait
};

// See the top of this file.
class doorbell {
  struct state;

public:
  // One pending wait: true once the doorbell has rung, false when canceled.
  class wait_awaiter {
  public:
    wait_awaiter(state* on, io::cancel_token token) noexcept : on_(on), token_(token) {}
    wait_awaiter(const wait_awaiter&) = delete;
    wait_awaiter& operator=(const wait_awaiter&) = delete;
    ~wait_awaiter(); // abandons a pending wait; its rings stay for the next one
    [[nodiscard]] bool await_ready() const noexcept { return false; }
    void await_suspend(std::coroutine_handle<> waiter) noexcept;
    bool await_resume() const noexcept { return rang_; }

  private:
    friend struct state;
    struct registration : io::cancel_registration {
      wait_awaiter* self = nullptr;
    };
    state* on_;
    io::cancel_token token_;
    registration cancel_;
    std::coroutine_handle<> waiter_;
    bool pending_ = false;  // the doorbell's waiter: from the suspension to the wait's end
    bool canceled_ = false; // set by the token's callback; the next pass ends the wait
    bool rang_ = false;     // the wait's result
  };

  doorbell() noexcept = default;
  // A doorbell whose waits run on `owner`, which must outlive it. Throws: io_failure, or
  // out_of_space, when Windows refuses the event or its packet; std::bad_alloc.
  static doorbell open(port& owner);
  // One that `by` rings, which must outlive it too, and has one doorbell at a time.
  static doorbell open(port& owner, ringer& by);
  doorbell(doorbell&& other) noexcept : state_(std::exchange(other.state_, nullptr)) {}
  doorbell& operator=(doorbell&& other) noexcept {
    if (this != &other) {
      close();
      state_ = std::exchange(other.state_, nullptr);
    }
    return *this;
  }
  ~doorbell() { close(); }

  // Any thread, any time; it cannot fail and allocates nothing.
  void ring() noexcept;
  // The port's thread, one wait at a time: completes from a later poll or wait of the port,
  // once the doorbell has rung since the last wait. A canceled wait takes no ring.
  [[nodiscard]] wait_awaiter wait(io::cancel_token token = {}) noexcept { return {state_, token}; }
  // The rings the last completed wait took.
  [[nodiscard]] std::uint64_t rings() const noexcept;
  [[nodiscard]] bool valid() const noexcept { return state_ != nullptr; }

private:
  explicit doorbell(state* made) noexcept : state_(made) {}
  static doorbell make(port& owner, ringer* by); // null: one of its own
  // On the port's thread, with no wait pending.
  void close() noexcept;

  // Outlives the doorbell while the port holds its packet, and frees itself then.
  state* state_ = nullptr;
};

// For sync::mailbox and sync::workers (decision 0283). Throws: as doorbell::open.
inline doorbell doorbell_for(port& owner) { return doorbell::open(owner); }

} // namespace vtr::iocp
