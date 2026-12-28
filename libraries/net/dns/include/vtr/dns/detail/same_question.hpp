// Lookups that ask the same thing at the same time: one asks the servers, and the others get its
// answer. A program that opens a hundred connections to one host so sends one question. It is not
// only cheaper: a forged answer has to fit any one of the questions for a name that are out
// (RFC 5452 5), so a hundred of them would make it a hundred times as likely.
//
// When the one that asks ends without an answer for all (it was canceled, threw, or its frame was
// destroyed), the question passes to the one that has waited longest, before anything else runs: a
// lookup that begins then finds it taken and waits behind. So one that is patient is never
// overtaken by those that come again and again with less patience, and nobody waits twice.
//
// That a server did not answer in time, or that this machine had no socket, says nothing to one
// that has only just come. Such a failure is for those that have waited as long; the first of the
// others asks anew.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vtr/core/intrusive.hpp>
#include <vtr/dns/resolver.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/time/time.hpp>

namespace vtr::dns::detail {

class same_questions {
public:
  // One that joined so little later than the asker began has waited as long as it.
  static constexpr time::duration as_long = time::seconds(1);

  // One lookup's part in a question: it asks, or it waits for the one that does. `host` outlives
  // it, and all are gone before `of`.
  class lookup : public auto_unlink_hook {
  public:
    lookup(same_questions& of, std::string_view host, std::uint16_t type,
           time::instant now) noexcept
        : of_(&of), host_(host), type_(type), network_(of.network_), since_(now) {}
    lookup(const lookup&) = delete;
    lookup& operator=(const lookup&) = delete;
    ~lookup() { pass_on(); }

    // It asks from now on, and others may join it. Also for one that took the question over.
    void asks(time::instant now) noexcept {
      since_ = now;
      if (!linked())
        of_->asking_.push_back(*this);
    }
    // `other` waits for what this one is told. `wake` is canceled when it is told too, or has taken
    // the question over.
    void join(lookup& other, io::cancel_source& wake) noexcept {
      other.wake_ = &wake;
      others_.push_back(other);
    }
    // What the asker was told, for one that joined; none while it waits, and when it is to ask.
    [[nodiscard]] const std::optional<result>& told() const noexcept { return told_; }
    // Until when the servers' failure is remembered that ended the question before this lookup
    // took it over: they are not to be asked before (RFC 9520 3.2). In the past without one.
    [[nodiscard]] time::instant not_before() const noexcept { return not_before_; }

    // Tells those that wait; for whom a failure says nothing, the question goes on.
    void tell(const result& found, time::instant now) noexcept {
      const bool for_all = found.code != status::timed_out && found.code != status::no_resources;
      for (auto at = others_.begin(); at != others_.end();) {
        lookup& each = *at;
        ++at;
        if (!for_all && each.since_ > since_ + as_long)
          continue;
        intrusive_list<lookup>::erase(each);
        each.told_ = found;
        each.wake_->request_cancel();
      }
      // One that is remembered for longer has happened again and again: it is told as it is.
      if (found.expires <= now + as_long)
        not_before_ = found.expires;
      pass_on();
    }

  private:
    friend class same_questions;
    void pass_on() noexcept {
      lookup* const heir = others_.pop_front();
      if (heir == nullptr)
        return;
      while (lookup* const each = others_.pop_front())
        heir->others_.push_back(*each);
      heir->not_before_ = not_before_;
      if (linked()) // no longer the one to join
        intrusive_list<lookup>::erase(*this);
      of_->asking_.push_back(*heir);
      heir->wake_->request_cancel();
    }

    same_questions* of_;
    std::string_view host_;
    std::uint16_t type_;
    std::uint32_t network_;
    time::instant since_;                             // it has asked, or waited
    time::instant not_before_ = time::instant::min(); // passes on with the question
    io::cancel_source* wake_ = nullptr;               // of one that joined
    std::optional<result> told_;
    intrusive_list<lookup> others_; // in the order that they came
  };

  // The lookup that asks the same; null without one.
  [[nodiscard]] lookup* find(std::string_view host, std::uint16_t type) noexcept {
    for (lookup& each : asking_)
      if (each.type_ == type && each.network_ == network_ && same_name(each.host_, host))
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

  intrusive_list<lookup> asking_;
  std::uint32_t network_ = 0; // counts other_network
};

} // namespace vtr::dns::detail
