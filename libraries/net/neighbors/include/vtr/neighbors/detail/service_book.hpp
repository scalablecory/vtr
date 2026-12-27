// What a service_browser knows, without sockets, timers or tasks: the services of one kind on all
// links, each once, with the address at which a program reaches it best.
//
// IPv4 and IPv6 multicast DNS are two conversations on a link (RFC 6762 20), and each type of a
// kind is a question of its own. So there is a mdns::browse_table for each (link, family, type),
// which follows what is said there; merge() makes one list of them all. Two announcements are one
// service when they have the same name for a person and
//  - come on the same link, where nobody else may have that name (RFC 6763 4.1.1, RFC 6762 9), or
//  - are at the same host's name.
// So a printer in two networks of this machine is one, and goes when it has gone from both; and
// two machines called "Printer", each in a network of its own, are two.
//
// Who has the sockets opens a link, gives what it hears there to heard(), and sends what
// write_question() writes. Everything heard comes from strangers. It costs memory for each
// service, up to `most` if the program says so, and for each message time that grows with the
// number of services known.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vtr/allocators/allocator.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/io/address.hpp>
#include <vtr/mdns/browse.hpp>
#include <vtr/neighbors/service.hpp>
#include <vtr/net/neighborhood.hpp>
#include <vtr/random/generator.hpp>
#include <vtr/time/time.hpp>

namespace vtr::net::detail {

template <alloc::allocator Memory>
class service_book {
public:
  // For so long a service is believed whose link has gone, or that was known before this machine
  // slept, unless it is heard again (RFC 6762 10.4).
  static constexpr time::duration doubted_for = time::seconds(10);
  // For so long a service waits to be told whose best address or type may still be on its way:
  // the answers to one question take 120 ms (6), and those to the others come beside them.
  static constexpr time::duration settles_in = time::milliseconds(500);

  // Throws: `invalid_argument` (mdns::text_error::service_type) for a type that is none and for a
  // kind without any, and for `most` 0.
  service_book(const service_kind& kind, std::uint32_t most, const random::key& seed,
               Memory memory);
  service_book(const service_book&) = delete;
  service_book& operator=(const service_book&) = delete;
  ~service_book();

  // A link is there from now on, or again: everybody on it is asked. Gives its place, for the
  // calls below. Throws: `out_of_space` when there is no memory or no place for it.
  std::size_t open(const link_info& link, time::instant now);
  // The link is as `link` says now. Throws: as open(), and the link goes on without what found
  // no memory.
  void update(std::size_t at, const link_info& link, time::instant now);
  // Nobody listens there any more: the link has gone, or the program stops.
  void close(std::size_t at, time::instant now) noexcept;
  // The machine has slept.
  void slept(time::instant now) noexcept;

  // A message that came to port 5353 on that link from port 5353 of `from`, an address of its
  // network (6, 11), and that this program did not send.
  void heard(std::size_t at, std::span<const std::byte> message, const io::ipv6_address& from,
             time::instant now) noexcept;
  // The next question to send there, for which group, or size 0. As browse_table's.
  struct question {
    std::size_t size = 0;
    bool ipv6 = false;
  };
  question write_question(std::size_t at, std::span<std::byte> out, time::instant now) noexcept;
  [[nodiscard]] time::instant next_question(std::size_t at, time::instant now) const noexcept;

  // The next thing that the program has not been told of; `all`: also what has not settled yet.
  std::optional<service_news> take_news(time::instant now, bool all) noexcept;
  // When there may be more, after a call that gave nothing.
  [[nodiscard]] time::instant next_news(time::instant now) const noexcept;
  // Calls `visit(const service&)` for each that is there.
  template <class Visit>
  void each(time::instant now, Visit visit) {
    merge(now);
    for (const entry* e = first_; e != nullptr; e = e->next)
      if (e->there)
        visit(e->now);
  }

  [[nodiscard]] mdns::browse_stats stats() const noexcept; // of all tables that there were

private:
  struct entry;
  // One conversation about one type.
  struct table {
    table* next;
    std::uint8_t zone, type; // indexes
    bool ipv6;
    mdns::browse_table<Memory> found;
  };
  // A link, or one that went a short time ago.
  struct zone {
    link_info link{};
    bool open = false;
    time::instant until{}; // not open: then nothing of it is believed any more
  };
  // Where a service was seen, and how good that is: less is better.
  struct sight {
    static constexpr std::uint32_t none = 0xffffffff;
    std::uint32_t rank = none;
    std::uint8_t zone = 0, type = 0;
    std::uint16_t port = 0;
    io::ipv6_address address{};
    const dns::name* host = nullptr; // this and the text are the table's, for one merge()
    std::string_view text{};
  };
  // One service, as the program sees it.
  struct entry {
    entry* next = nullptr;
    service now{};
    sight best{};
    std::uint8_t zone = 0;             // where `now` was seen
    std::uint16_t zones = 0, seen = 0; // bit n: in zone n, at the last merge and at this one
    bool there = false;                // else it has gone, which the program is still to be told
    bool told = false;                 // the program knows that it is there
    bool changed = false;              // since it was told
    bool moved = false;                // it has another host since the last fold()
    bool folded = false;               // another entry is what it was: it is only told as gone
    time::instant settled{};           // it is not told before
    [[nodiscard]] bool news() const noexcept { return told ? !there || changed : there; }
  };

  void merge(time::instant now) noexcept;
  void see(const table& from, const mdns::service_view& view) noexcept;
  [[nodiscard]] sight look(const table& from, const mdns::service_view& view) const noexcept;
  entry* entry_for(const table& from, const mdns::service_view& view) noexcept;
  // What the sights of this merge make of the entry.
  void settle(entry& e, time::instant now) noexcept;
  // Two entries that turned out to be one, as a host has another name now. Whether there were any.
  bool fold() noexcept;
  void forget(entry* e) noexcept;
  void drop_table(table** at) noexcept;
  void drop_closed(time::instant now) noexcept;
  void drop_zone(std::size_t at) noexcept;
  // Tables for the families that the link has.
  void fill(std::size_t at, time::instant now);
  // Memory for a `T`. Throws: `out_of_space`.
  template <class T>
  void* room_for() {
    void* const block = memory_.allocate(sizeof(T), alignof(T));
    if (block == nullptr) {
      ++past_.no_memory;
      vtr::raise<vtr::out_of_space>(vtr::errc::no_space);
    }
    return block;
  }
  template <class Do>
  void in_zone(std::size_t at, Do call) noexcept {
    for (table* t = tables_; t != nullptr; t = t->next)
      if (t->zone == at)
        call(t->found);
  }

  std::array<std::array<char, 24>, service_kind::max_types> types_{};
  std::size_t type_count_ = 0;
  std::uint32_t most_, count_ = 0;
  std::array<zone*, max_links> zones_{}; // null: the place is free
  table* tables_ = nullptr;
  entry* first_ = nullptr;
  bool dirty_ = false; // merge() has something to do
  random::generator seeds_;
  mdns::browse_stats past_{}; // of the tables that are no more, and what this list left out
  [[no_unique_address]] Memory memory_;
};

} // namespace vtr::net::detail

#include <vtr/neighbors/detail/service_book_impl.hpp> // IWYU pragma: keep
