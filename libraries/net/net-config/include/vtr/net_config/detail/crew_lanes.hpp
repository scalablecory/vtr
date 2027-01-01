// The crew of net::run_on_every_core (crew.hpp) on a network card with a queue for each core
// (decision 0292): a core sends on its own queue, which this calls its lane, and the card brings
// its connections' frames there. What comes to another core's lane, and what is for all, goes
// through the inboxes as with one queue. A core without a lane has core 0 send for it.
//
// Only a card that is a spreading_card compiles any of it.
//
// How such a run ends, in this order: each core but the first ends its program and its network, and
// is `over`: it still passes frames on. Core 0 then does the same, and has the card taken back.
// When that is done (`all_back`) each core sees that its lane has nothing left, and leaves.
#pragma once

#include <array>
#include <atomic>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <type_traits>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/completion.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/net/receive_spread.hpp>
#include <vtr/net/steering.hpp>
#include <vtr/net_config/detail/card_shares.hpp>
#include <vtr/net_config/detail/crew.hpp>

namespace vtr::net::detail {

// Another core's queue of a card, on that core.
template <class L>
concept card_lane = requires(L& lane, const L& seen, lease& buffer, lease frame) {
  // Whether frames can be sent and received, as of its last poll.
  { seen.running() } noexcept -> std::same_as<bool>;
  // The card's address when the queue was given to the core. While it runs.
  { seen.mac() } noexcept -> std::same_as<io::mac_address>;
  { lane.try_receive(buffer) } noexcept -> std::same_as<std::optional<io::completion<std::size_t>>>;
  { lane.try_transmit(std::move(frame)) } -> std::same_as<io::outcome<void>>;
  // Frames that it has and that have not left yet, and whether so many more find a place, which is
  // true while it does not run.
  { seen.sending() } noexcept -> std::convertible_to<std::size_t>;
  { seen.has_room(std::size_t{1}) } noexcept -> std::same_as<bool>;
  // Whether it has nothing of the core's any more, after the card was taken back.
  { seen.idle() } noexcept -> std::same_as<bool>;
};

// A card with such queues, on core 0. It spreads by net::receive_spread, whose key it was given.
template <class C>
concept spreading_card = counting_card<C> && card_lane<typename C::lane_type> &&
                         requires(const C& card, std::size_t core) {
                           // Another number: a card has started, and has_lane() is said anew.
                           { card.starts() } noexcept -> std::convertible_to<std::uint64_t>;
                           { card.has_lane(core) } noexcept -> std::same_as<bool>;
                         };

// See the top of this file.
class lanes_crew : public crew {
public:
  using key_type = receive_spread::key_type;

  // As crew's, with the key of the rule. Throws: as that.
  lanes_crew(std::size_t cores, std::size_t listeners, const random::key& key, void* board,
             ring_core ring, const key_type& spread)
      : crew(cores, listeners, key, board, ring), key_(spread) {}

  // --- core 0

  void settle(std::size_t cores, io::packet_capabilities card) noexcept {
    crew::settle(cores, card);
    rule_.emplace(key_, static_cast<std::uint16_t>(cores));
  }
  [[nodiscard]] const key_type& key() const noexcept { return key_; }
  // The card has started: whether that core sends on its lane from now on.
  void sends_itself(std::size_t core, bool does) noexcept {
    ways_[core].store(does, std::memory_order_release);
  }
  // The first of the others whose program still works, or null.
  [[nodiscard]] std::optional<std::size_t> still_works() const noexcept {
    for (std::size_t core = 1; core < cores(); ++core)
      if (!over_[core].load(std::memory_order_acquire) && !has_left(core))
        return core;
    return {};
  }
  void all_back() noexcept {
    back_.store(true, std::memory_order_release);
    something_new();
  }

  // --- any core

  [[nodiscard]] const receive_spread& rule() const noexcept { return *rule_; }
  [[nodiscard]] steer_result where(std::span<const std::byte> frame) const noexcept {
    return steer(*rule_, frame);
  }
  [[nodiscard]] bool sends_itself(std::size_t core) const noexcept {
    return ways_[core].load(std::memory_order_acquire);
  }
  // This core's program and network have ended.
  void over(std::size_t core) noexcept {
    over_[core].store(true, std::memory_order_release);
    something_new();
  }
  [[nodiscard]] bool is_back() const noexcept { return back_.load(std::memory_order_acquire); }

private:
  key_type key_;
  std::optional<receive_spread> rule_; // from settle() on, before any other core begins
  std::array<std::atomic<bool>, crew_most> ways_{}, over_{};
  std::atomic<bool> back_{false};
};

template <class Card>
using crew_for = std::conditional_t<spreading_card<Card>, lanes_crew, crew>;

} // namespace vtr::net::detail
