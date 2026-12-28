// What a mdns::browse_table (vtr/mdns/browse.hpp) keeps of the records that it heard, for the parts
// that are the same for every table: how long one is believed, and when a question goes out.
//
// A bare section number in this file, such as "(5.2)", is RFC 6762's.
#pragma once

#include <algorithm>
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

// What questions are about: a service or a host.
struct subject : hash_node, by_time, by_order {
  // The orders of questions: records that end soon, the first ones, the repeated ones.
  static constexpr std::int64_t first_ones = std::int64_t{1} << 61, repeated = first_ones * 2;

  sender* from = nullptr;
  time::instant ask_missing = time::instant::max(); // for the parts that it lacks; max(): never
  time::instant none_until{};    // its owner said that what it lacks is not there: not before then
  time::duration missing_wait{}; // the pause after that question
  std::int64_t turn = 0;         // of its first question among the others; 0: none given yet
  bool is_host = false;
  bool repeats = false; // what it lacks was asked for already

  // When the question about what it lacks is due; max(): never.
  [[nodiscard]] time::instant missing_due() const noexcept {
    return ask_missing == time::instant::max() ? ask_missing : std::max(ask_missing, none_until);
  }
  // It lacks a part, or (not `lacks`) no more: when that is asked for.
  void lack(bool lacks, time::instant ask) noexcept {
    if (!lacks) {
      ask_missing = time::instant::max();
    } else if (ask_missing == time::instant::max()) {
      ask_missing = ask;
      missing_wait = time::seconds(1);
      repeats = false;
      turn = 0;
    }
  }
  void asked_missing(time::instant now) noexcept {
    // Each pause is twice the last one at least (5.2), also after one that its owner's word made
    // longer. The question before this one went out half of missing_wait before ask_missing.
    if (repeats && none_until > ask_missing)
      missing_wait =
          std::min((now - ask_missing) * 2 + missing_wait, time::duration(time::seconds(3600)));
    ask_missing = now + missing_wait;
    missing_wait = std::min(missing_wait * 2, time::seconds(3600)); // (5.2)
    repeats = true;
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
