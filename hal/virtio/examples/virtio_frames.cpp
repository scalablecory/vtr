// A lamp that is switched by Ethernet frames of its own kind, with no addresses and no sockets.
// Here the machine and its card are simulated.
#include <array>
#include <cstdio>
#include <cstring>
#include <vtr/core/endian.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/exec/when_any.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/virtio/card.hpp>
#include <vtr/virtio/testing/sim_pc.hpp>

namespace virtio = vtr::virtio;

namespace {

// guide: lamp
// A frame is 6 bytes of the receiver's address, 6 of the sender's, 2 of its kind, and then the
// message. Our kind is 0x88b5, which is free for anybody's experiments. The message is one byte,
// 1 for on and 0 for off, and the lamp sends it back to say that it is done.
template <class Card>
vtr::task<void> lamp(Card& card, vtr::buffer_pool& buffers, vtr::exec::executor& loop,
                     vtr::io::cancel_token stop) {
  while (!stop.requested()) {
    vtr::lease buffer = buffers.try_acquire();
    if (buffer.empty()) { // all are in use: come back when some are free again
      (void)co_await loop.sleep_for(vtr::time::milliseconds(1), stop);
      continue;
    }
    auto got = co_await card.receive(std::move(buffer), stop);
    if (!got.status)
      co_return; // stopped
    if (got.buffer.size() < 15)
      continue;
    std::byte* frame = got.buffer.bytes().data();
    if (vtr::load_be16(frame + 12) != 0x88b5)
      continue; // somebody else's
    std::printf("the lamp is %s\n", frame[14] == std::byte{0} ? "off" : "on");

    std::memcpy(frame, frame + 6, 6); // back to the sender, from us
    std::memcpy(frame + 6, card.mac().bytes.data(), 6);
    (void)card.try_transmit(std::move(got.buffer)); // a full card drops it, as any network may
  }
}
// guide: end

vtr::task<void> evening(vtr::exec::executor& loop) {
  (void)co_await loop.sleep_for(vtr::time::seconds(1));
}

vtr::task<void> machine_life(auto& card, vtr::buffer_pool& buffers, vtr::exec::executor& loop) {
  vtr::io::cancel_source stop;
  co_await vtr::exec::when_any(stop, evening(loop), lamp(card, buffers, loop, stop.token()));
}

std::array<std::byte, 60> frame(std::uint16_t kind, int message) {
  std::array<std::byte, 60> bytes{};  // the shortest frame that a cable carries
  std::memset(bytes.data(), 0xff, 6); // to everybody
  bytes[6] = std::byte{2};            // from the switch, 02:00:00:00:00:07
  bytes[11] = std::byte{7};
  vtr::store_be16(bytes.data() + 12, kind);
  bytes[14] = static_cast<std::byte>(message);
  return bytes;
}

} // namespace

int main() {
  vtr::sim::world world;
  vtr::sim::virtual_clock clock{world};
  vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  virtio::testing::sim_pc pc(world);
  const std::size_t slot = pc.add_card();

  vtr::paged_buffer_pool<> buffers{2048};
  virtio::card card(pc, loop, buffers); // 32 KB: in a machine it is static
  card.start(pc.first(virtio::is_card), {.interrupt = pc.line(0)});

  pc.deliver(slot, frame(0x88b5, 1));
  pc.deliver(slot, frame(0x0806, 1)); // of another kind
  pc.deliver(slot, frame(0x88b5, 0));
  vtr::exec::run(loop, machine_life(card, buffers, loop), world, pc, card);

  const auto& sent = pc.card(slot).sent;
  std::printf("%zu answers, the first to ...:%02x\n", sent.size(),
              std::to_integer<unsigned>(sent.front()[5]));
}
