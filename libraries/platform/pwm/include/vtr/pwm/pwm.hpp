// PWM concepts (decision 0088): a channel whose waveform (period, duty, polarity, enabled)
// changes only at a period boundary, so a running output never emits a runt or a stretched
// pulse, and an apply() that completes when the new waveform is in effect.
//
//  quantize(w)    what the channel would make of w: period and duty rounded to whole
//                 counter ticks (nearest; the duty at most the period). invalid_argument
//                 when w is not a waveform (an enabled one with no period, a duty past its
//                 period); unsupported when it is out of the counter's range or asks for an
//                 inversion the channel lacks. A quantized waveform quantizes to itself.
//  apply(w, t)    makes w (quantized) the channel's waveform: it completes with the
//                 waveform now in effect, at the first period boundary after the driver
//                 wrote it (at once from a disabled channel, which has no period running).
//                 The result says what happened, and the output stays that way until the
//                 next apply: a cancel is a request, not an undo.
//                 A newer apply supersedes one that can still be withdrawn: the older
//                 completes with superseded and never takes effect. A cancel withdraws it:
//                 the waveform in effect stays, and it completes canceled. From the first
//                 register a driver writes for an apply it may take it as past withdrawing
//                 (update_slot::commit()): a cancel is then ignored, a newer apply waits
//                 behind it, and it completes with its waveform, or with the error that kept
//                 the hardware from taking it. A driver that does not say so writes the old
//                 waveform back before the apply completes canceled.
//                 An apply whose awaiter is destroyed still takes effect.
//  current()      the waveform in effect.
//
// The machinery every driver shares is update_slot: the requested, written and in-effect
// waveforms of one channel and the applies waiting on them. A driver's poll() reports what
// the hardware did (commit() before it writes a register it will not write back, written()
// after it loaded the shadow registers, boundary() when they take effect, fail() when they
// cannot) and calls service() until it returns false, which resumes the applies that are
// decided. Nothing is resumed from an interrupt handler or from inside apply() or a cancel.
#pragma once

#include <concepts>
#include <coroutine>
#include <cstdint>
#include <expected>
#include <vtr/io/cancel.hpp>
#include <vtr/io/concepts.hpp>

namespace vtr::pwm {

enum class error : std::uint8_t {
  canceled = 1,
  invalid_argument, // not a waveform, or a channel past the controller's count
  unsupported,      // outside what the channel can produce
  in_use,           // the channel is already bound
  superseded,       // a newer apply replaced this one before it took effect
  timeout,          // the counter never reached a period boundary within its bound
  fault,            // the controller reported an error loading the waveform
  timed_out,        // the limit of io::within ended the wait
};
// `why` in words for the person who runs the program.
[[nodiscard]] constexpr const char* describe(error why) noexcept {
  switch (why) {
  case error::canceled:
    return "canceled";
  case error::invalid_argument:
    return "there is no such channel, or the signal is not a valid one";
  case error::unsupported:
    return "this channel cannot make that signal: check the period";
  case error::in_use:
    return "another part of the program has this channel";
  case error::superseded:
    return "a newer signal took its place";
  case error::timeout:
    return "the counter stands still: does its clock run?";
  case error::fault:
    return "the controller did not take the signal";
  case error::timed_out:
    return "the time that the program gave it was over";
  }
  return "unknown error";
}
template <class T>
using result = std::expected<T, error>;

enum class polarity : std::uint8_t { normal, inverted }; // inverted: active low

// One period of `period_ns`, active for the first `duty_ns` of it. A disabled channel
// holds its inactive level (low, or high when inverted).
struct waveform {
  std::uint32_t period_ns = 0;
  std::uint32_t duty_ns = 0;
  pwm::polarity polarity = polarity::normal;
  bool enabled = false;
  friend constexpr bool operator==(const waveform&, const waveform&) = default;
};

// A counter's ticks of `clock_hz` (at most 1 GHz) for `ns` nanoseconds, rounded to the
// nearest, and back. No 128-bit arithmetic: ns * clock_hz stays under 2^63.
constexpr std::uint64_t to_ticks(std::uint32_t ns, std::uint32_t clock_hz) noexcept {
  return (std::uint64_t{ns} * clock_hz + 500'000'000u) / 1'000'000'000u;
}
constexpr std::uint32_t to_ns(std::uint64_t ticks, std::uint32_t clock_hz) noexcept {
  const std::uint64_t ns = (ticks * 1'000'000'000u + clock_hz / 2) / clock_hz;
  return ns > UINT32_MAX ? UINT32_MAX : static_cast<std::uint32_t>(ns);
}

// The checks and rounding of a counter running at clock_hz whose period may be
// min_ticks..max_ticks. A disabled waveform is only checked (duty within period).
constexpr result<waveform> quantize(const waveform& w, std::uint32_t clock_hz,
                                    std::uint64_t min_ticks, std::uint64_t max_ticks,
                                    bool can_invert = true) noexcept {
  if (w.duty_ns > w.period_ns || (w.enabled && w.period_ns == 0) || clock_hz == 0 ||
      clock_hz > 1'000'000'000u)
    return std::unexpected(error::invalid_argument);
  if (w.polarity == polarity::inverted && !can_invert)
    return std::unexpected(error::unsupported);
  if (!w.enabled)
    return w;
  const std::uint64_t p = to_ticks(w.period_ns, clock_hz);
  if (p < min_ticks || p > max_ticks)
    return std::unexpected(error::unsupported);
  std::uint64_t d = to_ticks(w.duty_ns, clock_hz);
  if (d > p)
    d = p;
  waveform q = w;
  q.period_ns = to_ns(p, clock_hz);
  q.duty_ns = to_ns(d, clock_hz);
  if (q.duty_ns > q.period_ns)
    q.duty_ns = q.period_ns;
  return q;
}

class apply_awaiter;

// One channel's waveforms and the applies waiting on them. Single core: the driver's poll
// and the applying tasks run on one core; an interrupt handler never touches it.
class update_slot {
public:
  update_slot() noexcept : update_slot(waveform{}) {}
  explicit update_slot(waveform initial) noexcept
      : current_{initial, 0}, target_{initial, 0}, written_{initial, 0} {}
  update_slot(const update_slot&) = delete;
  update_slot& operator=(const update_slot&) = delete;
  inline ~update_slot();

  [[nodiscard]] const waveform& current() const noexcept { return current_.w; }

  // --- the driver's side ----------------------------------------------------------------
  // The shadow registers must be loaded with target(): a new apply, a cancel's restore, or
  // a rewrite after a failure.
  // False from commit() to boundary() or fail(): what came since waits behind.
  [[nodiscard]] bool dirty() const noexcept { return dirty_ && !committed_; }
  // The waveform to load; the committed one from commit() to boundary() or fail().
  [[nodiscard]] const waveform& target() const noexcept {
    return committed_ ? written_.w : target_.w;
  }
  // The driver is about to write the first register for target() and will not take it back:
  // neither a cancel nor a newer apply does until boundary() or fail(). Called when dirty(),
  // in the poll that writes; a driver that can restore the old waveform leaves it out.
  void commit() noexcept {
    written_ = target_;
    dirty_ = false;
    committed_ = partial_ = true;
  }
  [[nodiscard]] bool committed() const noexcept { return committed_; }
  // The shadow registers now hold target().
  void written() noexcept {
    if (!committed_) {
      written_ = target_;
      dirty_ = false;
    }
    partial_ = false;
  }
  // Whether a boundary would change the waveform (the shadow differs from what is in
  // effect): a driver with nothing pending need not watch for boundaries.
  [[nodiscard]] bool changing() const noexcept { return written_.seq != current_.seq; }
  // A period boundary passed: what the shadow registers held is now in effect. One between
  // commit() and written() changes nothing here: the registers do not hold target() yet.
  inline void boundary() noexcept;
  // The hardware cannot take the waveform (a load error, no counter clock): every apply
  // waiting completes with e, and the waveform in effect is to be written again.
  inline void fail(error e) noexcept;
  // Resumes one decided apply; true if it did. Called from poll() until false.
  inline bool service() noexcept;
  // Whether service() has something to do before the next boundary: an apply that is
  // decided, or a cancel it has not acted on. A driver's next_due() is then now, whatever
  // the channel waits for: neither a cancel nor a newer apply wakes the loop.
  [[nodiscard]] inline bool due() const noexcept;
  [[nodiscard]] bool waiting() const noexcept { return head_ != nullptr; }

private:
  friend class apply_awaiter;
  struct tagged {
    waveform w;
    std::uint64_t seq;
  };
  inline bool decide(apply_awaiter& a) noexcept;

  // The waveform in effect; the last asked for, or a restore of the one before it; and the
  // one the shadow registers hold (while committed_: hold, or are being given).
  tagged current_, target_, written_;
  std::uint64_t next_seq_ = 0;
  bool dirty_ = false;     // target_ is to be loaded, once nothing is committed
  bool committed_ = false; // written_ will take effect or fail: commit() to its boundary
  bool partial_ = false;   // committed_, and not all of written_ is in the registers
  apply_awaiter* head_ = nullptr;
};

// The awaiter apply() returns. Not copyable or movable: await it where it is made. Holds
// an intrusive link in the slot and a registration in the cancel token, both removed by
// its destructor; nothing else across co_await.
class apply_awaiter : io::cancel_registration {
public:
  // `q` is the quantized waveform, or the error quantize() gave.
  apply_awaiter(update_slot& s, result<waveform> q, io::cancel_token t) noexcept
      : slot_(&s), token_(t), result_(q) {}
  apply_awaiter(const apply_awaiter&) = delete;
  apply_awaiter& operator=(const apply_awaiter&) = delete;
  ~apply_awaiter() {
    unregister();
    unlink(); // abandoned: the waveform, if still the target, takes effect regardless
  }

  bool await_ready() noexcept {
    if (!result_)
      return true;
    if (token_.requested()) {
      result_ = std::unexpected(error::canceled);
      return true;
    }
    return false;
  }
  void await_suspend(std::coroutine_handle<> h) noexcept {
    handle_ = h;
    w_ = *result_;
    seq_ = ++slot_->next_seq_;
    slot_->target_ = {w_, seq_};
    slot_->dirty_ = true;
    next_ = slot_->head_;
    slot_->head_ = this;
    linked_ = true;
    token_.register_callback(*this, &on_cancel);
  }
  result<waveform> await_resume() noexcept {
    unregister();
    return result_;
  }

private:
  friend class update_slot;
  static void on_cancel(io::cancel_registration* r) noexcept {
    static_cast<apply_awaiter*>(r)->cancel_requested_ = true;
  }
  void unlink() noexcept {
    if (!linked_ || slot_ == nullptr)
      return;
    for (apply_awaiter** p = &slot_->head_; *p != nullptr; p = &(*p)->next_)
      if (*p == this) {
        *p = next_;
        break;
      }
    linked_ = false;
  }

  update_slot* slot_;
  io::cancel_token token_;
  result<waveform> result_;
  waveform w_{};
  std::uint64_t seq_ = 0;
  apply_awaiter* next_ = nullptr;
  std::coroutine_handle<> handle_{};
  bool linked_ = false;
  bool cancel_requested_ = false;
  bool took_effect_ = false;
  error forced_{};
};

inline update_slot::~update_slot() {
  for (apply_awaiter* a = head_; a != nullptr; a = a->next_) {
    a->slot_ = nullptr; // the waiter is never resumed and does not touch the slot
    a->linked_ = false;
  }
}

inline void update_slot::boundary() noexcept {
  if (partial_)
    return;
  if (target_.seq == current_.seq) { // a restore that came too late: this is in effect
    target_ = written_;
    dirty_ = false;
  }
  committed_ = false;
  current_ = written_;
  for (apply_awaiter* a = head_; a != nullptr; a = a->next_)
    if (a->seq_ == current_.seq)
      a->took_effect_ = true;
}

inline void update_slot::fail(error e) noexcept {
  for (apply_awaiter* a = head_; a != nullptr; a = a->next_)
    if (!a->took_effect_ && a->forced_ == error{})
      a->forced_ = e;
  committed_ = partial_ = false;
  target_ = current_;
  dirty_ = true;
}

// Is `a` decided? Sets its result when it is.
inline bool update_slot::decide(apply_awaiter& a) noexcept {
  if (a.took_effect_) { // in effect at a boundary, even if replaced or canceled since
    a.result_ = a.w_;
    return true;
  }
  if (a.forced_ != error{}) {
    a.result_ = std::unexpected(a.forced_);
    return true;
  }
  if (a.cancel_requested_) {
    if (target_.seq == a.seq_) { // still the one to load: load what is in effect instead
      target_ = current_;        // which boundary() drops, if another apply takes effect first
      dirty_ = true;
    }
    if (written_.seq == a.seq_)
      return false; // still in the shadow registers: wait for the restore to be loaded
    a.result_ = std::unexpected(error::canceled);
    return true;
  }
  if (target_.seq != a.seq_ && written_.seq != a.seq_) { // replaced, and out of the hardware
    a.result_ = std::unexpected(error::superseded);
    return true;
  }
  return false;
}

// What decide() would answer, and whether it has a restore to ask for.
inline bool update_slot::due() const noexcept {
  for (const apply_awaiter* a = head_; a != nullptr; a = a->next_) {
    if (a->took_effect_ || a->forced_ != error{})
      return true;
    const bool wanted = target_.seq == a->seq_, held = written_.seq == a->seq_;
    if (a->cancel_requested_ ? wanted || !held : !wanted && !held)
      return true;
  }
  return false;
}

inline bool update_slot::service() noexcept {
  for (apply_awaiter** p = &head_; *p != nullptr; p = &(*p)->next_) {
    apply_awaiter* a = *p;
    if (!decide(*a))
      continue;
    *p = a->next_;
    a->linked_ = false;
    a->handle_.resume();
    return true;
  }
  return false;
}

// A PWM channel (see the top of this file). Move-only; destroying it frees the channel and
// leaves the output as it is.
template <class C>
concept channel =
    std::movable<C> && requires(C& c, const C& cc, const waveform& w, io::cancel_token t) {
      { cc.quantize(w) } noexcept -> std::same_as<result<waveform>>;
      { c.apply(w, t) } -> io::awaiter_of<result<waveform>>;
      { cc.current() } noexcept -> std::same_as<waveform>;
    };

// A controller: attach(n) binds channel n (invalid_argument past its count, in_use when
// bound). Completions come from poll().
template <class C>
concept controller = io::event_source<C> && requires(C& c, std::uint32_t n) {
  typename C::channel_type;
  requires channel<typename C::channel_type>;
  { c.attach(n) } noexcept -> std::same_as<result<typename C::channel_type>>;
};

} // namespace vtr::pwm
