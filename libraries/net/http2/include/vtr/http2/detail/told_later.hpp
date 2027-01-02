// The streams whose record went while the connection's output held unflushed bytes, until the flush
// tells their handler (server.hpp's stream_done and told_written). Their IDs lie in a table from
// the connection's memory, taken when the first comes and doubled as more do; it is kept for the
// next flush and given back with the connection.
#pragma once

#include <cstdint>
#include <span>
#include <vtr/arena/arena.hpp>
#include <vtr/http2/detail/supply.hpp>

namespace vtr::http2::detail {

class told_later {
public:
  told_later() noexcept = default;
  told_later(const told_later&) = delete;
  told_later& operator=(const told_later&) = delete;
  ~told_later() { give(); }

  // Where its table comes from; set before the first add, and outlives this.
  void use(alloc::page_supply& memory) noexcept { memory_ = &memory; }
  void add(std::uint32_t stream) noexcept {
    if (count_ == room_)
      grow();
    ids_[count_++] = stream;
  }
  void clear() noexcept { count_ = 0; }
  // In the order in which they were added.
  [[nodiscard]] std::span<const std::uint32_t> ids() const noexcept { return {ids_, count_}; }

private:
  void grow() noexcept {
    const std::uint32_t room = room_ == 0 ? 8 : room_ * 2;
    auto* const larger = static_cast<std::uint32_t*>(
        take_block(memory_, room * sizeof(std::uint32_t), alignof(std::uint32_t)));
    for (std::uint32_t i = 0; i < count_; ++i)
      larger[i] = ids_[i];
    give();
    ids_ = larger;
    room_ = room;
  }
  void give() noexcept {
    if (ids_ != nullptr)
      give_block(memory_, ids_, room_ * sizeof(std::uint32_t), alignof(std::uint32_t));
  }

  alloc::page_supply* memory_ = nullptr;
  std::uint32_t* ids_ = nullptr; // room for room_, count_ of them held
  std::uint32_t count_ = 0, room_ = 0;
};

} // namespace vtr::http2::detail
