// tcp_stream::changed: who waits for what the stack does next with an open connection, linked
// only by a call of it. It takes the place of the connect, which is over: after_change wakes
// whoever is there each time that the connection sent, heard or ended, close() and abort()
// included. So a slot is never given back with a waiter in it, and no other connection wakes it.
#include <vtr/net/detail/stack_internal.hpp>

namespace vtr::net {

tcp_stream::change_awaiter::~change_awaiter() { stack::unregister_waiter(w_); }

bool tcp_stream::change_awaiter::open() const noexcept {
  const auto* slot = s_ != nullptr ? s_->conn(id_) : nullptr;
  return slot != nullptr && slot->attached;
}

bool tcp_stream::change_awaiter::await_suspend(std::coroutine_handle<> waiter) noexcept {
  return s_->register_waiter(w_, s_->conn(id_)->connector, waiter, token_);
}

} // namespace vtr::net
