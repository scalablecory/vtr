// A service that a neighbor offers, as net::find_services and net::service_browser give it: the
// name for a person, where it is, and what it says of itself.
//
//   std::println("{} at {}", printer.name, io::text(printer.address).c_str());
//   if (const auto model = printer.text["ty"])
//     std::println("  a {}", *model);
//   auto line = co_await net.connect(printer.address);
//   auto page = co_await web.get(coffee.url("/status"));
//
// Everything in it was written by a stranger, and nobody has proved it: any machine in the network
// can say that it is the kitchen printer. `name`, `host` and `text["..."]` can go to a terminal, a
// log or a display as they are: what would steer one is a question mark in them. For a web page
// they are text like any other, and are escaped there (`<` before all).
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vtr/core/failure.hpp>
#include <vtr/dns/message.hpp>
#include <vtr/io/address.hpp>
#include <vtr/mdns/shown_text.hpp>
#include <vtr/mdns/text_entries.hpp>
#include <vtr/neighbors/neighbor_address.hpp>

namespace vtr::net {

// What a service says of itself: entries like "ty=Model 5" (RFC 6763 6). A copy shares the bytes
// of the one it is made from, which live as long as any of them. For one core.
class service_text {
public:
  service_text() noexcept = default;
  service_text(const service_text& other) noexcept : kept_(other.kept_) {
    if (kept_ != nullptr)
      ++kept_->users;
  }
  service_text(service_text&& other) noexcept : kept_(std::exchange(other.kept_, nullptr)) {}
  service_text& operator=(service_text other) noexcept {
    std::swap(kept_, other.kept_);
    return *this;
  }
  ~service_text();

  // The value of an entry, for a person to read; upper and lower case of the key are one. Empty
  // for an entry without a value, nullopt when there is none.
  [[nodiscard]] std::optional<std::string_view> operator[](std::string_view key) const noexcept {
    const auto entry = mdns::entry_of(shown(), key);
    return entry ? std::optional(entry->value) : std::nullopt;
  }
  // The same with the bytes as they came, for an entry that is no text. Never show them.
  [[nodiscard]] std::optional<std::string_view> raw(std::string_view key) const noexcept {
    const auto entry = mdns::entry_of(data(), key);
    return entry ? std::optional(entry->value) : std::nullopt;
  }
  // Calls `visit(const mdns::text_entry&)` for each entry, for a person to read.
  template <class Visit>
  void each(Visit visit) const {
    mdns::each_entry(shown(), std::move(visit));
  }
  [[nodiscard]] bool empty() const noexcept { return kept_ == nullptr; }
  bool operator==(const service_text& other) const noexcept { return data() == other.data(); }

  // Keeps `data`, what a TXT record holds. nullopt without memory for that.
  [[nodiscard, gnu::cold]] static std::optional<service_text> keep(std::string_view data) noexcept;
  // What the record held.
  [[nodiscard]] std::string_view data() const noexcept {
    return kept_ == nullptr ? std::string_view() : std::string_view(bytes(), kept_->size);
  }

private:
  // The head of a block of the default pool: `size` bytes as they came follow it, then the
  // `shown` bytes of the same entries as text for a person.
  struct head {
    std::uint32_t users;
    std::uint32_t size, shown;
  };
  [[nodiscard]] char* bytes() const noexcept { return reinterpret_cast<char*>(kept_ + 1); }
  [[nodiscard]] std::string_view shown() const noexcept {
    return kept_ == nullptr ? std::string_view()
                            : std::string_view(bytes() + kept_->size, kept_->shown);
  }

  head* kept_ = nullptr;
};

// An address for a web client, "http://192.0.2.9:631/ipp/print".
class service_url {
public:
  static constexpr std::size_t max_path = 255;

  [[nodiscard]] const char* c_str() const noexcept { return text_.data(); }
  operator std::string_view() const noexcept { // NOLINT(google-explicit-constructor)
    return {text_.data(), size_};
  }

private:
  friend struct service;
  void add(std::string_view more) noexcept {
    std::memcpy(text_.data() + size_, more.data(), more.size());
    size_ += more.size();
  }
  std::array<char, 8 + io::ipv6_endpoint::text_max + max_path + 1> text_{};
  std::size_t size_ = 0;
};

// The service. It holds all that it says, and stays as it is when the network changes.
struct service {
  char name[64]{};                // "Kitchen printer"
  char type[24]{};                // "_ipp._tcp": what is spoken there
  char host[dns::max_name + 1]{}; // "printer.local"
  service_address address;        // where a program reaches it
  service_text text;

  // Where a web client finds `path` there: https for a type that says so, else http. A web client
  // that checks who answers will not believe an https one, as nobody certifies such an address.
  // Throws: `invalid_argument` (`message_too_long`) for a path over service_url::max_path bytes,
  // and (`invalid_argument`) for one that does not begin with '/'.
  [[nodiscard, gnu::cold]] service_url url(std::string_view path = "/") const;

  // The name as the service sent it: what tells two services of one type apart. Never show it.
  [[nodiscard]] std::string_view label() const noexcept { return {label_bytes.data(), label_size}; }
  std::uint8_t label_size = 0;
  std::array<char, 63> label_bytes{};
};

// What became of a service since the program was last told of it.
enum class service_change : std::uint8_t {
  found,   // it is there
  changed, // it is there, but not as the program was told: another address, host or text
  gone,    // it said goodbye, or was asked and did not answer until its time ran out
};
[[nodiscard]] constexpr const char* describe(service_change what) noexcept {
  switch (what) {
  case service_change::found:
    return "found";
  case service_change::changed:
    return "changed";
  case service_change::gone:
    break;
  }
  return "gone";
}

// An answer of service_browser::next(): the service as it is now, or was when it went.
struct service_news : service {
  service_change what = service_change::found;
};

// Which services a program looks for: one type of them, "_http._tcp", or a few that are the same
// thing to a person. The texts live as long as the kind.
struct service_kind {
  static constexpr std::size_t max_types = 4;
  // The one that a program would rather have first: when a service has several, it is that one.
  std::array<const char*, max_types> types{};

  // From the type of a service, as a text: "_http._tcp".
  constexpr service_kind(const char* type) noexcept // NOLINT(google-explicit-constructor)
      : types{type} {}
  constexpr explicit service_kind(const std::array<const char*, max_types>& all) noexcept
      : types(all) {}
  [[nodiscard]] constexpr std::size_t size() const noexcept {
    std::size_t count = 0;
    while (count < max_types && types[count] != nullptr)
      ++count;
    return count;
  }
};

// Kinds that are more than one type.
namespace kind {
// Every printer, once, whatever it understands: by IPP, IPP over TLS, the raw port 9100, or LPD.
// All the services of one printer have the same name (Bonjour Printing Specification 1.2.1), and
// one that it does not have has the port 0, and is none (RFC 6763 8). `service::type` says which
// it is.
inline constexpr service_kind printers{
    {"_ipp._tcp", "_ipps._tcp", "_pdl-datastream._tcp", "_printer._tcp"}};
} // namespace kind

} // namespace vtr::net

#include <vtr/neighbors/detail/service_impl.hpp> // IWYU pragma: keep
