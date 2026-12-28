// What a service_browser knows, without sockets, timers or tasks: the services of one kind on all
// links, each once, with the address at which a program reaches it best.
//
// IPv4 and IPv6 multicast DNS are two conversations on a link (RFC 6762 20). So there is a
// mdns::browse_table for each (link, family), which follows what is said there about all types of
// the kind; and one list, made of them all. Its services of one name for a person are a group.
// When one of them changes, its group alone is looked at again, and two in it are one service when
// they
//  - are of one type on one link, where nobody else may have that name (RFC 6763 4.1.1, RFC 6762
//    9), or
//  - are at the same host's name, or
//  - are at the same address on one link.
// So a printer in two networks of this machine is one, and goes when it has gone from both; and
// two machines called "Printer", with names of their own, are two.
//
// Who has the sockets opens a link, gives what it hears there to heard(), and sends what
// write_question() writes. Everything heard comes from strangers. It costs memory for each
// service, and about log2(n) steps for each change among n services. A group has 128 members at
// the most: a link has a name once for each type and family.
//
// `most` counts what a person sees, and is decided here alone. The tables have room for whatever
// is said under the name of a service that the program has, and besides for `most` of each type
// that wait for a place or are not complete. So nothing that a new one says takes from a known
// one a type, a link or an address. Whom a table had no room for is asked for when a place
// becomes free, and when a service becomes known: it may have been left out itself, elsewhere.
//
// What is [[gnu::cold]] is compiled for its size: all that is not done for each message.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vtr/allocators/allocator.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/core/intrusive.hpp>
#include <vtr/io/address.hpp>
#include <vtr/mdns/browse.hpp>
#include <vtr/mdns/hash_tree.hpp>
#include <vtr/neighbors/service.hpp>
#include <vtr/net/neighborhood.hpp>
#include <vtr/random/generator.hpp>
#include <vtr/random/siphash.hpp>
#include <vtr/time/time.hpp>
#include <vtr/time/timer_heap.hpp>

namespace vtr::net::detail {

// The blocks of a service_book: a function each for all sizes, for the size of an image.
template <alloc::allocator Memory>
[[nodiscard, gnu::noinline, gnu::cold]] void* take_block(Memory& memory, std::size_t size,
                                                         std::size_t align) noexcept {
  return memory.allocate(size, align);
}
template <alloc::allocator Memory>
[[gnu::noinline, gnu::cold]] void give_block(Memory& memory, void* block, std::size_t size,
                                             std::size_t align) noexcept {
  memory.deallocate(block, size, align);
}

template <alloc::allocator Memory>
class service_book {
public:
  // For so long a service is believed whose link has gone, or that was known before this machine
  // slept, unless it is heard again (RFC 6762 10.4).
  static constexpr time::duration doubted_for = time::seconds(10);
  // For so long a service waits to be told whose best address or type may still be on its way:
  // the answers to one question take 120 ms (6), and those to the others come beside them.
  static constexpr time::duration settles_in = time::milliseconds(500);
  // After so long memory is asked for again that was refused.
  static constexpr time::duration retry_after = time::seconds(1);

  // Throws: `invalid_argument` (mdns::text_error::service_type) for a type that is none and for a
  // kind without any, and for `most` 0.
  [[gnu::cold]] service_book(const service_kind& kind, std::uint32_t most, const random::key& seed,
                             Memory memory);
  service_book(const service_book&) = delete;
  service_book& operator=(const service_book&) = delete;
  [[gnu::cold]] ~service_book();

  // A link is there from now on, or again: everybody on it is asked. Gives its place, for the
  // calls below. Throws: `out_of_space` when there is no memory or no place for it.
  [[gnu::cold]] std::size_t open(const link_info& link, time::instant now);
  // The link is as `link` says now. Throws: as open(), and the link goes on without what found
  // no memory.
  void update(std::size_t at, const link_info& link, time::instant now) {
    if (zones_[at]->link != link)
      has_changed(at, link, now);
  }
  // Nobody listens there any more: the link has gone, or the program stops.
  [[gnu::cold]] void close(std::size_t at, time::instant now) noexcept;
  // The machine has slept.
  [[gnu::cold]] void slept(time::instant now) noexcept;

  // A message that came to port 5353 on that link from port 5353 of `from`, an address of its
  // network (6, 11), and that this program did not send.
  void heard(std::size_t at, std::span<const std::byte> message, const io::ipv6_address& from,
             time::instant now) noexcept;
  // The next question to send there, for which group, or size 0. As browse_table's: it can bring
  // next_news() nearer.
  struct question {
    std::size_t size = 0;
    bool ipv6 = false;
  };
  [[gnu::cold]] question write_question(std::size_t at, std::span<std::byte> out,
                                        time::instant now) noexcept;
  [[nodiscard]] time::instant next_question(std::size_t at, time::instant now) const noexcept;

  // Brings the list up to `now`, about `steps` services of it. False when there is more to do: a
  // long list is made in pieces, between which others have their turn.
  [[gnu::cold]] bool work(time::instant now, unsigned steps) noexcept;
  // The next thing that the program has not been told of, after work(); `all`: also what has not
  // settled yet.
  [[gnu::cold]] std::optional<service_news> take_news(bool all) noexcept;
  // When there may be more, after a call that gave nothing.
  [[nodiscard]] time::instant next_news(time::instant now) const noexcept;
  // Calls `visit(const service&)` for each that is there, after work().
  template <class Visit>
  void each(Visit visit) {
    for (entry& e : entries_)
      if (e.there)
        visit(e.now);
  }

  [[nodiscard, gnu::cold]] mdns::browse_stats
  stats() const noexcept; // of all tables that there were

private:
  struct talk;
  struct group;
  struct entry;
  // A service of one conversation, as this list sees it: the table's note.
  struct sight {
    static constexpr std::uint32_t none = 0xffffffff;
    talk* from = nullptr;
    group* in = nullptr;      // null: nobody has looked at it yet
    sight* next = nullptr;    // in the group
    entry* belongs = nullptr; // which service it is to the program; null: one that found no place
    // For one arrange():
    sight* queue = nullptr;          // whose neighbors are still to be found
    const dns::name* host = nullptr; // the table's
    std::uint32_t rank = none;       // how good it is: less is better
    std::uint8_t part = 0;           // which part of the group it is in; 0: it has no address
    std::uint8_t type = 0;
    std::uint16_t port = 0;
    bool left_out = false; // it was counted as that
    io::ipv6_address address{};
  };
  // One conversation.
  struct talk {
    talk* next;
    std::uint8_t zone; // an index
    bool ipv6;
    mdns::browse_table<Memory, sight> found;
  };
  // A link, or one that went a short time ago.
  struct zone {
    link_info link{};
    bool open = false;
    time::instant until{}; // not open: then nothing of it is believed any more
  };
  struct in_dirty : list_hook {};
  struct in_waiting : list_hook {};
  struct in_all : list_hook {};
  struct in_news : list_hook {};
  // The services that have one name for a person.
  struct group : mdns::hash_node, in_dirty, in_waiting {
    sight* sights = nullptr;
    entry* entries = nullptr; // the oldest first
    bool known = false;       // keep_known(): one of them is there
    std::uint8_t label_size = 0;
    std::array<std::uint8_t, 63> label{};
    [[nodiscard]] std::span<const std::uint8_t> name() const noexcept {
      return std::span(label).first(label_size);
    }
  };
  // One service, as the program sees it.
  struct entry : in_all, in_news, time::timer_node {
    entry* next = nullptr; // in the group
    group* in = nullptr;
    service now{};
    unsigned link = 0;       // the number of the one where `now` was seen
    io::ipv6_address from{}; // who announced the way that `now` is
    std::uint8_t part = 0;   // for one arrange(): which part of the group it is
    bool there = false;      // else it has gone, which the program is still to be told
    bool told = false;       // the program knows that it is there
    bool changed = false;    // since it was told
    time::instant settled{}; // it is not told before
  };

  // Services: which group they are in.
  [[gnu::cold]] void visit(talk& of, sight& s, bool there, time::instant now) noexcept;
  group* find_group(std::span<const std::uint8_t> label, std::uint64_t hash) const noexcept;
  [[gnu::cold]] group* group_of(const mdns::service_view& view) noexcept;
  [[gnu::cold]] void take_out(sight& s) noexcept;
  [[gnu::cold]] void mark(group& g) noexcept {
    if (!g.in_dirty::linked())
      dirty_.push_back(g);
  }
  [[gnu::cold]] void drop_if_empty(group& g) noexcept;

  // A group: which of its services are the same, and what became of each.
  [[gnu::cold]] void arrange(group& g, time::instant now) noexcept;
  [[gnu::cold]] void look(sight& s, time::instant now) const noexcept;
  [[nodiscard, gnu::cold]] static bool related(const sight& a, const sight& b) noexcept;
  [[gnu::cold]] static unsigned divide(group& g) noexcept; // how many parts
  // The part of it that `e` goes on as; 0: none.
  [[nodiscard, gnu::cold]] std::uint8_t part_for(const group& g, const entry& e) const noexcept;
  [[nodiscard, gnu::cold]] static bool taken(const group& g, std::uint8_t part) noexcept;
  [[nodiscard, gnu::cold]] static sight* best_of(const group& g, std::uint8_t part) noexcept;
  [[gnu::cold]] entry* new_entry(group& g, std::uint8_t part, time::instant now) noexcept;
  [[gnu::cold]] void settle(entry& e, sight& best, time::instant now) noexcept;

  // The program's list.
  [[gnu::cold]] void tell(entry& e, time::instant now) noexcept;
  // It has gone. One that the program was never told of is forgotten.
  [[gnu::cold]] void goes(entry& e, time::instant now) noexcept;
  [[gnu::cold]] void forget(entry& e) noexcept;
  // Takes the place of one of a sender that has more than half of them. False when there is none.
  [[gnu::cold]] bool make_room(const io::ipv6_address& from, time::instant now) noexcept;
  // With `most` set: a name of which the program has a service has a place in every table.
  // `no_memory`: one of it got none, which is asked for again.
  [[gnu::cold]] void keep_known(group& g, bool no_memory, time::instant now) noexcept;
  [[gnu::cold]] void ask_who_was_left_out(time::instant now) noexcept;
  [[gnu::cold]] void refused(time::instant now) noexcept { // memory
    ++past_.no_memory;
    retry_at_ = std::min(retry_at_, now + retry_after);
  }

  // update(), when there is something to do.
  [[gnu::cold]] void has_changed(std::size_t at, const link_info& link, time::instant now);
  [[gnu::cold]] void drop_talk(talk** at) noexcept;
  void drop_closed(time::instant now) noexcept;
  [[gnu::cold]] void drop_zone(std::size_t at) noexcept;
  // Tables for the families that the link has.
  [[gnu::cold]] void fill(std::size_t at, time::instant now);
  // Memory for a `T`. Throws: `out_of_space`.
  template <class T>
  [[gnu::cold]] void* room_for() {
    void* const block = take_block(memory_, sizeof(T), alignof(T));
    if (block == nullptr) {
      ++past_.no_memory;
      vtr::raise<vtr::out_of_space>(vtr::errc::no_space);
    }
    return block;
  }
  template <class T>
  [[gnu::cold]] void give_back(T* gone) noexcept {
    gone->~T();
    give_block(memory_, gone, sizeof(T), alignof(T));
  }
  template <class Do>
  void in_zone(std::size_t at, Do call) noexcept {
    for (talk* t = talks_; t != nullptr; t = t->next)
      if (t->zone == at)
        call(t->found);
  }
  // What is good to reach has changed there.
  [[gnu::cold]] void look_anew(std::size_t at) noexcept {
    in_zone(at, [&](auto& found) {
      found.each_note([&](sight& s) {
        if (s.in != nullptr)
          mark(*s.in);
      });
    });
  }

  std::array<std::array<char, 24>, service_kind::max_types> types_{};
  mdns::service_types asked_{}; // the same, for the tables
  std::uint32_t most_;
  std::uint32_t count_ = 0;              // of entries that are there
  std::array<zone*, max_links> zones_{}; // null: the place is free
  talk* talks_ = nullptr;
  mdns::hash_tree<group> groups_;
  intrusive_list<group, in_dirty> dirty_;         // something in them changed
  intrusive_list<group, in_waiting> waiting_;     // something in them found no place
  intrusive_list<entry, in_all> entries_;         // the oldest first
  intrusive_list<entry, in_news> news_;           // that the program may be told of now
  time::timer_heap settling_;                     // and those that may not yet
  time::instant retry_at_ = time::instant::max(); // memory was refused: all is looked at again
  random::generator seeds_;
  random::key names_key_;
  mdns::browse_stats past_{}; // of the tables that are no more, and what this list left out
  [[no_unique_address]] Memory memory_;
};

} // namespace vtr::net::detail

#include <vtr/neighbors/detail/service_book_impl.hpp>  // IWYU pragma: keep
#include <vtr/neighbors/detail/service_group_impl.hpp> // IWYU pragma: keep
