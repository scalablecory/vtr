// Tells of each Ethernet frame that Linux sends to the device tap0, until Ctrl-C. The card alone,
// without a board, an executor or a network stack.
#include <cstdio>
#include <vtr/desk/ctrl_c.hpp>
#include <vtr/desk/network_card.hpp>
#include <vtr/pools/buffer_pool.hpp>

namespace {

unsigned at(std::span<const std::byte> bytes, std::size_t i) {
  return std::to_integer<unsigned>(bytes[i]);
}

vtr::task<void> tell_frames(vtr::desk::network_card& card, vtr::io::cancel_token stop, bool& over) {
  vtr::fixed_buffer_pool<2048, 1> pool;
  while (!stop.requested()) {
    const auto got = co_await card.receive(pool.try_acquire(), stop);
    if (!got.status) // Ctrl-C, or a frame of more than 2048 bytes
      continue;
    const std::span<const std::byte> frame = got.buffer.bytes(); // 14 at least
    std::printf("%zu bytes of type %02x%02x to %02x:%02x:%02x:%02x:%02x:%02x\n", frame.size(),
                at(frame, 12), at(frame, 13), at(frame, 0), at(frame, 1), at(frame, 2),
                at(frame, 3), at(frame, 4), at(frame, 5));
    std::fflush(stdout);
  }
  over = true;
}

void print(void* /*nobody*/, std::string_view line) noexcept {
  std::fprintf(stderr, "%.*s\n", static_cast<int>(line.size()), line.data());
}

} // namespace

// guide: card
int main() try {
  vtr::uring::ring ring;
  if (!ring.init())
    return 1; // this Linux gives no io_uring to this program
  vtr::desk::ctrl_c off(ring);
  vtr::desk::network_card card(ring, "tap0", {.tell = &print});
  bool over = false;
  const vtr::task<void> work = tell_frames(card, off.token(), over);
  work.handle().resume();
  while (!over)
    ring.wait(vtr::uring::monotonic_clock{}.now() + vtr::time::seconds(60));
  return 0;
} catch (const vtr::failure&) {
  return 1; // `print` has said why
}
// guide: end
