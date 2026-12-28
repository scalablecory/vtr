// Lookups that ask the same thing at the same time: they share one question, and all get its
// answer. A program that opens a hundred connections to one host so sends one packet. It is not
// only cheaper: a forged answer has to fit any one of the questions for a name that are out
// (RFC 5452 5), so a hundred of them would make it a hundred times as likely.
//
// The question belongs to none of them. It is a coroutine of its own, `asking`, which the first
// lookup starts and none awaits, as the children of a racing connect are (race.hpp). So it goes on
// with its port, its ID, the time that it has waited and its connection when the lookup that began
// it ends: one after another, lookups with less patience than the server needs still bring the
// answer about. The last one that leaves ends it: a canceled one waits for its end, and one whose
// frame is destroyed destroys it.
//
// That a server did not answer in time, or that this machine had no socket, says little to a
// lookup that has only just come. Such a failure is for those that have waited for half of the
// question's time at least; for the others it is asked once more. By then they have waited for all
// of it, so nobody waits for a third one.
#pragma once

#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <optional>
#include <string_view>
#include <utility>
#include <vtr/core/intrusive.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/coro/async_frame.hpp>
#include <vtr/coro/frame.hpp>
#include <vtr/dns/host_text.hpp>
#include <vtr/dns/resolver.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/time/time.hpp>

namespace vtr::dns::detail {

// The questions of one resolver that are open. They, and the lookups, are gone before it.
class same_questions {
public:
  class lookup;

  // One question, in the promise of the coroutine that asks it.
  class question : public auto_unlink_hook {
  public:
    // A failure that is remembered for longer has happened again and again: it is told as it is.
    static constexpr time::duration worth_waiting = time::seconds(1);

    question(same_questions& of, const host_text& host, std::uint16_t type) noexcept
        : host_(host), type_(type), network_(of.network_) {
      of.asking_.push_back(*this);
    }
    question(const question&) = delete;
    question& operator=(const question&) = delete;
    ~question() { VTR_ASSERT(waiting_.empty()); }

    [[nodiscard]] const char* host() const noexcept { return host_.c_str(); }
    [[nodiscard]] std::uint16_t type() const noexcept { return type_; }
    // Requested when the last lookup has left.
    [[nodiscard]] io::cancel_token stop() noexcept { return stop_.token(); }
    [[nodiscard]] bool wanted() const noexcept { return !waiting_.empty(); }

    // Tells those that wait what was found by a question that `began` then. Gives when it may be
    // asked again for those to whom that says nothing: not while the servers' failure is
    // remembered (RFC 9520 3.2).
    time::instant tell(const result& found, time::instant began, time::instant now) noexcept;
    // What the question threw is for the one that has waited longest.
    void threw(std::exception_ptr what) noexcept;

  private:
    friend class same_questions;
    friend struct asking;

    host_text host_;
    std::uint16_t type_;
    std::uint32_t network_;
    intrusive_list<lookup> waiting_; // in the order that they came
    lookup* closer_ = nullptr;       // the last that left, which waits for the end
    io::cancel_source stop_;
    std::coroutine_handle<> asks_; // the coroutine
  };

  // One lookup's part in a question, from its start until it is told, or leaves.
  class lookup : public auto_unlink_hook {
  public:
    // `wake` is canceled when there is something to take.
    lookup(question& of, time::instant now, io::cancel_source& wake) noexcept
        : of_(&of), since_(now), wake_(&wake) {
      of.waiting_.push_back(*this);
    }
    lookup(const lookup&) = delete;
    lookup& operator=(const lookup&) = delete;
    // The frame is destroyed while it waits, or it was told.
    ~lookup() {
      if (of_ != nullptr && leaves_last())
        of_->asks_.destroy();
    }

    // It waits no more. Whether it was the last: then the question ends, and `wake`, which
    // outlives this object or its next call, is canceled when it has.
    [[nodiscard]] bool leave(io::cancel_source& wake) noexcept {
      if (of_ == nullptr)
        return false;
      if (!leaves_last()) {
        of_ = nullptr;
        return false;
      }
      intrusive_list<question>::erase(*of_); // nobody joins it now
      of_->closer_ = this;
      wake_ = &wake;
      of_->stop_.request_cancel();
      return true;
    }
    // What it was told; none while it waits and when it has left. Throws what the question threw,
    // when that is its to have.
    [[nodiscard]] const std::optional<result>& told() const {
      if (threw_)
        std::rethrow_exception(threw_);
      return told_;
    }

  private:
    friend class question;
    friend struct asking;

    // Whether nobody is left who waits for the question.
    bool leaves_last() noexcept {
      if (linked())
        intrusive_list<lookup>::erase(*this);
      return of_->waiting_.empty();
    }
    // Off the list, and awake.
    void take_leave() noexcept {
      intrusive_list<lookup>::erase(*this);
      of_ = nullptr;
      wake_->request_cancel();
    }

    question* of_; // null once it was told, or has left
    time::instant since_;
    io::cancel_source* wake_;
    std::optional<result> told_;
    std::exception_ptr threw_;
  };

  // The question that asks the same; null without one.
  [[nodiscard]] question* find(std::string_view host, std::uint16_t type) noexcept {
    for (question& each : asking_)
      if (each.type_ == type && each.network_ == network_ && same_name(each.host_.view(), host))
        return &each;
    return nullptr;
  }
  // From now on nobody joins a question that was asked before: other servers may say other things.
  void other_network() noexcept { ++network_; }

private:
  static constexpr char lower(char c) noexcept {
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c + ('a' - 'A')) : c;
  }
  // As texts, but for the case of letters (RFC 4343 3).
  static constexpr bool same_name(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size())
      return false;
    for (std::size_t i = a.size(); i-- != 0;) // from the back: crowds of names differ there
      if (lower(a[i]) != lower(b[i]))
        return false;
    return true;
  }

  intrusive_list<question> asking_;
  std::uint32_t network_ = 0; // counts other_network
};

inline time::instant same_questions::question::tell(const result& found, time::instant began,
                                                    time::instant now) noexcept {
  const bool for_all = (found.code != status::timed_out && found.code != status::no_resources) ||
                       found.expires > now + worth_waiting;
  for (auto at = waiting_.begin(); at != waiting_.end();) {
    lookup& each = *at;
    ++at;
    if (!for_all && (now - each.since_) * 2 < now - began)
      continue;
    each.told_ = found;
    each.take_leave();
  }
  return found.expires;
}

inline void same_questions::question::threw(std::exception_ptr what) noexcept {
  if (waiting_.empty())
    return;
  lookup& first = waiting_.front();
  first.threw_ = std::move(what);
  first.take_leave();
}

// The coroutine that asks a question: a member of who has the resolver, called with the
// same_questions, the host and the type. It starts when its first lookup has joined, and frees its
// own frame at its end. By then nobody waits for it but a lookup that ended it.
struct asking {
  // The link, in a base of its own: with two empty bases before it, the Microsoft ABI would not
  // put it first.
  struct linked : async_linked {
    unsigned char* link = nullptr; // the promise's address plus async_end_tag: a walk ends here
  };
  struct promise_type : linked, ::vtr::detail::frame_allocation, same_questions::question {
    template <class Self>
    promise_type(Self& /*asks*/, same_questions& of, const host_text& host,
                 std::uint16_t type) noexcept
        : question(of, host, type) {
      asks_ = std::coroutine_handle<promise_type>::from_promise(*this);
      VTR_ASSERT(static_cast<void*>(static_cast<asking::linked*>(this)) ==
                 static_cast<void*>(this));
      link = reinterpret_cast<unsigned char*>(this) + async_end_tag;
    }
    asking get_return_object() noexcept { return {this}; }
    std::suspend_always initial_suspend() noexcept { return {}; }
    struct final_awaiter {
      bool await_ready() noexcept { return false; }
      void await_suspend(std::coroutine_handle<promise_type> self) noexcept {
        same_questions::lookup* const closer = self.promise().closer_;
        self.destroy();
        if (closer != nullptr) {
          closer->of_ = nullptr;
          closer->wake_->request_cancel();
        }
      }
      void await_resume() noexcept {}
    };
    final_awaiter final_suspend() noexcept { return {}; }
    void return_void() noexcept {}
    void unhandled_exception() noexcept { vtr::panic("a question let an exception escape"); }
  };
  // Gives the coroutine its own question.
  struct itself {
    same_questions::question* is = nullptr;
    bool await_ready() const noexcept { return false; }
    bool await_suspend(std::coroutine_handle<promise_type> self) noexcept {
      is = &self.promise();
      return false;
    }
    same_questions::question& await_resume() const noexcept { return *is; }
  };

  // Runs it to its first wait, or its end.
  void start() const noexcept { std::coroutine_handle<promise_type>::from_promise(*asks).resume(); }
  promise_type* asks;
};
// The link is where the walk reads a header's continuation (async_frame.hpp), as `linked` is at the
// promise's start: asserted when one is made, since the promise is of no standard layout.
static_assert(offsetof(asking::linked, link) == offsetof(async_frame, continuation));
static_assert(alignof(asking::promise_type) > async_end_tag);

} // namespace vtr::dns::detail
