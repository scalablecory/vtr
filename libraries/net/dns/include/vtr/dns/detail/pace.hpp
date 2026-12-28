// How fast questions leave. A thousand in one instant overrun a queue on their way (a network
// card's, a router's), and whoever lost one asks again seconds later, together with all the
// others that did. So `burst` of them may leave at once, and one more after each `gap`; what was
// not used comes back at that rate, up to `burst`. A program that asks fewer never waits.
//
// Who has to wait stands in a line, and only the first looks at the clock. One that goes away
// (canceled, or its frame destroyed) has used nothing, and those behind it move up.
//
// This is a rate and no resource: the wait ends at a time that is known (decision 0124).
// It belongs to one core.
#pragma once

#include <cstdint>
#include <vtr/core/intrusive.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/time/time.hpp>

namespace vtr::dns::detail {

// Of a machine's questions. dnsmasq, the name server of many routers, takes 150 questions at once
// unless it is told otherwise (its manual, dns-forward-max) and refuses more.
struct usual_pace {
  static constexpr std::int64_t burst = 64;
  static constexpr time::duration gap = time::microseconds(500);
};

template <class Pace>
class pace {
public:
  pace() noexcept = default;
  pace(const pace&) = delete;
  pace& operator=(const pace&) = delete;
  ~pace() { VTR_ASSERT(line_.empty()); }

  // One question that wants to leave: its place in the line, until it does or is gone.
  class turn : public auto_unlink_hook {
  public:
    explicit turn(pace& of) noexcept : of_(&of) { of.line_.push_back(*this); }
    turn(const turn&) = delete;
    turn& operator=(const turn&) = delete;
    ~turn() {
      if (of_ != nullptr)
        leave();
    }

    // Whether the question leaves now, which counts it: asked until it says yes, and not again.
    bool may_leave(time::instant now) noexcept {
      if (!is_first() || now < of_->next())
        return false;
      of_->used_until_ = (of_->used_until_ < now ? now : of_->used_until_) + Pace::gap;
      leave();
      return true;
    }
    // When to ask again, unless it is woken before.
    [[nodiscard]] time::instant wait_until() const noexcept {
      return is_first() ? of_->next() : time::instant::max();
    }
    // While it lives, `wake` is canceled when this question has become the first.
    class waiting {
    public:
      waiting(turn& who, io::cancel_source& wake) noexcept : who_(&who) { who.wake_ = &wake; }
      waiting(const waiting&) = delete;
      waiting& operator=(const waiting&) = delete;
      ~waiting() { who_->wake_ = nullptr; }

    private:
      turn* who_;
    };

  private:
    [[nodiscard]] bool is_first() const noexcept { return &of_->line_.front() == this; }
    void leave() noexcept {
      pace& of = *of_;
      const bool was_first = is_first();
      of_ = nullptr;
      intrusive_list<turn>::erase(*this);
      if (was_first && !of.line_.empty())
        if (io::cancel_source* const wake = of.line_.front().wake_)
          wake->request_cancel();
    }
    pace* of_; // null once the question has left
    io::cancel_source* wake_ = nullptr;
  };

private:
  // When the next question may leave: `burst` of them are ahead of the rate at most.
  [[nodiscard]] time::instant next() const noexcept {
    return used_until_ - Pace::gap * (Pace::burst - 1);
  }
  // What has left would have lasted until then at one question each `gap`.
  time::instant used_until_ = time::instant::min();
  intrusive_list<turn> line_;
};

} // namespace vtr::dns::detail
