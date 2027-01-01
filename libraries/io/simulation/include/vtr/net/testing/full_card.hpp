// A network card with few places, in front of a simulated host's: for tests of what a program does
// when its frame is refused (no_buffer_space) instead of sent.
//
//   net::testing::full_card card(host.net);  // refuses everything from now on
//   card.places = 1;                         // takes one frame, and then refuses again
//
// The stack has its own card again when this ends.
#pragma once

#include <cstddef>
#include <cstdint>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/io/error.hpp>
#include <vtr/net/stack.hpp>

namespace vtr::net::testing {

// See the top of this file. `of` outlives it, and is attached.
class full_card {
public:
  explicit full_card(stack& of) : on_(&of), next_(of.swap_transmitter({&full_card::take, this})) {}
  full_card(const full_card&) = delete;
  full_card& operator=(const full_card&) = delete;
  ~full_card() { (void)on_->swap_transmitter(next_); }

  std::size_t places = 0;             // free now; each frame takes one, and none comes back
  std::size_t taken = 0, refused = 0; // frames so far

private:
  static io::result<void> take(void* self, lease frame, std::uint32_t segment_size) noexcept {
    full_card& card = *static_cast<full_card*>(self);
    if (card.places == 0) {
      ++card.refused;
      return std::unexpected(io::error::no_buffer_space);
    }
    --card.places;
    ++card.taken;
    return card.next_.fn(card.next_.ctx, std::move(frame), segment_size);
  }
  stack* on_;
  stack::transmitter next_;
};

} // namespace vtr::net::testing
