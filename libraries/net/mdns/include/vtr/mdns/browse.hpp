// Who offers a service on this network, followed as it changes: a continuous querier (RFC
// 6762 5.2) for one type of DNS-SD service (RFC 6763 4), without sockets, timers or tasks
// (decision 0248 items 7 and 8). Whoever has the socket on port 5353 gives browse_table the
// messages that come, sends what write_question() writes to the group, and asks take_news()
// what came, moved or went; next_due() says when to look again.
//
// The first question goes out after 20 to 120 ms, the next a second later, then after twice
// the pause each time, up to an hour; the instances known go with it, so that they need not
// answer (7.1), and a question that another host has just asked is not asked again (7.3). A
// record of a known service is asked for again before its time runs out (5.2), a part that
// is missing at growing intervals. A goodbye is believed after a second (10.1), and a
// record with the cache-flush bit replaces the one before it (10.2).
//
// Everything in it comes from strangers, and mDNS proves nothing. What they can cost:
//  - memory: a block from `Memory` for each service, and one for its texts, for as long as
//    `Memory` gives them, or for config::most services if the program says so. When all those
//    places are taken, a new service takes that of the one that has been incomplete the
//    longest, if the program was never told of it; a complete one keeps its place. One
//    source address can take half of the places. What finds none is counted (left_out);
//  - time: a message is compared with every service that is known;
//  - packets: questions about incomplete services, six in a second at most. A record is
//    asked for again four times in its life, once if that is under a minute, and not at all
//    under ten seconds.
//
// Services are known by their IPv4 address, and with config::ipv6 by their IPv6 ones too;
// without it, one with IPv6 alone stays incomplete.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vtr/allocators/allocator.hpp>
#include <vtr/allocators/pool.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/dns/message.hpp>
#include <vtr/io/address.hpp>
#include <vtr/mdns/names.hpp>
#include <vtr/mdns/text_error.hpp>
#include <vtr/random/generator.hpp>
#include <vtr/time/time.hpp>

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
  // of the three is unspecified when the host has none.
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

// A service that is complete, to look at until the table is called again.
struct service_view {
  std::span<const std::uint8_t> label; // the name as the service sent it
  const dns::name& host;
  std::uint16_t port;
  io::ipv4_address address; // unspecified without one, as the next two
  io::ipv6_address address6, link_local;
  std::string_view text; // TXT data (text_entries.hpp); empty without one
  void*& mark;           // whoever drives the table keeps something of its own here; null at first
};

// As browse_config::most: as many as there is memory for.
inline constexpr std::uint32_t no_limit = 0xffffffff;

// What a browse_table follows, and how much of it.
struct browse_config {
  // Keys the generator of the random delays (5.2). From the platform entropy source; no
  // default.
  random::key seed;
  const char* type = nullptr;    // "_ipp._tcp"; copied
  std::uint32_t most = no_limit; // services known at once
  bool ipv6 = false;             // also asks for IPv6 addresses, and takes a service with one alone
  // Also asks for what a service says of itself, and tells of it once that is known, or was
  // asked for twice: one without a text says that it has none (RFC 6763 6.1).
  bool texts = false;

  // Refuses a type that is none, and no place at all.
  [[nodiscard]] constexpr bool valid() const noexcept {
    return type != nullptr && valid_service_type(type) && most != 0;
  }
};

// Counted since the table was made.
struct browse_stats {
  std::uint64_t questions = 0;  // messages written
  std::uint64_t suppressed = 0; // questions that another host asked for us (7.3)
  std::uint64_t left_out = 0;   // announcements of a service that found no place
  std::uint64_t no_memory = 0;  // of these, for want of memory
  std::uint64_t pushed_out = 0; // incomplete services that gave their place to a new one
  std::uint64_t malformed = 0;  // messages that ended before what they announced
};

// `Memory`: an allocator (alloc::allocator; a stateful one as alloc::allocator_ref) that the
// blocks of the services come from. One core, no synchronization.
template <alloc::allocator Memory = alloc::default_pool>
class browse_table {
public:
  // Throws: invalid_argument for a type that is no valid_service_type()
  // (text_error::service_type), or for `most` 0.
  browse_table(const browse_config& config, time::instant now, Memory memory = {});
  browse_table(const browse_table&) = delete;
  browse_table& operator=(const browse_table&) = delete;
  ~browse_table();

  // A message that came on port 5353 of this network, from `from` (an IPv4 source as its
  // mapped address). A response's sender must have port 5353 (6), which the caller checks,
  // as it drops what this host sent itself. Anything may be in it.
  void heard(std::span<const std::byte> message, const io::ipv6_address& from,
             time::instant now) noexcept;

  // Writes the next message due by `now` for the group, and returns its size; 0 when none
  // is due. Call it until it returns 0. `out` has room for 600 bytes at least; known answers
  // that do not fit go into further messages (7.2).
  [[nodiscard]] std::size_t write_question(std::span<std::byte> out, time::instant now) noexcept;

  // The next change that the program has not been told of. Nothing is queued: a service that
  // came and went since the last call is not told of, one that moved twice is told of once.
  [[nodiscard]] std::optional<service_news> take_news(time::instant now) noexcept;
  // For a driver with several tables, which finds out by itself what is news to its program:
  // whether there was any here. It then counts as told.
  bool take_all_news(time::instant now) noexcept;

  // The earliest time at which write_question() or take_news() can have something that they
  // do not have at `now`.
  [[nodiscard]] time::instant next_due(time::instant now) const noexcept {
    return std::min(next_question(now), next_news(now));
  }
  // The two parts of it, for a driver whose program takes its news in its own time: news that
  // nobody has taken is due at `now`, for as long as it waits.
  [[nodiscard]] time::instant next_question(time::instant now) const noexcept;
  [[nodiscard]] time::instant next_news(time::instant now) const noexcept;

  // The host is in the network anew, or in another one: the type is asked for as at the
  // start (5.2). What is known stays until its time runs out.
  void ask_anew(time::instant now) noexcept {
    ask_type_ = now + between_ms(20, 120);
    type_wait_ = time::seconds(1);
  }
  // The host may have been away, or be in another network (10.4): what is known is believed
  // for `rest` at most, unless it is heard again. Whoever still has it is not told that it is
  // known, and so answers the question of an ask_anew().
  void doubt(time::instant now, time::duration rest) noexcept;

  // Calls `visit(const service_news&)` for each service that is complete at `now`, whether the
  // program was told of it or not.
  template <class Visit>
  void each(time::instant now, Visit visit) const {
    for (const place* p = first_; p != nullptr; p = p->next)
      if (p->whole(now))
        visit(news_of(*p, service_change::came, now));
  }
  // The same without a copy, `visit(const service_view&)`.
  template <class Visit>
  void each_view(time::instant now, Visit visit) noexcept {
    for (place* p = first_; p != nullptr; p = p->next)
      if (p->whole(now)) {
        const host_addresses at = p->addresses(now);
        visit(service_view{.label = {p->label + 1, p->label[0]},
                           .host = p->host,
                           .port = p->port,
                           .address = at.four,
                           .address6 = at.six,
                           .link_local = at.link_local,
                           .text = p->text(),
                           .mark = p->mark});
      }
  }
  // Takes `mark` off every service that has it, complete or not.
  void clear_mark(const void* mark) noexcept {
    for (place* p = first_; p != nullptr; p = p->next)
      if (p->mark == mark)
        p->mark = nullptr;
  }

  [[nodiscard]] std::size_t known() const noexcept { return count_; } // incomplete ones too
  [[nodiscard]] const browse_stats& stats() const noexcept { return stats_; }

private:
  // How long a record is believed, and when it is asked for again.
  struct record_life {
    time::instant until = time::instant::min();
    time::instant heard{};
    time::instant ask_at = time::instant::max(); // max(): no more
    std::uint32_t ttl = 0;                       // in seconds, as heard
    std::uint8_t asked = 0;                      // times since it was heard
    bool doubted = false;                        // since it was heard: doubt()
    [[nodiscard]] bool alive(time::instant now) const noexcept { return now < until; }
  };
  // One of each kind that a host has.
  struct host_addresses {
    io::ipv4_address four{};
    io::ipv6_address six{}, link_local{};
    constexpr bool operator==(const host_addresses&) const noexcept = default;
  };
  // One service: the label from its PTR record, the host and port from its SRV record, the
  // addresses from the host's A and AAAA records, and what its TXT record says.
  struct place {
    place* next = nullptr;
    void* mark = nullptr; // service_view's
    record_life ptr, srv, addr, addr6, addr_local, said;
    std::byte* text_data = nullptr; // a block of text_size bytes
    std::uint16_t text_size = 0;
    std::uint8_t text_asked = 0; // how often, before it was first heard
    bool text_new = false;       // since the program was told
    time::instant text_by{};     // from then on the service is whole without one; past once heard
    time::instant ask_missing = time::instant::max(); // when its missing part is asked for
    time::duration missing_wait{};                    // the pause after that question
    time::instant lacking_since{};                    // while incomplete
    io::ipv6_address from{};                          // who announced it first
    io::ipv4_address address{};
    io::ipv6_address address6{}, link_local{};
    host_addresses told_at{};
    std::uint32_t serial = 0; // grows from place to place, in the list's order
    std::uint16_t port = 0, told_port = 0;
    bool told = false;        // the program knows that it is there
    bool host_new = false;    // the host changed since the program was told
    std::uint8_t label[64]{}; // its size, then its bytes: as in a name
    dns::name host{};
    [[nodiscard]] bool located(time::instant now) const noexcept {
      return addr.alive(now) || addr6.alive(now) || addr_local.alive(now);
    }
    [[nodiscard]] bool whole(time::instant now) const noexcept {
      return ptr.alive(now) && srv.alive(now) && located(now) && text_by <= now;
    }
    [[nodiscard]] host_addresses addresses(time::instant now) const noexcept {
      return {addr.alive(now) ? address : io::ipv4_address{},
              addr6.alive(now) ? address6 : io::ipv6_address{},
              addr_local.alive(now) ? link_local : io::ipv6_address{}};
    }
    [[nodiscard]] std::string_view text() const noexcept {
      return {reinterpret_cast<const char*>(text_data), text_size};
    }
  };

  static constexpr time::duration question_gap = time::nanoseconds(1'000'000'000 / 6);
  static constexpr std::uint32_t longest_ttl = 86400; // believed at most a day
  static constexpr std::uint8_t most_refreshes = 4;   // questions for a record in one life (5.2)

  time::duration between_ms(std::int64_t lo, std::int64_t hi) noexcept {
    return time::microseconds(rng_.between(lo * 1000, hi * 1000));
  }
  void believe(record_life& life, std::uint32_t ttl, time::instant now) noexcept;
  void plan_refresh(record_life& life) noexcept;
  // Whether the record is to be asked for again now; that is then planned as done.
  static bool refresh_due(const record_life& life, time::instant now) noexcept {
    return life.alive(now) && life.ask_at <= now;
  }
  void refreshed(record_life& life) noexcept {
    ++life.asked;
    plan_refresh(life);
  }
  [[nodiscard]] bool lacks_text(const place& p, time::instant now) const noexcept {
    return texts_ && !p.said.alive(now);
  }
  // Its missing part, if one is, is asked for soon; or no more, if it has all.
  void look_at(place& p, time::instant now) noexcept;
  // Writes the questions for the missing parts by `ask(name, type)`; whether one went.
  template <class Ask>
  bool ask_missing_parts(place& p, Ask ask, time::instant now) noexcept;

  void heard_response(dns::reader r, const dns::header& h, std::span<const std::byte> message,
                      const io::ipv6_address& from, time::instant now) noexcept;
  void heard_query(dns::reader r, const dns::header& h, std::span<const std::byte> message,
                   time::instant now) noexcept;
  void on_pointer(std::span<const std::byte> message, const dns::reader::record& rr,
                  const io::ipv6_address& from, time::instant now) noexcept;
  void on_service(std::span<const std::byte> message, const dns::reader::record& rr,
                  time::instant now) noexcept;
  // The addresses of its host, which is new to it, from another service there.
  void take_addresses(place& p, time::instant now) noexcept;
  void on_text(const dns::reader::record& rr, time::instant now) noexcept;
  // `replace` false: refreshes what is known; true: takes an address that is not.
  void on_address(const dns::reader::record& rr, bool replace, time::instant now) noexcept;
  void on_address6(const dns::reader::record& rr, bool replace, time::instant now) noexcept;
  // The same for one address, `held` by a record of the life `life`.
  template <class Address>
  void on_address_of(const Address& address, Address& held, record_life& life,
                     const dns::reader::record& rr, bool replace, time::instant now) noexcept;
  // The place of the instance `name`, or null.
  place* find(const dns::name& name) noexcept;
  // The instance name of `p`, for a question.
  [[nodiscard]] dns::name instance_name(const place& p) const noexcept;
  // Whether `name` is one label and then the type's name.
  [[nodiscard]] bool is_instance(const dns::name& name) const noexcept;
  place* new_place(const io::ipv6_address& from, time::instant now) noexcept;
  void drop(place* p) noexcept;
  // The type's question was asked, by this host or by another: whatever was due `by` then
  // is not asked for again before its next time.
  void type_asked(time::instant now, time::instant by) noexcept;
  [[nodiscard]] bool type_due(time::instant by) const noexcept;
  // Whether a PTR record of `p` goes with the question as a known answer (7.1).
  [[nodiscard]] static bool known_answer(const place& p, time::instant now) noexcept;
  // Writes the known answers after known_until_, as many as `room` bytes of message hold;
  // more_known_ says whether some are left. Returns how many.
  std::uint16_t write_known(dns::writer& w, std::size_t room, time::instant now) noexcept;
  // From when on a question about a missing part may go out.
  [[nodiscard]] time::instant missing_allowed() const noexcept {
    return missing_paid_ - (time::seconds(1) - question_gap);
  }
  [[nodiscard]] static bool has_news(const place& p, time::instant now) noexcept {
    const bool moved =
        p.host_new || p.text_new || p.addresses(now) != p.told_at || p.port != p.told_port;
    return p.whole(now) ? !p.told || moved : p.told;
  }
  // The program knows of the place what there is at `now`.
  static void tell(place& p, time::instant now) noexcept;
  // Drops the services that the network has forgotten and the program need not hear of, and
  // plans questions for the parts that are missing.
  void sweep(time::instant now) noexcept;
  static service_news news_of(const place& p, service_change what, time::instant now) noexcept;

  place* first_ = nullptr;
  std::uint32_t count_ = 0, most_;
  bool ipv6_, texts_;
  std::uint32_t last_serial_ = 0;
  // A question's known answers can take several messages: whether some are still to go, and
  // the serial of the last place whose answer went.
  bool more_known_ = false;
  std::uint32_t known_until_ = 0;
  time::instant ask_type_;                      // the next question for the type
  time::duration type_wait_ = time::seconds(1); // the pause after it
  time::instant missing_paid_{}; // questions for missing parts are paid for up to here
  dns::name type_{};             // _ipp._tcp.local
  random::generator rng_;
  browse_stats stats_;
  [[no_unique_address]] Memory memory_;
};

} // namespace vtr::mdns

#include <vtr/mdns/detail/browse_impl.hpp> // IWYU pragma: keep
