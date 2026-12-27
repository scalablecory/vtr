// Which of the messages heard on port 5353 are our own (RFC 6762 14, 15). A system gives each
// program what every program of the computer sends to the group, its own messages too, and all
// of them have the computer's address and port 5353 as their source. So a program that shares
// the port keeps what it sent for two seconds and knows it again:
//
//   mdns::own_messages own(key);
//   own.sent(message, link, now);                   // before each send
//   if (own.heard(message, link, now) != mdns::echo::no) ...
//
// One list serves all links of a program, because two of them may be one cable (14: a laptop
// with a cable and wireless, bridged by the router). A message is kept as a keyed hash.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vtr/core/panic.hpp>
#include <vtr/random/siphash.hpp>
#include <vtr/time/time.hpp>

namespace vtr::mdns {

// Whose a heard message is: another program's, ours that went out on this link, or ours that
// went out on another one.
enum class echo : std::uint8_t { no, here, other_link };

// The messages that a program sent in the last two seconds, over all its links.
class own_messages {
public:
  static constexpr unsigned max_links = 32;
  // For as long as a message is known again. A network that echoes does it within milliseconds.
  static constexpr time::duration kept_for = time::seconds(2);
  // An announcement of eight services is a dozen datagrams to each family's group.
  static constexpr std::size_t capacity = 64;

  // `secret`: from entropy, so that nobody can write a message that passes for ours.
  explicit own_messages(const random::key& secret) noexcept : secret_(secret) {}

  // The message is about to go out on `link`, a number under max_links. When the list is full
  // it takes the oldest one's place, whose echo is then another program's message.
  void sent(std::span<const std::byte> message, unsigned link, time::instant now) noexcept {
    VTR_ASSERT(link < max_links);
    entries_[next_] = {random::siphash13(secret_, message), now + kept_for, link, 0};
    next_ = (next_ + 1) % capacity;
  }

  // A message from this computer's address and port 5353 arrived on `link`. Each that we sent
  // counts once on each link, so that the same bytes from another program are heard.
  [[nodiscard]] echo heard(std::span<const std::byte> message, unsigned link,
                           time::instant now) noexcept {
    VTR_ASSERT(link < max_links);
    const std::uint64_t hash = random::siphash13(secret_, message);
    for (entry& e : entries_)
      if (e.hash == hash && now < e.until && (e.heard_on & (1u << link)) == 0) {
        e.heard_on |= 1u << link;
        return e.link == link ? echo::here : echo::other_link;
      }
    return echo::no;
  }

private:
  struct entry {
    std::uint64_t hash = 0;
    time::instant until{}; // the entry is empty from then on
    std::uint32_t link = 0;
    std::uint32_t heard_on = 0; // bit n: on link n
  };
  random::key secret_;
  std::array<entry, capacity> entries_{};
  std::size_t next_ = 0; // the oldest entry
};

} // namespace vtr::mdns
