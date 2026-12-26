// vtr::callback (vtr/coro/callback.hpp) that can be asked to stop (decision 0252 item 14):
//
//   const io::result<int> cents = co_await exec::callback<int>(ex, stop, [&](auto done) {
//     const int id = shop.ask_price([done](int answer) { done(answer); });
//     return [&shop, id]() noexcept { shop.forget(id); }; // on a stop: take it back
//   });
//
// Whichever comes first, the answer or the stop, is the result; the other is dropped. A
// stop gives `canceled`, so io::within, exec::first_answer and exec::with_scope work around a
// program's own event source as around vtr's own operations. What `begin` returns runs on a
// stop and when the coroutine is destroyed. Without it the source goes on, and its late
// `done` does nothing; memory that the awaiting frame lent to the source is the one thing
// that a late source can still harm. With `stop` requested already, `begin` is not called.
//
// The coroutine goes on at its executor's next turn, not inside `done`: a stop runs where
// resuming is not allowed (vtr/io/cancel.hpp). Allocates and throws as vtr::callback.
#pragma once

#include <coroutine>
#include <expected>
#include <type_traits>
#include <vtr/coro/callback.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/error.hpp>

namespace vtr::exec {

// What `callback` returns: awaited once, at once.
template <class T, class Undo>
class [[nodiscard]] callback_awaiter : vtr::detail::callback_wait<T, Undo>,
                                       io::cancel_registration {
public:
  template <class Begin>
  callback_awaiter(executor& ex, io::cancel_token stop, Begin& begin)
      : vtr::detail::callback_wait<T, Undo>(&go_on), ex_(&ex), stop_(stop) {
    if (stop.requested())
      this->waiter = std::noop_coroutine();
    else
      this->ask(begin);
  }
  callback_awaiter(const callback_awaiter&) = delete;
  callback_awaiter& operator=(const callback_awaiter&) = delete;
  ~callback_awaiter() { ex_->unpost(node_); } // destroyed after the answer, before it ran

  bool await_ready() noexcept {
    if (stopped() || this->here())
      return true;
    if (stop_.requested()) // `begin` itself asked for it
      stop_now();
    return stopped();
  }
  void await_suspend(std::coroutine_handle<> waiter) noexcept {
    node_.handle = waiter;
    stop_.register_callback(*this, &canceled);
  }
  // Throws: what `done.fail` was given, or what making the T threw.
  io::result<T> await_resume() {
    if (stopped())
      return std::unexpected(io::error::canceled);
    if constexpr (std::is_void_v<T>) {
      this->take();
      return {};
    } else {
      return this->take();
    }
  }

private:
  // Whether the stop came first. It is kept in the word of the wait's front that
  // vtr::callback has for its waiter, which here is in node_.
  [[nodiscard]] bool stopped() const noexcept { return static_cast<bool>(this->waiter); }
  void stop_now() noexcept {
    if (this->give_up())
      this->waiter = std::noop_coroutine();
  }
  static void go_on(vtr::detail::callback_front& to) noexcept {
    auto& self = static_cast<callback_awaiter&>(to);
    if (!self.node_.handle)
      return; // within `begin`: await_ready finds it
    self.unregister();
    self.ex_->post(self.node_);
  }
  static void canceled(io::cancel_registration* r) noexcept {
    auto* self = static_cast<callback_awaiter*>(r);
    self->stop_now(); // an answer unregisters, so there is none
    self->ex_->post(self->node_);
  }
  executor* ex_;
  io::cancel_token stop_;
  schedule_node node_{};
};

// The header comment. Await it at once; `begin` is called here, and not kept.
template <class T = void, begins_callback<T> Begin>
auto callback(executor& ex, io::cancel_token stop, Begin&& begin) {
  return callback_awaiter<T, vtr::detail::undo_of<T, Begin>>(ex, stop, begin);
}

} // namespace vtr::exec
