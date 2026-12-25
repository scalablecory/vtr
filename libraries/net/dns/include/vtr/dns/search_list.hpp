// The suffixes that a machine's settings give for short names: with "office.example",
// `printer` is looked for as printer.office.example (RFC 1123 6.1.4.3).
//
// A short name has fewer dots than `ndots`, which is 1 unless whoever set the machine up wrote
// another number (resolv.conf(5)). Other names go out as they were written, or a mistyped
// www.example.com would be asked for as www.example.com.office.example, a name that whoever
// runs that domain can answer (RFC 1535). A dot at the end, `printer.`, says that the name is
// whole.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vtr/dns/host_text.hpp>
#include <vtr/dns/hosts.hpp>
#include <vtr/dns/message.hpp>

namespace vtr::dns {

// What a name is asked for as, and in which order.
enum class search_order : std::uint8_t {
  as_written,    // alone: it is whole
  list_first,    // with each suffix, and then as it was written
  written_first, // as it was written, and then with each suffix: a bare name under `ndots:0`
};

// Up to `most` suffixes, copied, 1.5 KB, and the number of dots that make a name whole.
class search_list {
public:
  static constexpr std::size_t most = 6;

  // Takes these, a range of texts, in place of those it has. One that is no domain's name, or
  // is there already, is left out, and so are those past `most`.
  void set(const auto& suffixes, std::uint8_t ndots = 1) noexcept {
    ndots_ = ndots;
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

  [[nodiscard]] search_order order(std::string_view host) const noexcept {
    if (host.empty() || host.ends_with('.'))
      return search_order::as_written;
    std::size_t dots = 0;
    for (const char c : host)
      dots += c == '.';
    if (dots < ndots_)
      return search_order::list_first;
    return dots == 0 ? search_order::written_first : search_order::as_written;
  }
  // `host` with suffix number `at`; c_str() is null when that is too long for a name, or there
  // is no such suffix. Nor is `local` put behind a name with a dot: any computer of the local
  // network could be www.example.com.local (RFC 6762 21, a MUST NOT).
  [[nodiscard]] host_text complete(std::string_view host, std::size_t at) const noexcept {
    std::string_view suffix = at < count_ ? suffixes_[at].view() : std::string_view{};
    if (host.contains('.') && detail::same_letters(suffix, "local"))
      suffix = {};
    return {host, suffix};
  }
  // Whether `host`, a name under .local, is under a suffix, by whole labels, in any capitals and
  // with or without a dot at its end: then it belongs to the domain that the machine is set up
  // for, and its servers know it (decision 0248 item 10). Two do not count. The suffix itself:
  // `cluster.local` may be a computer of the local network. And a suffix `local`, which would
  // take in every such computer.
  [[nodiscard]] bool has_domain_of(std::string_view host) const noexcept {
    host = detail::without_root(host);
    for (std::size_t i = 0; i < count_; ++i)
      if (const std::string_view suffix = suffixes_[i].view();
          suffix.contains('.') && host.size() > suffix.size() && detail::is_under(host, suffix))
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
  std::uint8_t count_ = 0;
  std::uint8_t ndots_ = 1;
};

} // namespace vtr::dns
