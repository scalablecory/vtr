// The awaiters of a tls::stream over a transport that gives the receive contract: the wait, and
// the read(lease) that is made of it, and the state's own wait on the transport. `State` is a
// tls::stream_state (vtr/tls_stream/stream.hpp).
#pragma once

#include <algorithm>
#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/completion.hpp>
#include <vtr/io/error.hpp>
#include <vtr/io/receive_stream.hpp>

namespace vtr::tls::detail {

// wait(beyond, stop). What has come already is opened in await_ready(), without a coroutine.
template <class State>
class receive_op {
public:
  receive_op(State& s, std::size_t beyond, io::cancel_token stop) noexcept
      : state_(&s), beyond_(beyond), stop_(stop) {}
  [[nodiscard]] bool await_ready() noexcept { return state_->is_over(beyond_, stop_, said_); }
  std::coroutine_handle<> await_suspend(std::coroutine_handle<> caller) {
    waits_.emplace(state_->run_wait(beyond_, stop_, said_));
    const auto h = waits_->handle();
    h.promise().continuation = caller;
    return h;
  }
  // Throws: stream.hpp's "Errors".
  io::arrival await_resume() {
    if (waits_)
      waits_->handle().promise().rethrow_failure();
    if (!said_)
      state_->raise_failure(said_.error());
    return *said_;
  }

private:
  State* state_;
  std::size_t beyond_;
  io::cancel_token stop_;
  io::outcome<io::arrival> said_ = io::arrival::data;
  std::optional<vtr::task<void>> waits_;
};

// read(room, stop): one wait, and a copy of as much as the lease has room for.
template <class State>
class copying_op {
public:
  copying_op(State& s, vtr::lease room, io::cancel_token stop) noexcept
      : state_(&s), room_(std::move(room)), wait_(s, 0, stop) {}
  [[nodiscard]] bool await_ready() noexcept { return room_.tailroom() == 0 || wait_.await_ready(); }
  std::coroutine_handle<> await_suspend(std::coroutine_handle<> caller) {
    return wait_.await_suspend(caller);
  }
  // Throws: stream.hpp's "Errors"; the lease has gone back then.
  io::completion<std::size_t> await_resume() {
    if (room_.tailroom() == 0)
      state_->raise_failure(state_->usable().value_or(io::error::invalid_argument));
    if (wait_.await_resume() == io::arrival::canceled)
      return {std::unexpected(io::error::canceled), std::move(room_)};
    const std::span<const std::byte> text = state_->data();
    const std::size_t n = std::min<std::size_t>(text.size(), room_.tailroom());
    if (n != 0) {
      std::memcpy(room_.append(n).data(), text.data(), n);
      state_->consume(n);
    }
    return {n, std::move(room_)}; // 0: the end
  }

private:
  State* state_;
  vtr::lease room_;
  receive_op<State> wait_;
};

// How a wait on the transport ended.
enum class below : std::uint8_t { came, nothing_more, canceled };

// The state's wait for more of the transport's bytes, its throw kept as a code. `for_room`: while
// there is no room in `out`, until the pump makes some; the transport's bytes stay where they are
// then.
template <class Wait>
class below_wait {
public:
  template <class Make>
  below_wait(std::optional<io::linked_cancel_source>& room_wait, Make make)
      : ends_{room_wait}, wait_(make()) {}
  below_wait(const below_wait&) = delete;
  below_wait& operator=(const below_wait&) = delete;
  bool await_ready() { return wait_.await_ready(); }
  decltype(auto) await_suspend(std::coroutine_handle<> waiter) {
    return wait_.await_suspend(waiter);
  }
  io::outcome<below> await_resume() {
    io::error code{};
    try {
      switch (wait_.await_resume()) {
      case io::arrival::data:
        return below::came;
      case io::arrival::canceled:
        return below::canceled;
      default:
        return below::nothing_more;
      }
    } catch (const vtr::failure& f) {
      code = f.code();
    }
    return std::unexpected(code);
  }

private:
  struct guard {
    std::optional<io::linked_cancel_source>& room_wait;
    ~guard() { room_wait.reset(); } // after wait_, which may be registered with it
  };
  guard ends_;
  Wait wait_;
};

} // namespace vtr::tls::detail
