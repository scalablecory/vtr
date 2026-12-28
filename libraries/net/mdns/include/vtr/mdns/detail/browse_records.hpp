// What a mdns::browse_table (vtr/mdns/browse.hpp) keeps of the records that it heard, for the parts
// that are the same for every table: how long one is believed, and when a question goes out.
//
// A bare section number in this file, such as "(5.2)", is RFC 6762's.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <vtr/core/intrusive.hpp>
#include <vtr/dns/message.hpp>
#include <vtr/io/address.hpp>
#include <vtr/mdns/hash_tree.hpp>
#include <vtr/random/siphash.hpp>
#include <vtr/time/time.hpp>
#include <vtr/time/timer_heap.hpp>

namespace vtr::mdns::detail {

inline constexpr std::uint16_t flush_bit = 0x8000;      // of a record's class (10.2)
inline constexpr std::uint16_t truncated_flag = 0x0200; // of a message's header (7.2)

// Whether a host gave itself this address, for its own link alone: it may have others.
constexpr bool of_link_alone(const io::ipv6_address& a) noexcept {
  return a.is_v4_mapped() ? a.v4().octet(0) == 169 && a.v4().octet(1) == 254 : a.is_link_local();
}

// Whether a time to live is that of a goodbye (10.1); the top bit means 0 (RFC 2181 8).
constexpr bool is_goodbye(std::uint32_t ttl) noexcept { return ttl == 0 || ttl > 0x7fffffffu; }

// What an NSEC record says that its name has (6.1): a bit for each type below 256, as RFC 4034
// 4.1.2 has them. Type 0 is none: no name has it.
class types_there {
public:
  // `rdata` lies in `message`. Nothing for a record that is not of the one form that a querier has
  // to know: a name, whichever it is, then one block, of the types below 256.
  static std::optional<types_there> read(std::span<const std::byte> message,
                                         std::span<const std::byte> rdata) noexcept {
    const auto start = static_cast<std::size_t>(rdata.data() - message.data());
    dns::reader r(message.first(start + rdata.size()));
    r.seek(start);
    dns::name next;
    if (!r.read_name(next))
      return std::nullopt;
    const std::span<const std::byte> block = rdata.subspan(r.offset() - start);
    if (block.size() < 3 || block.size() > 34 || block[0] != std::byte{0} ||
        std::to_integer<std::size_t>(block[1]) != block.size() - 2)
      return std::nullopt;
    return types_there(block.subspan(2));
  }
  [[nodiscard]] bool has(std::uint16_t type) const noexcept {
    const std::size_t at = type / 8u;
    return at < bits_.size() && (std::to_integer<unsigned>(bits_[at]) & (0x80u >> type % 8u)) != 0;
  }

private:
  explicit types_there(std::span<const std::byte> bits) noexcept : bits_(bits) {}
  std::span<const std::byte> bits_; // in the message
};
// So long at most it is believed that a name has no record of a type: as long as the records live
// that a host has (10), so that who missed the news of one asks for it soon.
inline constexpr std::uint32_t longest_none = 120; // seconds

// How long a record is believed, and when it is asked for again.
struct record_life {
  static constexpr std::uint32_t longest_ttl = 86400; // believed at most a day

  time::instant until = time::instant::min();
  time::instant heard{};
  time::instant ask_at = time::instant::max(); // max(): no more
  std::uint32_t ttl = 0;                       // in seconds, as heard; 0: never heard
  std::uint8_t step = 0;                       // which of its questions ask_at is
  bool doubted = false;                        // since it was heard: browse_table::doubt()
  bool leaving = false; // it said goodbye, or another took its place: its last second

  [[nodiscard]] bool alive(time::instant now) const noexcept { return now < until; }
  [[nodiscard]] bool stays(time::instant now) const noexcept { return alive(now) && !leaving; }

  // Heard with this time to live. The next question is the caller's to plan.
  void believe(std::uint32_t seconds, time::instant now) noexcept {
    if (is_goodbye(seconds)) {
      leaves(now);
      return;
    }
    ttl = std::min(seconds, longest_ttl);
    heard = now;
    until = now + time::seconds(ttl);
    doubted = leaving = false;
  }
  void leaves(time::instant now) noexcept {
    until = std::min(until, now + time::seconds(1));
    ask_at = time::instant::max();
    leaving = true;
  }
  void doubt(time::instant now, time::duration rest, time::instant ask) noexcept {
    until = std::min(until, now + rest);
    ask_at = alive(now) ? ask : time::instant::max();
    doubted = true;
  }

  // Its questions are at 80, 85, 90 and 95 % of its time, and up to 2 % later (5.2): the next one
  // after `now`, however many have passed meanwhile. One alone of a life under a minute, and none
  // of one under ten seconds.
  template <class Between>
  void plan_question(time::instant now, Between between) noexcept {
    ask_at = time::instant::max();
    if (doubted || leaving)
      return;
    const unsigned questions = ttl >= 60 ? 4 : ttl >= 10 ? 1 : 0;
    for (step = 0; step < questions; ++step)
      if (question_time() > now) {
        ask_at = question_time() + between(ttl * std::int64_t{20});
        return;
      }
  }
  // When the planned question was due at the earliest.
  [[nodiscard]] time::instant question_time() const noexcept {
    return heard + time::milliseconds(std::int64_t{ttl} * 10 * (80 + 5 * step));
  }
};

// Whether the data of a TXT record are what a service without a text sends: a single zero byte
// (RFC 6763 6.1), or, against that, none.
constexpr bool says_nothing(std::span<const std::byte> text) noexcept {
  return std::ranges::all_of(text, [](std::byte each) { return each == std::byte{0}; });
}

inline std::span<const std::uint8_t> bytes_of(const dns::name& name) noexcept {
  return {name.bytes, name.size};
}

// The hash of an address, in which every bit counts.
inline std::uint64_t hash_of(const random::key& key, const io::ipv6_address& address) noexcept {
  return random::siphash13(key, std::as_bytes(std::span(address.bytes)));
}

// Who sent records, for as long as something is known from there.
struct sender : hash_node {
  io::ipv6_address address{};
  std::uint32_t services = 0; // that have not ended, and count for browse_config::most
  std::uint32_t users = 0;    // services and hosts that point here
  std::int64_t turn = 0;      // of its last first question
};

struct by_time : time::timer_node {};
struct by_order : time::timer_node {};

// The questions for one part that a service or a host lacks. Each part has pauses of its own, so
// that a word of the owner about one does not hold up the other.
struct missing_part {
  static constexpr time::duration first_wait = time::seconds(1), longest_wait = time::seconds(3600);

  time::instant ask = time::instant::max(); // the next question; max(): it is not lacked
  time::instant none_until{}; // its owner said that it is not there: no question before then
  time::duration wait{};      // the pause after that question

  [[nodiscard]] bool lacked() const noexcept { return ask != time::instant::max(); }
  // When the question is due; max(): never.
  [[nodiscard]] time::instant due() const noexcept {
    return lacked() ? std::max(ask, none_until) : ask;
  }
  // It was asked for already, since it is lacked.
  [[nodiscard]] bool repeats() const noexcept { return wait != first_wait; }
  // What its owner said is not so any more. asked() still sees how long that held a question up.
  void may_be_there(time::instant now) noexcept { none_until = std::min(none_until, now); }
  void asked(time::instant now) noexcept {
    // Each pause is twice the last one at least (5.2), also after one that its owner's word made
    // longer. The question before this one went out half of `wait` before `ask`.
    if (repeats() && none_until > ask)
      wait = std::min((now - ask) * 2 + wait, longest_wait);
    ask = now + wait;
    wait = std::min(wait * 2, longest_wait);
  }
};

// What questions are about: a service or a host.
struct subject : hash_node, by_time, by_order {
  // The orders of questions: records that end soon, the first ones, the repeated ones.
  static constexpr std::int64_t first_ones = std::int64_t{1} << 61, repeated = first_ones * 2;

  sender* from = nullptr;
  // Of a service its place (SRV) and its text, of a host its IPv4 and its IPv6 addresses.
  std::array<missing_part, 2> parts{};
  std::int64_t turn = 0; // of its first question among the others; 0: none given yet
  bool is_host = false;

  // When the next question about what it lacks is due; max(): never.
  [[nodiscard]] time::instant missing_due() const noexcept {
    return std::min(parts[0].due(), parts[1].due());
  }
  // Whether what is due now has a part that was not asked for yet.
  [[nodiscard]] bool asks_first(time::instant now) const noexcept {
    return std::ranges::any_of(
        parts, [&](const missing_part& part) { return part.due() <= now && !part.repeats(); });
  }
  // It lacks a part, or (not `lacks`) no more: when that is asked for.
  void lack(std::size_t which, bool lacks, time::instant ask) noexcept {
    missing_part& part = parts[which];
    if (!lacks) {
      part.ask = time::instant::max();
    } else if (!part.lacked()) {
      part.ask = ask;
      part.wait = missing_part::first_wait;
      if (const missing_part& other = parts[1 - which]; !other.lacked() || other.repeats())
        turn = 0;
    }
  }
};

// The questions of a message that is being written.
struct questions {
  dns::writer& into;
  std::size_t room; // of the whole message
  std::uint16_t count = 0;
  bool full = false; // one found no room: it stays due, for the next message

  // False when there is no room.
  [[gnu::cold]] bool ask(const dns::name& name, std::uint16_t type) noexcept {
    if (into.size() + name.size + 4 > room) {
      full = true;
      return false;
    }
    into.write_question(name, type, dns::class_in);
    ++count;
    return true;
  }
};

// An address of a host, an IPv4 one mapped.
struct host_address : hash_node {
  host_address* next = nullptr;
  io::ipv6_address address{};
  record_life life{};
};

} // namespace vtr::mdns::detail
