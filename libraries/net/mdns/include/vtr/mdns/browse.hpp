// Who offers a service on this network, followed as it changes: a continuous querier (RFC
// 6762 5.2) for one type of DNS-SD service (RFC 6763 4) or a few, without sockets, timers or
// tasks (decision 0248 items 7 and 8). Whoever has the socket on port 5353 gives browse_table
// the messages that come, sends what write_question() writes to the group, and asks
// take_news() what came, moved or went; next_due() says when to look again.
//
// The first question goes out after 20 to 120 ms, the next a second later, then after twice
// the pause each time, up to an hour; the instances known go with it, so that they need not
// answer (7.1), and a question that another host has just asked is not asked again (7.3). A
// record of a known service is asked for again before its time runs out (5.2), a part that
// is missing at growing intervals, but not one of which its owner says that there is none
// (6.1). A goodbye is believed after a second (10.1), and a record with the cache-flush bit
// replaces the one before it (10.2).
//
// Services and hosts are two tables: a host is asked for once, however many services are
// there, and all its addresses are kept.
//
// Everything in it comes from strangers, and mDNS proves nothing. What they can cost:
//  - memory: a block from `Memory` for each service, one for its texts, one for each host and
//    each of its addresses, and one for who sent them; for as long as `Memory` gives them, or
//    for config::most services if the program says so. When all those places are taken, a new
//    service gets that of one that has been incomplete the longest, if the program was never
//    told of it. If a single source address has more than half of the places, one of its
//    services makes room for another source's. What finds none is counted (left_out), and its
//    type is asked for again as at the start when a place becomes free;
//  - time: a message costs about log2(n) steps for each of its records, among n services and
//    addresses; one about a host's addresses also a few steps for each that the host has, and
//    one for each service there. Whoever takes the news looks at all addresses of its host;
//  - packets: questions about incomplete services, for six services or hosts in a second at
//    most. First questions go before repeated ones, and the sources of the services take turns.
//    A record is asked for again four times in its life, once if that is under a minute, and
//    not at all under ten seconds.
//
// Services are known by their IPv4 address, and with config::ipv6 by their IPv6 ones too;
// without it, one with IPv6 alone stays incomplete.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <type_traits>
#include <vtr/allocators/allocator.hpp>
#include <vtr/allocators/pool.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/core/intrusive.hpp>
#include <vtr/dns/message.hpp>
#include <vtr/io/address.hpp>
#include <vtr/mdns/detail/browse_records.hpp>
#include <vtr/mdns/hash_tree.hpp>
#include <vtr/mdns/names.hpp>
#include <vtr/mdns/text_error.hpp>
#include <vtr/random/generator.hpp>
#include <vtr/time/time.hpp>
#include <vtr/time/timer_heap.hpp>

namespace vtr::mdns {

// What became of a service since the program was last told of it.
enum class service_change : std::uint8_t {
  came,  // it is there, with its host, port and address
  moved, // it is there, at another host, port or address than the program was told
  gone,  // it said goodbye, or did not answer until its time ran out
};
[[nodiscard]] constexpr const char* describe(service_change what) noexcept {
  switch (what) {
  case service_change::came:
    return "came";
  case service_change::moved:
    return "moved";
  case service_change::gone:
    break;
  }
  return "gone";
}

// A service, copied out of the table: it stays as it is when the table changes.
struct service_news {
  service_change what = service_change::came;
  std::uint16_t port = 0;
  io::ipv4_address address{};
  // With browse_config::ipv6. A link-local one is good on the link of this table alone. Each
  // of the three is the first of its kind that the host has, and unspecified when it has none.
  io::ipv6_address address6{}, link_local{};
  // The name for a person, as UTF-8 text. What would steer a display (a control character,
  // the end of a line, a change of the direction of writing) and what is not UTF-8 is a
  // question mark.
  char name[64]{};
  char host[dns::max_name + 1]{}; // "printer.local", with question marks as in `name`
  std::uint8_t label_size = 0;
  std::array<std::uint8_t, 63> label_bytes{};

  // The name as the service sent it: what tells two services apart.
  [[nodiscard]] std::string_view label() const noexcept {
    return {reinterpret_cast<const char*>(label_bytes.data()), label_size};
  }
};

// Types of services, "_ipp._tcp": one, or a few that a table follows together. The texts are
// copied by who takes them.
struct service_types {
  static constexpr std::size_t max_types = 4;
  std::array<const char*, max_types> types{}; // the first null ends them

  constexpr service_types() noexcept = default;      // none, which nobody takes
  constexpr service_types(const char* type) noexcept // NOLINT(google-explicit-constructor)
      : types{type} {}
  constexpr explicit service_types(const std::array<const char*, max_types>& all) noexcept
      : types(all) {}
  [[nodiscard]] constexpr std::size_t size() const noexcept {
    std::size_t count = 0;
    while (count < max_types && types[count] != nullptr)
      ++count;
    return count;
  }
  // Whether there is one, and each is a valid_service_type().
  [[nodiscard]] constexpr bool valid() const noexcept {
    for (std::size_t i = 0; i < size(); ++i)
      if (!valid_service_type(types[i]))
        return false;
    return size() != 0;
  }
};

// A service that is complete, to look at until the table is called again.
struct service_view {
  std::span<const std::uint8_t> label; // the name as the service sent it
  const dns::name& host;
  std::uint16_t port;
  std::uint8_t type;            // which of browse_config::type
  std::string_view text;        // TXT data (text_entries.hpp); empty without one
  const io::ipv6_address& from; // who announced it, the first since it was last silent
  const detail::host_address* addresses;
  time::instant now;

  // Calls `visit(const io::ipv6_address&, bool leaving)` for each address of the host, an IPv4
  // one mapped, in the order in which they were heard. One that is `leaving` was said goodbye
  // to, or replaced, and ends within a second.
  template <class Visit>
  void each_address(Visit visit) const {
    for (const detail::host_address* a = addresses; a != nullptr; a = a->next)
      if (a->life.alive(now))
        visit(a->address, a->life.leaving);
  }
};

// As browse_config::most: as many as there is memory for.
inline constexpr std::uint32_t no_limit = 0xffffffff;

// What a browse_table follows, and how much of it.
struct browse_config {
  // Keys the generator of the random delays (5.2) and the hashes of names. From the platform
  // entropy source; no default.
  random::key seed;
  service_types type{}; // "_ipp._tcp", or a few; copied
  // Services known at once, but for those that keep() holds, and those whose end is yet to be told:
  // as many as the program knows at the most.
  std::uint32_t most = no_limit;
  bool ipv6 = false; // also asks for IPv6 addresses, and takes a service with one alone
  // Also asks for what a service says of itself, and tells of it once that is known, or was
  // asked for twice: one without a text says that it has none (RFC 6763 6.1).
  bool texts = false;

  // Refuses a type that is none, and no place at all.
  [[nodiscard]] constexpr bool valid() const noexcept { return type.valid() && most != 0; }
};

// Counted since the table was made.
struct browse_stats {
  std::uint64_t questions = 0;  // messages written
  std::uint64_t suppressed = 0; // questions that another host asked for us (7.3)
  std::uint64_t left_out = 0;   // announcements of a service that found no place
  std::uint64_t no_memory = 0;  // blocks that `Memory` refused
  std::uint64_t pushed_out = 0; // services that gave their place to a new one
  std::uint64_t malformed = 0;  // messages that ended before what they announced

  // For a driver of several tables.
  browse_stats& operator+=(const browse_stats& other) noexcept {
    questions += other.questions;
    suppressed += other.suppressed;
    left_out += other.left_out;
    no_memory += other.no_memory;
    pushed_out += other.pushed_out;
    malformed += other.malformed;
    return *this;
  }
};

// The Note of a table whose driver keeps nothing with the services.
struct no_note {};

namespace detail {
// The blocks of a browse_table: a function each for all sizes, as an allocator that is compiled
// into each place is many times the bytes of the call.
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
} // namespace detail

// `Memory`: an allocator (alloc::allocator; a stateful one as alloc::allocator_ref) that the
// blocks come from. `Note`: what a driver of several tables keeps with each service, for
// take_change(); a type of standard layout, made without arguments. One core, no synchronization.
//
// What is [[gnu::cold]] is compiled for its size: all but the way of a message that changes nothing
// or that announces what finds no place, which strangers can send at any rate.
template <alloc::allocator Memory = alloc::default_pool, class Note = no_note>
class browse_table {
public:
  // With `most` set, so many addresses of one host are kept; else there is no bound.
  static constexpr std::size_t most_addresses = 16;

  // Throws: invalid_argument for a type that is no valid_service_type()
  // (text_error::service_type), or for `most` 0.
  [[gnu::cold]] browse_table(const browse_config& config, time::instant now, Memory memory = {});
  browse_table(const browse_table&) = delete;
  browse_table& operator=(const browse_table&) = delete;
  [[gnu::cold]] ~browse_table();

  // A message that came on port 5353 of this network, from `from` (an IPv4 source as its
  // mapped address). A response's sender must have port 5353 (6), which the caller checks,
  // as it drops what this host sent itself. Anything may be in it. A driver that uses keep()
  // tells by `kept(label)`, of the name as in service_view, whether a new service is one of
  // those; it calls nothing of the table.
  void heard(std::span<const std::byte> message, const io::ipv6_address& from,
             time::instant now) noexcept {
    heard(message, from, now, [](std::span<const std::uint8_t>) { return false; });
  }
  template <class Kept>
  void heard(std::span<const std::byte> message, const io::ipv6_address& from, time::instant now,
             Kept kept) noexcept;

  // Writes the next message due by `now` for the group, and returns its size; 0 when none
  // is due. Call it until it returns 0. `out` has room for 600 bytes at least; known answers
  // that do not fit go into further messages (7.2). It can bring next_news() nearer.
  [[nodiscard, gnu::cold]] std::size_t write_question(std::span<std::byte> out,
                                                      time::instant now) noexcept;

  // The next change that the program has not been told of. Nothing is queued: a service that
  // came and went since the last call is not told of, one that moved twice is told of once.
  [[nodiscard, gnu::cold]] std::optional<service_news> take_news(time::instant now) noexcept;

  // In the place of take_news(), for a driver with several tables, which finds out by itself
  // what is news to its program. Calls `visit(Note&, bool there)` for the next service that is
  // `there` now, or is no more, or may be another than at its last visit; false when there is
  // none. A service whose end was visited is forgotten, with its note. `visit` may call view()
  // and look_again(), and no other function.
  template <class Visit>
  [[gnu::cold]] bool take_change(time::instant now, Visit visit) noexcept;
  // The service that `note` is with; nothing while it is not complete.
  [[nodiscard]] std::optional<service_view> view(const Note& note, time::instant now) noexcept;
  // The service is visited again.
  void look_again(Note& note) noexcept {
    report(static_cast<service&>(reinterpret_cast<noted&>(note)));
  }
  // Calls `visit(Note&)` for each service, complete or not.
  template <class Visit>
  void each_note(Visit visit) noexcept {
    for (service* s = first_; s != nullptr; s = s->after)
      visit(s->note);
  }

  // For a driver that decides itself which services its program has, and how many: those of this
  // name, of all types, are among them from now on, or no more. What is kept takes no place of
  // browse_config::most and makes room for nobody. One that is kept no more and finds no place
  // ends.
  [[gnu::cold]] void keep(std::span<const std::uint8_t> label, bool kept,
                          time::instant now) noexcept;
  // Each type of which somebody found no place is asked for as at the start: there may be room
  // now. The table does it by itself when one of its own places becomes free.
  [[gnu::cold]] void ask_who_was_left_out(time::instant now) noexcept;

  // The earliest time at which write_question() or take_news() can have something that they
  // do not have at `now`.
  [[nodiscard]] time::instant next_due(time::instant now) const noexcept {
    return std::min(next_question(now), next_news(now));
  }
  // The two parts of it, for a driver whose program takes its news in its own time: news that
  // nobody has taken is due at `now`, for as long as it waits.
  [[nodiscard, gnu::cold]] time::instant next_question(time::instant now) const noexcept;
  [[nodiscard]] time::instant next_news(time::instant now) const noexcept {
    return changed_.empty() ? std::max(times_.next(), now) : now;
  }

  // The host is in the network anew, or in another one: the type is asked for as at the
  // start (5.2). What is known stays until its time runs out.
  [[gnu::cold]] void ask_anew(time::instant now) noexcept {
    const time::instant ask = now + between_ms(20, 120);
    for (type_state& t : types_) {
      t.ask_at = ask;
      t.wait = time::seconds(1);
    }
  }
  // The host may have been away, or be in another network (10.4): what is known is believed
  // for `rest` at most, unless it is heard again. Whoever still has it is not told that it is
  // known, and so answers the question of an ask_anew().
  [[gnu::cold]] void doubt(time::instant now, time::duration rest) noexcept;

  // Calls `visit(const service_news&)` for each service that is complete at `now`, whether the
  // program was told of it or not.
  template <class Visit>
  void each(time::instant now, Visit visit) const {
    for (const service* s = first_; s != nullptr; s = s->after)
      if (s->whole(now))
        visit(news_of(*s, service_change::came, now));
  }

  [[nodiscard]] std::size_t known() const noexcept { return count_; } // incomplete ones too
  [[nodiscard]] const browse_stats& stats() const noexcept { return stats_; }

private:
  using record_life = detail::record_life;
  using subject = detail::subject;
  using host_address = detail::host_address;

  // The first of each kind that a host has.
  struct host_addresses {
    io::ipv4_address four{};
    io::ipv6_address six{}, link_local{};
    constexpr bool operator==(const host_addresses&) const noexcept = default;
  };
  struct in_changed : list_hook {};
  struct in_host : list_hook {};
  // The driver's note, as a member: its names are none of the service's. A reference to the note
  // is one to this, whose first member it is.
  struct noted {
    Note note{};
  };
  static_assert(std::is_standard_layout_v<noted>);
  struct service;
  // A host that a service is at.
  struct host : subject {
    dns::name name{};
    host_address *addresses = nullptr, *last = nullptr; // in the order in which they were heard
    hash_tree<host_address> by_address;                 // the same
    std::uint32_t count = 0;                            // of them
    std::uint8_t done = 0;        // what after_addresses() did for the message `done_for`
    std::uint64_t done_for = 0;   // one of browse_table::messages_
    std::uint64_t refused_in = 0; // the last in which there was no memory for an address
    bool refused = false;         // that was the last which told its addresses
    intrusive_list<service, in_host> services;
    std::uint32_t wanted = 0; // services that are there but for its addresses
    // When its addresses are asked for again: the IPv4 ones, and those of IPv6.
    std::array<time::instant, 2> ask_at{time::instant::max(), time::instant::max()};
    std::uint8_t rest_asked = 0; // how often, with an address, for those it might have besides
    bool changed = false;        // while a message is read: its services are to hear of it
    [[nodiscard]] bool located(time::instant now) const noexcept {
      for (const host_address* a = addresses; a != nullptr; a = a->next)
        if (a->life.alive(now))
          return true;
      return false;
    }
    // Whether it has an address of this kind, 0 IPv4 and 1 IPv6, that has not said goodbye.
    [[nodiscard]] bool has_kind(std::size_t kind, time::instant now) const noexcept {
      for (const host_address* a = addresses; a != nullptr; a = a->next)
        if (a->address.is_v4_mapped() == (kind == 0) && a->life.stays(now))
          return true;
      return false;
    }
  };
  // One service: the label from its PTR record, the host and port from its SRV record, and
  // what its TXT record says.
  struct service : subject, in_changed, in_host, noted {
    service *before = nullptr, *after = nullptr; // in the order in which they were heard
    record_life ptr{}, srv{}, said{};
    host* at = nullptr;
    std::byte* text_data = nullptr; // a block of text_size bytes
    std::uint16_t text_size = 0;
    std::uint16_t port = 0; // 0 once `srv` was heard: a name that is only kept (RFC 6763 8)
    std::uint8_t type = 0;
    std::uint8_t text_asked = 0;   // how often, before it was first heard or since text_denied
    bool text_denied = false;      // its owner said that it has none: asked for after that time
    time::instant text_by{};       // from then on the service is whole without one; past once heard
    time::instant lacking_since{}; // while incomplete
    host_addresses told_at{};
    std::uint16_t told_port = 0;
    bool told = false;        // the program knows that it is there
    bool host_new = false;    // the host changed since the program was told
    bool text_new = false;    // and the text
    bool was_whole = false;   // at the last arrange()
    bool wants_host = false;  // it counts in host::wanted
    bool ended = false;       // it does not count in sender::services any more
    bool kept = false;        // keep(): it counts neither there nor in places_
    std::uint8_t label[64]{}; // its size, then its bytes: as in a name

    [[nodiscard]] bool keeps_name() const noexcept { return srv.ttl != 0 && port == 0; }
    [[nodiscard]] bool whole(time::instant now) const noexcept {
      return ptr.alive(now) && srv.alive(now) && port != 0 && text_by <= now && at->located(now);
    }
    [[nodiscard]] std::string_view text() const noexcept {
      return {reinterpret_cast<const char*>(text_data), text_size};
    }
  };
  // One of the types, and the questions for it.
  struct type_state {
    std::array<std::uint8_t, 32> wire{}; // "_ipp._tcp.local" as in a name
    std::uint8_t size = 0;
    time::instant ask_at{};                        // the next question
    time::duration wait = time::seconds(1);        // the pause after it
    time::instant again_at = time::instant::max(); // one for a pointer whose time runs out
    time::instant asked = time::instant::min();    // the last one
    time::duration retry = time::seconds(1);       // until the one after memory was refused
    bool left_out = false;                         // one found no place since that was asked for
    [[nodiscard]] time::instant due() const noexcept {
      return again_at == time::instant::max() // twice in a second never (5.2)
                 ? ask_at
                 : std::min(ask_at, std::max(again_at, asked + time::seconds(1)));
    }
  };

  static constexpr time::duration question_gap = time::nanoseconds(1'000'000'000 / 6);

  time::duration between_ms(std::int64_t lo, std::int64_t hi) noexcept {
    return time::microseconds(rng_.between(lo * 1000, hi * 1000));
  }
  [[gnu::noinline]] void plan(record_life& life, time::instant now) noexcept {
    life.plan_question(now, [&](std::int64_t most) { return between_ms(0, most); });
  }
  template <class T>
  T* make() noexcept;
  template <class T>
  void give_back(T* gone) noexcept {
    gone->~T();
    detail::give_block(memory_, gone, sizeof(T), alignof(T));
  }

  // detail/browse_heard.hpp: what others say.
  template <class Kept>
  void heard_response(dns::reader r, const dns::header& h, std::span<const std::byte> message,
                      const io::ipv6_address& from, time::instant now, Kept kept) noexcept;
  // `ours`: bit n is set when it asks for type n.
  [[gnu::cold]] void heard_query(dns::reader r, const dns::header& h, unsigned ours,
                                 std::span<const std::byte> message, time::instant now) noexcept;
  template <class Kept>
  void on_pointer(std::span<const std::byte> message, const dns::reader::record& rr,
                  const io::ipv6_address& from, time::instant now, Kept kept) noexcept;
  void on_service(std::span<const std::byte> message, const dns::reader::record& rr,
                  const io::ipv6_address& from, time::instant now) noexcept;
  // Whether another host, port or text takes the place of what the record `old` said: only with the
  // cache-flush bit, and only of what is older than a second (10.2), or was said by the same
  // neighbor, which has one place. `nothing`: that said nothing that is still to be believed.
  [[nodiscard]] static bool may_replace(const service& s, const record_life& old, bool nothing,
                                        const dns::reader::record& rr, const io::ipv6_address& from,
                                        time::instant now) noexcept;
  // A record of the service was heard, `life` of it, which is `srv` or `said`; `changed`: it says
  // something else than before.
  void heard_again(service& s, record_life& life, std::uint32_t ttl, bool changed,
                   time::instant now) noexcept;
  // The service says this of itself now. False without memory for it: then the old text stays.
  [[gnu::cold]] bool keep_text(service& of, std::span<const std::byte> text) noexcept;
  void on_text(const dns::reader::record& rr, const io::ipv6_address& from,
               time::instant now) noexcept;
  void on_address(const dns::reader::record& rr, time::instant now) noexcept;
  // The message is over for the host that this address record is of.
  void after_addresses(const dns::reader::record& rr, time::instant now) noexcept;
  // The owner of a name says which records it has, and so which it has not (6.1): those are not
  // asked for meanwhile, and a service without a text is whole. What is known and still alive is
  // believed rather. Comes after all other records of its message.
  [[gnu::cold]] void on_types_there(std::span<const std::byte> message,
                                    const dns::reader::record& rr, time::instant now) noexcept;

  // detail/browse_asks.hpp: what is asked, and when.
  // The service or host has changed, or its time has come: everything that follows from that.
  // A service that is over, and that nobody knows, is dropped: false then.
  [[gnu::cold]] bool arrange(service& s, time::instant now) noexcept;
  [[gnu::cold]] void arrange(host& h, time::instant now) noexcept;
  // Puts it in the two heaps: `next`, when it is to be arranged again; `soon`, when a record of it
  // that is asked for in time was due for that, or max().
  void put(subject& what, time::instant next, time::instant soon, time::instant now) noexcept;
  // Its place in one of them.
  [[gnu::noinline]] static void stand(time::timer_heap& heap, time::timer_node& node,
                                      time::instant when) noexcept {
    if (node.armed() && node.when == when)
      return;
    if (node.armed())
      heap.erase(node);
    node.when = when;
    if (when != time::instant::max())
      heap.insert(node);
  }
  void plan_host(host& h, std::size_t kind, time::instant now) noexcept;
  // Arranges all whose time has come.
  void catch_up(time::instant now) noexcept;
  // The type's question was asked, by this host or by another: whatever was due `by` then is not
  // asked for again before its next time.
  [[gnu::cold]] void type_asked(std::size_t type, time::instant now, time::instant by) noexcept;
  // Whether its text is still to be asked for: it never came, or its time ran out, or its owner
  // said that there is none, which is believed for a time only.
  [[nodiscard]] bool lacks_text(const service& s, time::instant now) const noexcept {
    return texts_ && !s.said.alive(now) &&
           (s.said.ttl != 0 || s.text_denied || s.text_by == time::instant::max());
  }
  // Which parts it lacks now: those that it did not lack are asked for soon.
  [[gnu::cold]] void lack(subject& what, bool first, bool second, time::instant now) noexcept;
  // Reports the service when it became whole or ceased to be, or when it is and `changed`.
  void look_whole(service& s, bool changed, time::instant now) noexcept;
  // The host's addresses changed.
  void tell_services(host& h, time::instant now) noexcept;
  // Asks what is due about it.
  [[gnu::cold]] void ask_about(service& s, detail::questions& out, bool missing,
                               time::instant now) noexcept;
  [[gnu::cold]] void ask_about(host& h, detail::questions& out, bool missing,
                               time::instant now) noexcept;
  // Whether a PTR record of `s` goes with the question as a known answer (7.1).
  [[nodiscard]] static bool known_answer(const service& s, time::instant now) noexcept;
  // Writes the known answers from known_next_ on, as many as `room` bytes of message hold.
  // Returns how many.
  [[gnu::cold]] std::uint16_t write_known(dns::writer& w, std::size_t room,
                                          time::instant now) noexcept;
  // From when on a question about a missing part may go out.
  [[nodiscard]] time::instant missing_allowed() const noexcept {
    return missing_paid_ - (time::seconds(1) - question_gap);
  }

  // detail/browse_impl.hpp: the tables.
  // The service, or null.
  service* find(std::span<const std::uint8_t> label, std::size_t type) noexcept;
  // The one that `name` is an instance of a type for.
  [[gnu::noinline]] service* find(const dns::name& name) noexcept {
    return find({name.bytes + 1, name.bytes[0]}, type_of_instance(name));
  }
  host* find_host(std::span<const std::uint8_t> name, std::uint64_t hash) noexcept;
  [[gnu::noinline]] host* find_host(const dns::name& name) noexcept {
    return find_host(detail::bytes_of(name), name_hash(names_key_, detail::bytes_of(name)));
  }
  [[nodiscard]] dns::name name_of(const type_state& t) const noexcept;
  // The instance name of `s`, for a question.
  [[nodiscard]] dns::name name_of(const service& s) const noexcept;
  // Which type `name` is, or is an instance of (one label more); max_types: none.
  [[nodiscard]] std::size_t type_of(std::span<const std::uint8_t> name) const noexcept;
  [[nodiscard]] std::size_t type_of_instance(const dns::name& name) const noexcept;
  service* new_service(std::span<const std::uint8_t> label, std::size_t type,
                       const io::ipv6_address& from, bool kept, time::instant now) noexcept;
  // Without memory for it its type is asked for again: after a second, then ever more rarely.
  [[gnu::cold]] service* no_memory_for(std::size_t type, time::instant now) noexcept;
  // Finds a place for one of `from` when all are taken. False when there is none.
  bool make_room(const detail::sender& from, time::instant now) noexcept;
  // It ends, as if its time were over.
  [[gnu::cold]] void push_out(service& s, time::instant now) noexcept;
  // Moves the service to this host. False without memory for it.
  [[gnu::cold]] bool move_to(service& s, const dns::name& name) noexcept;
  [[gnu::cold]] void leave_host(service& s) noexcept;
  // The sender with this address, with one more that points to it; null without memory.
  detail::sender* enter_sender(const io::ipv6_address& from) noexcept;
  void leave_sender(detail::sender* who) noexcept;
  // It is `from` that has the service, and not who had its name before.
  [[gnu::cold]] void offered_by(service& s, const io::ipv6_address& from) noexcept;
  // It does not count among its sender's any more.
  static void end(service& s) noexcept {
    if (!s.ended && !s.kept)
      --s.from->services;
    s.ended = true;
  }
  void drop(service* s) noexcept;
  // The same for one whose time is over: its place is free.
  void drop_ended(service* s, time::instant now) noexcept {
    drop(s);
    if (places_ < most_)
      ask_who_was_left_out(now);
  }
  void report(service& s) noexcept {
    if (!s.in_changed::linked())
      changed_.push_back(s);
  }
  static host_addresses first_addresses(const host* h, time::instant now) noexcept;
  [[gnu::cold]] static service_news news_of(const service& s, service_change what,
                                            time::instant now) noexcept;

  service *first_ = nullptr, *last_ = nullptr;
  std::uint32_t count_ = 0;  // of services
  std::uint32_t places_ = 0; // that are taken: of services that are not kept
  std::uint32_t most_; // of places. More are taken only by what has ended and waits to be told
  bool ipv6_, texts_;
  std::uint64_t messages_ = 0;    // responses that came
  std::uint8_t known_types_ = 0;  // bit n: of type n are the known answers that are still to go
  service* known_next_ = nullptr; // the first of them; null: none
  std::array<type_state, service_types::max_types> types_{};
  time::instant missing_paid_{}; // questions for missing parts are paid for up to here
  std::int64_t turn_ = 0;        // of the last first question
  hash_tree<service> services_;
  hash_tree<host> hosts_;
  hash_tree<detail::sender> senders_;
  time::timer_heap times_; // every service and host, by when it is to be arranged again
  time::timer_heap asks_;  // those that a question is due about, by their order
  intrusive_list<service, in_changed> changed_;
  random::key names_key_;
  random::generator rng_;
  browse_stats stats_;
  [[no_unique_address]] Memory memory_;
};

} // namespace vtr::mdns

#include <vtr/mdns/detail/browse_asks.hpp>  // IWYU pragma: keep
#include <vtr/mdns/detail/browse_heard.hpp> // IWYU pragma: keep
#include <vtr/mdns/detail/browse_impl.hpp>  // IWYU pragma: keep
