// The shutdown service: its messages, and the wait for a wish.
#include <algorithm>
#include <array>
#include <utility>
#include <vtr/core/endian.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/hyperv/detail/service_message.hpp>
#include <vtr/hyperv/guest.hpp>
#include <vtr/hyperv/shutdown.hpp>

namespace vtr::hyperv {

namespace {

constexpr std::uint16_t shutdown_message = 3;
// A wish's body: a reason, how many seconds the machine may take, flags, and a text of 2048 bytes
// for whoever sits at the machine. Only the flags matter here: a wish is one of three things, and
// may be "forced", that is whatever the programs say.
constexpr std::size_t wish_flags_at = detail::body_at + 8;
constexpr std::uint32_t forced = 1, restart = 2;
constexpr std::uint32_t failed_status = 0x80004005; // the host's E_FAIL

// From 3.2 on a host believes that the machine can hibernate, and before 3.1 it does not ask for
// a restart.
constexpr std::array known{detail::service_version(3, 1), detail::service_version(3, 0)};

constexpr std::size_t ring_pages = 2; // of each of the two rings, the header's included
constexpr time::duration first_pause = time::seconds(1), longest_pause = time::seconds(60);
// How long the host may take to read the yes before the channel is closed, and to make room for an
// answer.
constexpr time::duration yes_patience = time::seconds(1), room_patience = time::seconds(10);
constexpr time::duration signal_pause = time::milliseconds(100); // after one that was refused
// Messages between two turns of the loop: a host that writes as fast as it is read has no more.
constexpr unsigned messages_a_turn = 16;

// Whether the answer is in the ring. A host that could not be signaled finds it there.
bool put(vmbus_channel& channel, const outgoing_packet& answer) {
  try {
    return channel.try_send(answer);
  } catch (const io_failure&) {
    return true;
  }
}

// A host that was not signaled may never look into the ring. False if it still was not by
// `deadline`, or `stop` came first.
task<bool> signaled(vmbus_channel& channel, exec::executor& loop, time::instant deadline,
                    io::cancel_token stop) {
  while (!channel.signal_again()) {
    if (stop.requested() || loop.now() >= deadline)
      co_return false;
    (void)co_await loop.sleep_for(signal_pause, stop);
  }
  co_return true;
}

// One life of the service's channel: until a wish is granted (guest::granted_wish), the service is
// taken away or makes no sense, or `stop`. `offer` is the caller's while it waits for this:
// Clang 20 copies one into a frame that it merges with the caller's byte by byte, in 25 KB of code.
task<void> listen(guest& vm, const channel_offer& offer, std::span<std::byte> buffer,
                  io::cancel_token stop) {
  // Detached and closed by its destructor, which does not wait for the host.
  vmbus_channel channel(vm.loop());
  const bool open = co_await vm.bus().open(
      channel, offer, vm.pages(2 * ring_pages),
      {.vp = vm.vp(), .out_ring_bytes = ring_pages * shared_page_bytes}, stop);
  if (!open)
    co_return;
  vm.interrupts().attach(channel);

  bool agreed = false;
  for (unsigned heard_so_far = 1;; ++heard_so_far) {
    if (heard_so_far % messages_a_turn == 0) {
      co_await vm.loop().yield();
      if (stop.requested())
        co_return;
    }
    const wait_outcome waited = co_await channel.readable(time::instant::max(), stop);
    if (waited != wait_outcome::ready)
      co_return;
    const auto packet = channel.try_receive(buffer);
    if (!packet)
      continue;
    const auto at = static_cast<std::size_t>(packet->payload.data() - buffer.data());
    const std::span<std::byte> message = buffer.subspan(at, packet->payload.size());
    power_wish wish{};
    const shutdown_heard heard = answer_shutdown(message, agreed, wish);
    if (heard == shutdown_heard::malformed)
      continue;
    // Before the yes is out: whatever happens to it, or to this call, the wish is not lost.
    if (heard == shutdown_heard::wish)
      vm.granted_wish() = wish;
    // One answer to each message. The ring has room for the longest: none is left when the host
    // has not read the last answer yet.
    const outgoing_packet answer{.transaction = packet->transaction, .payload = message};
    while (!put(channel, answer)) {
      const wait_outcome room = co_await channel.writable(packet_bytes(0, message.size()),
                                                          vm.loop().now() + room_patience, stop);
      if (room != wait_outcome::ready)
        co_return;
    }
    const bool wished = heard == shutdown_heard::wish;
    const time::instant deadline = vm.loop().now() + (wished ? yes_patience : room_patience);
    if (channel.owes_signal() && !co_await signaled(channel, vm.loop(), deadline, stop))
      co_return;
    if (wished) {
      // The ring is empty when its longest packet fits: the host has read the yes.
      (void)co_await channel.writable(channel.packet_max(), deadline, stop);
      co_return;
    }
    if (heard == shutdown_heard::refused)
      co_return;
  }
}

} // namespace

shutdown_heard answer_shutdown(std::span<std::byte> message, bool& out_agreed,
                               power_wish& out_wish) noexcept {
  message = detail::service_message(message);
  if (message.empty())
    return shutdown_heard::malformed;
  switch (load_le16(message.data() + detail::type_at)) {
  case detail::negotiation: {
    const auto version = detail::agree(message, known);
    if (!version)
      return shutdown_heard::malformed;
    out_agreed = *version != 0;
    detail::answer(message, 0);
    return out_agreed ? shutdown_heard::versions : shutdown_heard::refused;
  }
  case shutdown_message: {
    if (!out_agreed || message.size() < wish_flags_at + sizeof(std::uint32_t))
      return shutdown_heard::malformed;
    const std::uint32_t flags = load_le32(message.data() + wish_flags_at);
    if ((flags & ~(forced | restart)) != 0)
      break;
    out_wish = (flags & restart) != 0 ? power_wish::restart : power_wish::off;
    detail::answer(message, 0);
    return shutdown_heard::wish;
  }
  default:
    break;
  }
  detail::answer(message, failed_status);
  return shutdown_heard::declined;
}

// A conversion boundary (decision 0096 item 17): what goes wrong with the channel is waited out.
task<std::optional<power_wish>> shutdown_requested(guest& vm, io::cancel_token stop) {
  if (vm.granted_wish())
    co_return vm.granted_wish();
  const lease buffer = vm.pages(1); // a message has some 2100 bytes: too many for a frame
  const std::span<std::byte> bytes(buffer.storage(), buffer.capacity());
  time::duration pause = first_pause;
  while (!stop.requested()) {
    const time::instant began = vm.loop().now();
    try {
      const auto offer =
          co_await vm.bus().wait_offer(shutdown_class, 0, time::instant::max(), stop);
      if (!offer)
        break;
      co_await listen(vm, *offer, bytes, stop);
    } catch (const io_failure&) {
    } catch (const state_conflict&) {
    } catch (const protocol_failure&) {
    }
    if (vm.granted_wish())
      break;
    // It was taken away, or does not work: the next one may.
    if (vm.loop().now() - began >= longest_pause)
      pause = first_pause;
    (void)co_await vm.loop().sleep_for(pause, stop);
    pause = {std::min(2 * pause.ns, longest_pause.ns)};
  }
  co_return vm.granted_wish();
}

task<power_wish> shutdown_requested(guest& vm) {
  const auto wish = co_await shutdown_requested(vm, io::cancel_token{});
  VTR_ASSERT(wish.has_value()); // only a token ends the wait otherwise
  co_return *wish;
}

} // namespace vtr::hyperv
