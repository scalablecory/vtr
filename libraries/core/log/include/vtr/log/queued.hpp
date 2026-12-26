// The queued sink: a sending sink (vtr/log/sink.hpp) behind a queue of its own, so that a
// slow one (the paced console, vtr/log/paced.hpp, at a UART's 115,200 baud) falls behind
// alone. To the drain it is a writing sink: `write` copies the record into the queue at
// once, so the drain frees the logger's ring as fast as its writing sinks take records,
// and those sinks (a display, a live feed) lose nothing to the slow one. A task of the
// sink's own (`run`) sends the queued records, oldest first, through the sending sink.
//
// A full queue refuses the record: the sink counts the drop (`dropped`) and stamps the
// total on each record it queues after it, so the notice "dropped {records} records: this
// sink fell behind" (a `log` warning) goes out through the sending sink where the gap is,
// before the first record queued after it, or, when no record came after the gap, once the
// queue is empty. Nothing waits for room: a record that does not fit is dropped for this
// sink only. A record the sending sink prints nothing for (its `prints`: a console's status
// or aside) is not queued at all, so it takes no slot and is no drop.
//
// The queue's records are the owner's (`slots`, which must outlive the sink; a record is
// 192 bytes): a host takes them from its page heap with the sink. With none (the heap had
// no room) every record is dropped, and the notices alone go out. What a send throws (a
// vtr::failure) the sink counts (`failures`) and pauses `queued_failure_pause` after, as
// the drain does for a sending sink; the record is lost for this sink only.
//
// Everything runs on the drain's core: `write` from the drain, `run` as a task of its
// own on that core's scheduler. Frames: one for run(), plus the sending sink's per send.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/log/message.hpp>
#include <vtr/log/record.hpp>
#include <vtr/log/sink.hpp>
#include <vtr/time/time.hpp>

namespace vtr::log {

// How long the sink waits after a send threw before it sends the next record.
inline constexpr time::duration queued_failure_pause = time::milliseconds(100);

// The notice of the records a queued sink dropped (the header comment);
// examples/hello-web/tests/serial_stall_qemu_test.py matches it: change both.
inline constexpr const site& queued_drop_site =
    site_of<level::warning, cat::log, "dropped {records} records: this sink fell behind">;

// A sending sink `Sink` behind a queue over `slots` (the header comment).
template <sending_sink Sink>
class queued_sink {
public:
  // `slots` must outlive the sink; it may be empty (the header comment).
  queued_sink(Sink sink, std::span<record> slots) noexcept
      : sink_(static_cast<Sink&&>(sink)), slots_(slots) {}
  // Moved only before run() starts (a sink is built, then placed in its logger).
  queued_sink(queued_sink&&) noexcept = default;
  queued_sink& operator=(queued_sink&&) = delete;

  // The drain's: queues a copy of `rec`, or drops it when the queue is full. A record the
  // sending sink says it prints nothing for (its `prints`, where it has one: a console's
  // status or aside) is let go here, so it takes no slot and is no drop.
  void write(const record& rec) noexcept {
    if constexpr (requires(const Sink& s) {
                    { s.prints(rec) } -> std::same_as<bool>;
                  })
      if (!sink_.prints(rec))
        return;
    if (count_ == slots_.size()) {
      ++dropped_;
      return;
    }
    record& slot = slots_[(head_ + count_) % slots_.size()];
    slot = rec;
    slot.drops = static_cast<std::uint32_t>(dropped_);
    ++count_;
    if (waker_ != nullptr)
      waker_->request_cancel();
  }

  // Sends the queued records until `stop` (the header comment). Run it as a task on the
  // drain's core; `sched` must outlive it.
  template <io::timer_service Sched>
  vtr::task<void> run(Sched& sched, io::cancel_token stop);

  // As the sending sink's, for a host that sets the sinks' clocks.
  void set_utc_offset(time::duration utc_minus_monotonic, time::instant since) noexcept
    requires requires(Sink& s) { s.set_utc_offset(utc_minus_monotonic, since); }
  {
    sink_.set_utc_offset(utc_minus_monotonic, since);
  }
  void set_approximate_utc_offset(time::duration utc_minus_monotonic, time::instant since) noexcept
    requires requires(Sink& s) { s.set_approximate_utc_offset(utc_minus_monotonic, since); }
  {
    sink_.set_approximate_utc_offset(utc_minus_monotonic, since);
  }
  void clear_utc_offset(time::instant since) noexcept
    requires requires(Sink& s) { s.clear_utc_offset(since); }
  {
    sink_.clear_utc_offset(since);
  }

  // Records the full queue refused since construction.
  [[nodiscard]] std::uint64_t dropped() const noexcept { return dropped_; }
  // Sends that threw since construction.
  [[nodiscard]] std::uint64_t failures() const noexcept { return failures_; }
  // Records queued and not yet sent whole.
  [[nodiscard]] std::size_t queued() const noexcept { return count_; }
  [[nodiscard]] Sink& sink() noexcept { return sink_; }

private:
  // Takes the queue's wake-up source back however the wait ends.
  struct waker_guard {
    queued_sink* self;
    waker_guard(queued_sink* s, io::cancel_source& src) noexcept : self(s) { s->waker_ = &src; }
    waker_guard(const waker_guard&) = delete;
    waker_guard& operator=(const waker_guard&) = delete;
    ~waker_guard() { self->waker_ = nullptr; }
  };

  // Drops not yet in a notice before `next` (its stamped total past the reported count).
  [[nodiscard]] std::uint32_t unreported_before(const record& next) const noexcept {
    const auto gap = static_cast<std::int32_t>(next.drops - static_cast<std::uint32_t>(reported_));
    return gap > 0 ? static_cast<std::uint32_t>(gap) : 0;
  }
  // Builds the notice of `count` drops at `at` in notice_.
  const record& notice(time::instant at, std::uint64_t count) noexcept {
    notice_.at = at;
    notice_.where = &queued_drop_site;
    notice_.core = 0;
    notice_.op = 0;
    notice_.text_used = 0;
    notice_.drops = 0;
    detail::put_field(notice_, 0, count);
    reported_ += count;
    return notice_;
  }

  Sink sink_;
  std::span<record> slots_;            // the queue's records; the owner's
  std::size_t head_ = 0;               // the oldest queued record's slot
  std::size_t count_ = 0;              // records queued; write adds, run removes
  std::uint64_t dropped_ = 0;          // records refused by a full queue; write counts
  std::uint64_t reported_ = 0;         // of those, in a notice already; run counts
  std::uint64_t failures_ = 0;         // sends that threw; run counts
  io::cancel_source* waker_ = nullptr; // set by run while the queue is empty
  record notice_;                      // the drop notice run sends, built in place
};

template <sending_sink Sink>
template <io::timer_service Sched>
vtr::task<void> queued_sink<Sink>::run(Sched& sched, io::cancel_token stop) {
  while (!stop.requested()) {
    const record* next = nullptr;
    bool queued_record = false;
    if (count_ != 0) {
      const record& oldest = slots_[head_];
      const std::uint32_t gap = unreported_before(oldest);
      if (gap != 0)
        next = &notice(oldest.at, gap);
      else {
        next = &oldest;
        queued_record = true;
      }
    } else if (dropped_ != reported_) {
      next = &notice(sched.now(), dropped_ - reported_);
    } else {
      io::linked_cancel_source wake(stop);
      const waker_guard guard(this, wake.source());
      co_await io::pause_until(sched, time::instant::max(), wake.token());
      continue;
    }
    bool failed = false;
    try {
      co_await sink_.send(*next, stop);
    } catch (const vtr::failure&) {
      failed = true;
    }
    if (queued_record) {
      head_ = (head_ + 1) % slots_.size();
      --count_;
    }
    if (failed) {
      ++failures_;
      co_await io::pause_until(sched, sched.now() + queued_failure_pause, stop);
    }
  }
}

} // namespace vtr::log
