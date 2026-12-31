// The stack's awaiters (stack.hpp, included at its end): stack::tcp_connect's, tcp6_connect's,
// ping's, next_poll's and the device backoff's, declared in the class and defined here. The
// bodies of the first three are in src/ (stack_streams.cpp, stack_tcp6.cpp, stack_echo.cpp).
#pragma once

#include <vtr/net/stack.hpp>

namespace vtr::net {

class stack::connect_awaiter {
public:
  connect_awaiter(stack* s, io::ipv4_endpoint to, io::cancel_token t) noexcept
      : s_(s), to_(to), t_(t) {}
  connect_awaiter(const connect_awaiter&) = delete;
  ~connect_awaiter();
  bool await_ready() noexcept;
  bool await_suspend(std::coroutine_handle<> h) noexcept;
  // Values: canceled, no_buffer_space (no free connection slot or port). Throws:
  // connection_failure (refused, timed out, unreachable), invalid_argument (the address).
  io::outcome<tcp_stream> await_resume();
  // What it waits on, once suspended (watched_awaiter): the SYN-ACK, until the SYN's
  // retransmission timer.
  [[nodiscard]] tcp_wait wait_now() const noexcept;

private:
  stack* s_;
  io::ipv4_endpoint to_;
  io::cancel_token t_;
  detail::handle_id id_{};
  io::error early_{};
  bool started_ = false;
  wait_node w_{};
};

// tcp6_connect: to an IPv6 address, or over IPv4 to a mapped one.
class stack::connect6_awaiter {
public:
  connect6_awaiter(stack* s, io::ipv6_endpoint to, io::cancel_token t) noexcept
      : s_(s), to_(to), t_(t), v4_(s, to.is_v4() ? to.v4() : io::ipv4_endpoint{}, t) {}
  connect6_awaiter(const connect6_awaiter&) = delete;
  ~connect6_awaiter();
  bool await_ready() noexcept;
  bool await_suspend(std::coroutine_handle<> h) noexcept;
  io::outcome<tcp6_stream> await_resume(); // as connect_awaiter's

private:
  stack* s_;
  io::ipv6_endpoint to_;
  io::cancel_token t_;
  connect_awaiter v4_;
  detail::handle_id id_{};
  io::error early_{};
  bool started_ = false;
  wait_node w_{};
};

namespace detail {
// What a waiting ping gives the stack: the echo's input, which only a composition that pings
// links (echo_code in src/stack_echo.cpp). Each returns true when it ended a ping.
struct echo_hooks {
  // A reply from `from` (mapped for ICMP), or with `failed` an error quoting (`msg`) a request.
  bool (*reply)(stack&, const io::ipv6_address& from, std::span<const std::byte> msg,
                io::error failed) noexcept;
  // An ICMP error (`err`, as on_icmp_error names it), an ICMPv6 error.
  bool (*icmp_error)(stack&, const ip::icmp::error_info&, io::error err) noexcept;
  bool (*icmp6_error)(stack&, const ip::icmp6::error_info&) noexcept;
};
} // namespace detail

// stack::ping: sends in await_ready, then waits in the stack's list of echo waiters
// until the reply comes (echo_code::deliver) or the token is canceled.
class stack::ping_awaiter {
public:
  ping_awaiter(stack* s, io::ipv6_address to, std::uint16_t id, std::uint16_t seq, vtr::lease data,
               io::cancel_token t) noexcept
      : s_(s), to_(to), t_(t), l_(std::move(data)), id_(id), seq_(seq) {}
  ping_awaiter(const ping_awaiter&) = delete;
  ~ping_awaiter();
  bool await_ready() noexcept;
  bool await_suspend(std::coroutine_handle<> h) noexcept;
  io::completion<echo_reply> await_resume() noexcept;

private:
  friend class stack;
  friend struct echo_code;
  stack* s_;
  io::ipv6_address to_;
  io::cancel_token t_;
  vtr::lease l_;
  std::uint16_t id_, seq_;
  bool done_ = false;
  io::error error_{}; // when not done_ and failed before waiting
  bool failed_ = false;
  time::instant sent_{};
  echo_reply reply_{};
  wait_node w_{};
  wait_node* slot_ = nullptr; // points at w_ while it waits
  // The stack's waiters, singly linked from stack::echo_waiters_ (few wait at once), and
  // the replies' and errors' input, held here so that the stack names the echo's code only
  // through a ping (set by await_ready).
  ping_awaiter* next_ = nullptr;
  bool listed_ = false;
  const detail::echo_hooks* hooks_ = nullptr;
  void unlist() noexcept;
};

// stack::next_poll's.
struct stack::tick_awaiter {
  stack* owner;
  wait_node waiter{};
  explicit tick_awaiter(stack* on) noexcept : owner(on) {}
  tick_awaiter(const tick_awaiter&) = delete;
  ~tick_awaiter() { unregister_waiter(waiter); }
  bool await_ready() const noexcept { return false; }
  void await_suspend(std::coroutine_handle<> caller) noexcept {
    waiter.handle = caller;
    owner->wake_list_.push_back(waiter);
  }
  void await_resume() const noexcept {}
};
inline stack::tick_awaiter stack::next_poll() noexcept { return tick_awaiter(this); }

// stack::device_backoff's and rx_pool_backoff's.
struct stack::backoff_awaiter {
  stack* owner;
  time::duration delay; // zero: a device error
  wait_node waiter{};
  backoff_awaiter(stack* on, time::duration pause) noexcept : owner(on), delay(pause) {}
  backoff_awaiter(const backoff_awaiter&) = delete;
  ~backoff_awaiter() { owner->end_device_backoff(waiter); }
  bool await_ready() const noexcept { return false; }
  void await_suspend(std::coroutine_handle<> caller) noexcept {
    waiter.handle = caller;
    owner->start_device_backoff(waiter, delay);
  }
  void await_resume() const noexcept {}
};
inline stack::backoff_awaiter stack::device_backoff() noexcept {
  return {this, time::duration::zero()};
}
inline stack::backoff_awaiter stack::rx_pool_backoff(time::duration delay) noexcept {
  return {this, delay};
}

inline bool stack::echo_input(const io::ipv6_address& from,
                              std::span<const std::byte> msg) noexcept {
  return echo_waiters_ && echo_waiters_->hooks_->reply(*this, from, msg, io::error{});
}

} // namespace vtr::net
