// Cooperative cancellation for one core (no atomics).
//
// A cancel_source owns the request; cancel_tokens observe it; a cancel_registration runs a
// callback when cancellation is requested. Callbacks run synchronously inside
// request_cancel() and therefore must not resume coroutines: they ask the backend to stop
// the operation, and the backend delivers the terminal completion from its own poll.
// Cancellation is a request, not reclamation: the operation still completes (possibly with
// error::canceled), and only then is its buffer returned.
#pragma once

#include <vtr/core/intrusive.hpp>

namespace vtr::io {

class cancel_source;

class cancel_registration : list_hook {
public:
  using callback_fn = void (*)(cancel_registration* self) noexcept;

  cancel_registration() noexcept = default;
  cancel_registration(const cancel_registration&) = delete;
  cancel_registration& operator=(const cancel_registration&) = delete;
  ~cancel_registration() { unregister(); }

  inline void unregister() noexcept;
  [[nodiscard]] bool registered() const noexcept { return linked(); }

private:
  friend class cancel_source;
  friend class cancel_token;
  friend class intrusive_list<cancel_registration>;
  callback_fn fn_ = nullptr;
};

class cancel_token {
public:
  cancel_token() noexcept = default;
  [[nodiscard]] bool can_be_canceled() const noexcept { return src_ != nullptr; }
  [[nodiscard]] inline bool requested() const noexcept;

  // Registers `fn` to run on cancellation. Returns false (and does not register) if
  // cancellation was already requested or the token can never be canceled.
  inline bool register_callback(cancel_registration& r,
                                cancel_registration::callback_fn fn) const noexcept;

private:
  friend class cancel_source;
  explicit cancel_token(cancel_source* s) noexcept : src_(s) {}
  cancel_source* src_ = nullptr;
};

class cancel_source {
public:
  cancel_source() noexcept = default;
  cancel_source(const cancel_source&) = delete;
  cancel_source& operator=(const cancel_source&) = delete;
  ~cancel_source() {
    // Registrations must not outlive the source.
    VTR_ASSERT(regs_.empty());
  }

  [[nodiscard]] cancel_token token() noexcept { return cancel_token(this); }
  [[nodiscard]] bool requested() const noexcept { return requested_; }

  // Idempotent. Runs every registered callback once, in registration order.
  void request_cancel() noexcept {
    if (requested_)
      return;
    requested_ = true;
    while (auto* r = regs_.pop_front())
      r->fn_(r);
  }

  // Makes the source reusable (only when no registrations remain).
  void reset() noexcept {
    VTR_ASSERT(regs_.empty());
    requested_ = false;
  }

private:
  friend class cancel_token;
  friend class cancel_registration;
  intrusive_list<cancel_registration> regs_;
  bool requested_ = false;
};

// A source that is also canceled when `parent` is (for combining a caller's token with a
// local deadline).
class linked_cancel_source : cancel_registration {
public:
  explicit linked_cancel_source(cancel_token parent) noexcept {
    if (parent.requested())
      src_.request_cancel();
    else
      parent.register_callback(*this, &fire);
  }
  ~linked_cancel_source() { unregister(); }
  cancel_source& source() noexcept { return src_; }
  cancel_token token() noexcept { return src_.token(); }

private:
  static void fire(cancel_registration* r) noexcept {
    static_cast<linked_cancel_source*>(r)->src_.request_cancel();
  }
  cancel_source src_;
};

inline bool cancel_token::requested() const noexcept { return src_ && src_->requested_; }

inline bool cancel_token::register_callback(cancel_registration& r,
                                            cancel_registration::callback_fn fn) const noexcept {
  if (!src_ || src_->requested_)
    return false;
  r.fn_ = fn;
  src_->regs_.push_back(r);
  return true;
}

inline void cancel_registration::unregister() noexcept {
  if (linked())
    intrusive_list<cancel_registration>::erase(*this);
}

} // namespace vtr::io
