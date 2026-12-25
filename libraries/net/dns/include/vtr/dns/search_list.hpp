// The suffixes that a machine's settings give for short names: with "office.example",
// `printer` is looked for as printer.office.example (RFC 1123 6.1.4.3).
//
// Only a name without a dot is completed. One with a dot goes out as it was written, or a
// mistyped www.example.com would be asked for as www.example.com.office.example, a name that
// whoever runs that domain can answer (RFC 1535). A dot at the end, `printer.`, says that the
// name is whole.
#pragma once

#include <array>
#include <cstddef>
#include <span>
#include <string_view>
#include <vtr/dns/host_text.hpp>
#include <vtr/dns/hosts.hpp>
#include <vtr/dns/message.hpp>

namespace vtr::dns {

// Up to `most` suffixes, copied: 1.5 KB.
class search_list {
public:
  static constexpr std::size_t most = 6;

  // Takes these in place of those it has. One that is no domain's name, or is there already,
  // is left out, and so are those past `most`.
  void set(std::span<const std::string_view> suffixes) noexcept {
    count_ = 0;
    for (const std::string_view each : suffixes) {
      const host_text copy(detail::without_root(each));
      name parsed;
      if (copy.c_str() && parsed.assign(copy.c_str()) && !has(copy.view()) && count_ < most)
        suffixes_[count_++] = copy;
    }
  }

  [[nodiscard]] std::size_t size() const noexcept { return count_; }
  // The suffix, without a dot at either end. Until the next set.
  [[nodiscard]] std::string_view operator[](std::size_t i) const noexcept {
    return suffixes_[i].view();
  }

  // Whether `host` is one of those that are completed: without a dot, and not empty.
  [[nodiscard]] static constexpr bool completes(std::string_view host) noexcept {
    return !host.empty() && !host.contains('.');
  }
  // `host` with suffix number `at`; c_str() is null when that is too long for a name.
  [[nodiscard]] host_text complete(std::string_view host, std::size_t at) const noexcept {
    return {host, suffixes_[at].view()};
  }
  // Whether `host` is one of the suffixes or a name under one: a name of this machine's own
  // network.
  [[nodiscard]] bool covers(std::string_view host) const noexcept {
    for (std::size_t i = 0; i < count_; ++i)
      if (detail::is_under(host, suffixes_[i].view()))
        return true;
    return false;
  }

private:
  [[nodiscard]] bool has(std::string_view suffix) const noexcept {
    for (std::size_t i = 0; i < count_; ++i)
      if (detail::same_letters(suffixes_[i].view(), suffix))
        return true;
    return false;
  }

  std::array<host_text, most> suffixes_{};
  std::size_t count_ = 0;
};

} // namespace vtr::dns
