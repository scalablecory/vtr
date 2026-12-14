// Awaiter for operations kept in an op_table (decision 0011). It implements the ownership
// rules once for every completion-based backend:
//   - the buffer moves into the backend's slot when the operation is submitted;
//   - the coroutine is resumed by the backend's poll() through op_table::complete();
//   - a cancel_token request calls Ops::cancel, which asks the backend to finish early;
//   - destroying a suspended awaiter abandons the slot (Ops::cancel, then op_table::abandon);
//     the slot and buffer live on until the terminal completion arrives;
//   - destroying one whose slot completed but which never resumed frees the slot and buffer.
//
// Ops is a stateless policy:
//   using backend_type; using table_type; using params_type; using result_type;
//   static table_type& table(backend_type&);
//   // Start the operation. Return true if it already completed (slot.result is set and the
//   // awaiter will not suspend), false if a completion will arrive later, or an error.
//   static io::result<bool> submit(backend_type&, slot&, const params_type&);
//   static void cancel(backend_type&, slot&);         // must not resume coroutines
//   static result_type finish(backend_type&, slot&);   // build result; move slot.buffer out
//                                                      // (unless slot.retained: leave it)
//   static result_type fail(io::error, vtr::lease&&); // result for an operation never started
// and, for an operation converted to decision 0096 (its failures throw):
//   static bool outcome(io::error) noexcept; // the codes it keeps as values besides
//                                            // canceled and no_buffer_space (is_outcome)
//   static void raise(io::error);            // optional: how the rest throw (a family's
//                                            // mapping, as block.hpp's raise_block_failure)
// With `outcome`, await_resume returns a result_type (an io::completion or io::outcome)
// whose status is a result or a value, and raises every other code (`raise`, else
// raise_failure) after the slot is freed and the buffer released. Without it, every code
// is returned (an implementation not yet converted).
#pragma once

#include <concepts>
#include <coroutine>
#include <utility>
#include <vtr/io/cancel.hpp>
#include <vtr/io/completion.hpp>
#include <vtr/io/error.hpp>
#include <vtr/io/op_table.hpp>

namespace vtr::io {

// Whether the slot_awaiter policy `Ops` throws its failures (it declares `outcome`).
template <class Ops>
concept raising_policy = requires(error e) {
  { Ops::outcome(e) } noexcept -> std::same_as<bool>;
};

template <class Ops>
class slot_awaiter : cancel_registration {
public:
  using backend_type = typename Ops::backend_type;
  using table_type = typename Ops::table_type;
  using slot_type = typename table_type::slot;
  using params_type = typename Ops::params_type;
  using result_type = typename Ops::result_type;

  slot_awaiter(backend_type& b, vtr::lease buf, params_type params, cancel_token t) noexcept
      : backend_(&b), buf_(std::move(buf)), params_(std::move(params)), token_(t) {}
  slot_awaiter(const slot_awaiter&) = delete;
  slot_awaiter& operator=(const slot_awaiter&) = delete;

  ~slot_awaiter() {
    if (!slot_)
      return;
    unregister();
    if (slot_->state == slot_state::pending) {
      Ops::cancel(*backend_, *slot_);
      Ops::table(*backend_).abandon(*slot_);
    } else if (slot_->state == slot_state::completed) {
      // Completed, but the coroutine was destroyed before it resumed (a backend that
      // defers the resumption): the result is dropped and the slot and buffer freed (or
      // kept until the terminal completion, while the backend retains the buffer).
      Ops::table(*backend_).finish_slot(*slot_);
    }
  }

  bool await_ready() noexcept {
    if (token_.requested()) {
      early_ = error::canceled;
      return true;
    }
    return false;
  }

  bool await_suspend(std::coroutine_handle<> h) noexcept {
    auto& table = Ops::table(*backend_);
    slot_ = table.allocate();
    if (!slot_) {
      early_ = error::no_buffer_space;
      return false;
    }
    slot_->buffer = std::move(buf_);
    slot_->waiter = h;
    auto r = Ops::submit(*backend_, *slot_, params_);
    if (!r) {
      buf_ = std::move(slot_->buffer);
      table.release(*slot_);
      slot_ = nullptr;
      early_ = r.error();
      return false;
    }
    if (*r) { // completed inline
      slot_->state = slot_state::completed;
      return false;
    }
    token_.register_callback(*this, &on_cancel);
    return true;
  }

  // Throws (a raising_policy policy only): what raise_failure throws for a code that is not
  // one of the operation's values.
  result_type await_resume() noexcept(!raising_policy<Ops>) {
    unregister();
    if constexpr (raising_policy<Ops>)
      return raise_failures(take(), &is_value, raiser());
    else
      return take();
  }

private:
  result_type take() noexcept {
    if (!slot_)
      return Ops::fail(early_, std::move(buf_));
    VTR_ASSERT(slot_->state == slot_state::completed);
    result_type r = Ops::finish(*backend_, *slot_);
    Ops::table(*backend_).finish_slot(*slot_);
    slot_ = nullptr;
    return r;
  }
  static bool is_value(error e) noexcept { return is_outcome(e) || Ops::outcome(e); }
  static constexpr raise_fn raiser() noexcept {
    if constexpr (requires(error e) { Ops::raise(e); })
      return &Ops::raise;
    else
      return &raise_failure;
  }

  static void on_cancel(cancel_registration* r) noexcept {
    auto* self = static_cast<slot_awaiter*>(r);
    if (self->slot_ && self->slot_->state == slot_state::pending)
      Ops::cancel(*self->backend_, *self->slot_);
  }

  backend_type* backend_;
  slot_type* slot_ = nullptr;
  vtr::lease buf_;
  params_type params_;
  cancel_token token_;
  error early_ = error::io_failure;
};

} // namespace vtr::io
