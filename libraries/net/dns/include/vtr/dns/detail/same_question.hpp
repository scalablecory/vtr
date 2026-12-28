// Lookups that ask the same thing at the same time: one asks the servers, and the others get its
// answer. A program that opens a hundred connections to one host so sends one question. It is not
// only cheaper: a forged answer has to fit any one of the questions for a name that are out
// (RFC 5452 5), so a hundred of them would make it a hundred times as likely.
//
// When the one that asks ends without an answer for all (it was canceled, threw, or its frame was
// destroyed), those that wait for it look again: the one that has waited longest asks anew.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vtr/core/intrusive.hpp>
#include <vtr/dns/resolver.hpp>
#include <vtr/io/cancel.hpp>

namespace vtr::dns::detail {

class same_questions {
public:
  // A lookup that waits for what another one is told. `wake` is canceled when `told` is there, or
  // when it has to look again, and is on no list then.
  struct waiting : auto_unlink_hook {
    explicit waiting(io::cancel_source& to_wake) noexcept : wake(&to_wake) {}
    io::cancel_source* wake;
    std::optional<result> told;
  };
  // The question of the lookup that asks. `host` outlives it, and all are gone before `of`.
  class asked : public auto_unlink_hook {
  public:
    asked(same_questions& of, std::string_view host, std::uint16_t type) noexcept
        : host_(host), type_(type), network_(of.network_) {
      of.asked_.push_back(*this);
    }
    asked(const asked&) = delete;
    asked& operator=(const asked&) = delete;
    ~asked() { end(nullptr); }
    void join(waiting& other) noexcept { others_.push_back(other); }
    // Tells all who wait.
    void tell(const result& found) noexcept { end(&found); }

  private:
    friend class same_questions;
    void end(const result* found) noexcept {
      while (waiting* const each = others_.pop_front()) {
        if (found != nullptr)
          each->told = *found;
        each->wake->request_cancel();
      }
    }
    std::string_view host_;
    std::uint16_t type_;
    std::uint32_t network_;
    intrusive_list<waiting> others_;
  };

  // The same question of another lookup; null when nobody asks it.
  [[nodiscard]] asked* find(std::string_view host, std::uint16_t type) noexcept {
    for (asked& each : asked_)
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

  intrusive_list<asked> asked_;
  std::uint32_t network_ = 0; // counts other_network
};

} // namespace vtr::dns::detail
