// The connections and the listener of net::machine: the stack's own, but for a read whose stop was
// asked for before it began. It is `canceled` and takes nothing, as net::network says; the
// stack's gives what has arrived.
#pragma once

#include <coroutine>
#include <cstddef>
#include <expected>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/completion.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/error.hpp>
#include <vtr/net/stack.hpp>

namespace vtr::net {

// A connection of a net::machine: a tcp6_stream, with all that one has.
class machine_stream : public tcp6_stream {
public:
  machine_stream() noexcept = default;
  explicit machine_stream(tcp6_stream made) noexcept : tcp6_stream(std::move(made)) {}

  class read_awaiter {
  public:
    read_awaiter(machine_stream& on, lease into, io::cancel_token stop) noexcept
        : stopped_(stop.requested()), kept_(std::move(into)),
          wait_(on.tcp6_stream::read(stopped_ ? lease{} : std::move(kept_), stop)) {}
    bool await_ready() noexcept { return stopped_ || wait_.await_ready(); }
    bool await_suspend(std::coroutine_handle<> caller) noexcept {
      return wait_.await_suspend(caller);
    }
    io::completion<std::size_t> await_resume() {
      if (stopped_)
        return {std::unexpected(io::error::canceled), std::move(kept_)};
      return wait_.await_resume();
    }

  private:
    bool stopped_;
    lease kept_; // the caller's, when nothing is read
    tcp6_stream::read_awaiter wait_;
  };
  read_awaiter read(lease into, io::cancel_token stop = {}) noexcept {
    return {*this, std::move(into), stop};
  }
};
static_assert(io::gather_write_stream<machine_stream> && io::abortable_stream<machine_stream>);

// Its listener.
class machine_listener : public tcp6_listener {
public:
  using stream_type = machine_stream;
  machine_listener() noexcept = default;
  explicit machine_listener(tcp6_listener made) noexcept : tcp6_listener(std::move(made)) {}

  class accept_awaiter {
  public:
    explicit accept_awaiter(tcp6_listener& on, io::cancel_token stop) noexcept
        : wait_(on.accept(stop)) {}
    bool await_ready() noexcept { return wait_.await_ready(); }
    bool await_suspend(std::coroutine_handle<> caller) noexcept {
      return wait_.await_suspend(caller);
    }
    io::outcome<machine_stream> await_resume() {
      auto made = wait_.await_resume();
      if (!made)
        return std::unexpected(made.error());
      return machine_stream(std::move(*made));
    }

  private:
    tcp6_listener::accept_awaiter wait_;
  };
  accept_awaiter accept(io::cancel_token stop = {}) noexcept { return accept_awaiter(*this, stop); }
};

} // namespace vtr::net
