// The packets that are being put together (RFC 791 3.2, RFC 8200 4.5), for both families and any
// memory: which piece belongs to which packet, when a packet's time is over, and who goes when all
// places are taken. reassembler.hpp makes packets of it; a stack with leases uses it itself.
//
// The policy (decision 0240). Pieces of one packet that overlap spoil it (RFC 5722 for IPv6, the
// same for IPv4), but for an exact repeat, which is ignored. A spoiled packet gives its memory
// back and keeps its place until its time is over, so that its other pieces do not start it
// anew. When all places are taken, a source that has half of them loses its oldest packet, and
// else the oldest of all goes. Whoever writes many sources can still push the others out: ask for
// pieces only where they are needed.
#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <vtr/ip/reassembly.hpp>
#include <vtr/time/time.hpp>

namespace vtr::ip {

// Where the memory for a packet comes from. `place` is the packet's, below the number of places,
// for a store that has a buffer for each. bytes() is the same memory until release().
template <class S>
concept fragment_store = requires(S& store, typename S::buffer& buffer, std::size_t place) {
  { store.acquire(place) } noexcept -> std::same_as<std::optional<typename S::buffer>>;
  { store.bytes(buffer) } noexcept -> std::same_as<std::span<std::byte>>;
  { store.release(buffer) } noexcept;
};

// What tells packets apart.
template <class Address>
struct fragment_key {
  Address from{}, to{};
  std::uint32_t id = 0;
  std::uint8_t protocol = 0; // IPv4 only (RFC 791 3.2); 0 for IPv6
  friend bool operator==(const fragment_key&, const fragment_key&) = default;
};

// What a piece did.
enum class piece_result : std::uint8_t {
  waiting,   // it is kept, or is a repeat: others are missing
  whole,     // it was the last one
  spoiled,   // it contradicts the others or is too large: its packet is given up
  late,      // its packet was given up before
  no_memory, // the store has none now: the piece is lost, and may come again
};

// The table over the caller's places, with a Store for the data.
template <class Address, fragment_store Store>
class fragment_table {
public:
  using buffer = typename Store::buffer;
  using key = fragment_key<Address>;

  // A place for one packet. The caller owns the places, and may read what is in them.
  struct place {
    key who;
    time::instant until; // when its time is over
    std::optional<buffer> memory;
    fragment_tracker pieces;
    bool taken = false; // with no `memory`: a packet that was spoiled
  };
  // What add() did with a piece.
  struct outcome {
    piece_result result;
    fragment_tracker::result why = fragment_tracker::result::incomplete; // for `spoiled`
    place* at = nullptr;  // for `waiting` and `whole`: the packet's
    bool begun = false;   // it was the first piece of its packet
    bool evicted = false; // another packet had to go for it
  };

  // `places` outlives the table. Each packet has `limit` from its first piece on. The first
  // `headroom` bytes of each buffer are left to the caller, for a header.
  fragment_table(std::span<place> places, time::duration limit, std::size_t headroom,
                 Store store = {}) noexcept
      : places_(places), limit_(limit), headroom_(headroom), store_(std::move(store)) {}
  fragment_table(const fragment_table&) = delete;
  fragment_table& operator=(const fragment_table&) = delete;

  // Takes a piece: `data` belongs at byte `offset`, and `more` is the flag of its header. After
  // `whole` the packet stays until drop(). Take what is over with next_expired() first.
  outcome add(const key& who, std::uint32_t offset, std::span<const std::byte> data, bool more,
              time::instant now) noexcept {
    bool evicted = false;
    place* at = find(who);
    const bool begun = at == nullptr;
    if (begun) {
      at = room_for(who, evicted);
      if (at == nullptr)
        return {piece_result::no_memory};
      at->memory = store_.acquire(static_cast<std::size_t>(at - places_.data()));
      if (!at->memory || store_.bytes(*at->memory).size() < headroom_) {
        drop(*at);
        return {.result = piece_result::no_memory, .evicted = evicted};
      }
      at->who = who;
      at->until = now + limit_;
      at->pieces.reset();
      at->taken = true;
    } else if (!at->memory) {
      return {piece_result::late};
    }
    using enum fragment_tracker::result;
    const auto got =
        at->pieces.add(store_.bytes(*at->memory).subspan(headroom_), offset, data, more);
    if (got == incomplete)
      return {piece_result::waiting, got, at, begun, evicted};
    if (got == complete)
      return {piece_result::whole, got, at, begun, evicted};
    give_back(*at);
    return {piece_result::spoiled, got, nullptr, begun, evicted};
  }

  // Frees a place: its packet has been read, or its time is over.
  void drop(place& at) noexcept {
    give_back(at);
    at.taken = false;
  }
  // A packet whose time is over; drop() it after any report (RFC 1122 3.3.2, RFC 8200 4.5).
  [[nodiscard]] place* next_expired(time::instant now) noexcept {
    for (place& at : places_)
      if (at.taken && now >= at.until)
        return &at;
    return nullptr;
  }
  // When the next one's is.
  [[nodiscard]] time::instant next_deadline() const noexcept {
    time::instant first = time::instant::max();
    for (const place& at : places_)
      if (at.taken && at.until < first)
        first = at.until;
    return first;
  }
  // All the bytes of a packet's memory: the headroom, then its data as far as it has come.
  [[nodiscard]] std::span<std::byte> bytes(place& at) noexcept { return store_.bytes(*at.memory); }

private:
  place* find(const key& who) noexcept {
    for (place& at : places_)
      if (at.taken && at.who == who)
        return &at;
    return nullptr;
  }
  place* room_for(const key& who, bool& evicted) noexcept {
    place *oldest = nullptr, *own = nullptr;
    std::size_t of_this_source = 0;
    for (place& at : places_) {
      if (!at.taken)
        return &at;
      if (oldest == nullptr || at.until < oldest->until)
        oldest = &at;
      if (at.who.from == who.from) {
        ++of_this_source;
        if (own == nullptr || at.until < own->until)
          own = &at;
      }
    }
    if (own != nullptr && of_this_source * 2 >= places_.size())
      oldest = own;
    if (oldest != nullptr) {
      evicted = true;
      drop(*oldest);
    }
    return oldest;
  }
  void give_back(place& at) noexcept {
    if (at.memory)
      store_.release(*at.memory);
    at.memory.reset();
  }

  std::span<place> places_;
  time::duration limit_;
  std::size_t headroom_;
  [[no_unique_address]] Store store_;
};

} // namespace vtr::ip
