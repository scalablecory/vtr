// The time synchronization service: its messages, and one reading taken from it.
#include <array>
#include <limits>
#include <utility>
#include <vtr/core/endian.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/hyperv/detail/service_message.hpp>
#include <vtr/hyperv/time_sync.hpp>

namespace vtr::hyperv {

namespace {

using detail::body_at;
constexpr std::uint16_t time_message = 4;
constexpr std::array known{detail::service_version(4, 0), // the newest first
                           detail::service_version(3, 0)};

// A reading's body: the time in 100 ns units since 1601. Version 4 follows it with the
// reference time in the same units and the flags; version 3 with two times that nobody uses,
// and the flags.
constexpr std::size_t time_at = body_at, reference_at = body_at + 8, v4_flags_at = body_at + 16,
                      v3_flags_at = body_at + 24;
constexpr std::byte sets_or_samples{3}; // the reading is one: not a mere probe

constexpr std::uint64_t ticks_to_1970 = 116'444'736'000'000'000; // 1601 to 1970, UTC
constexpr std::int64_t ns_per_tick = 100;
constexpr std::int64_t ns_max = std::numeric_limits<std::int64_t>::max();

// `count` 100 ns units in ns; empty if that is too many.
std::optional<std::int64_t> ticks_ns(std::uint64_t count) noexcept {
  if (count > static_cast<std::uint64_t>(ns_max / ns_per_tick))
    return std::nullopt;
  return static_cast<std::int64_t>(count) * ns_per_tick;
}

time_sync_heard agree(std::span<std::byte> message, time_sync_version& version) noexcept {
  const auto agreed = detail::agree(message, known);
  if (!agreed)
    return time_sync_heard::malformed;
  version = static_cast<time_sync_version>(*agreed); // whose minor number is 0
  return *agreed != 0 ? time_sync_heard::versions : time_sync_heard::refused;
}

time_sync_heard read_time(std::span<const std::byte> message, time::instant now,
                          time_sync_version version, host_time& out_time) noexcept {
  const bool dated = version == time_sync_version::v4;
  const std::size_t flags = dated ? v4_flags_at : v3_flags_at;
  if (version == time_sync_version::none || message.size() <= flags)
    return time_sync_heard::malformed;
  if ((message[flags] & sets_or_samples) == std::byte{0})
    return time_sync_heard::other;
  // A time before 1970 wraps to one that is too long after it.
  const auto unix_ns = ticks_ns(load_le64(message.data() + time_at) - ticks_to_1970);
  const auto at = dated ? ticks_ns(load_le64(message.data() + reference_at)) : now.ns;
  if (!unix_ns || !at || *at > now.ns) // of a moment that has not been
    return time_sync_heard::malformed;
  out_time = {.unix_ns = *unix_ns, .at = time::instant{*at}};
  return time_sync_heard::time;
}

} // namespace

std::int64_t host_time::unix_ns_at(time::instant now) const noexcept {
  std::int64_t out = 0;
  return __builtin_add_overflow(unix_ns, (now - at).ns, &out) ? ns_max : out;
}

time_sync_heard answer_time_sync(std::span<std::byte> message, time::instant now,
                                 time_sync_version& version, host_time& out_time) noexcept {
  message = detail::service_message(message);
  if (message.empty())
    return time_sync_heard::malformed;

  time_sync_heard heard = time_sync_heard::other;
  switch (load_le16(message.data() + detail::type_at)) {
  case detail::negotiation:
    heard = agree(message, version);
    break;
  case time_message:
    heard = read_time(message, now, version, out_time);
    break;
  default:
    heard = time_sync_heard::malformed;
  }
  if (heard != time_sync_heard::malformed)
    detail::answer(message, 0);
  return heard;
}

task<std::optional<host_time>> read_host_time(exec::executor& executor, vmbus& bus,
                                              vmbus_interrupts& interrupts, channel_offer offer,
                                              lease rings, std::uint32_t vp, time::instant deadline,
                                              io::cancel_token token) {
  // Detached and closed by its destructor, which does not wait for the host: so on a failure.
  vmbus_channel channel(executor);
  const bool open =
      co_await bus.open(channel, offer, std::move(rings),
                        {.vp = vp, .out_ring_bytes = time_sync_ring_bytes / 2}, token);
  if (!open)
    co_return std::nullopt;
  interrupts.attach(channel);

  std::array<std::byte, 512> buffer; // a longer packet is dropped: nothing here is near it
  time_sync_version version = time_sync_version::none;
  for (;;) {
    const wait_outcome waited = co_await channel.readable(deadline, token);
    if (waited == wait_outcome::canceled)
      co_return std::nullopt;
    if (waited == wait_outcome::timed_out)
      raise<io_failure>(error::host_timeout);
    // Not all that comes is an answer: the deadline ends a host that goes on without a reading.
    if (executor.now() >= deadline)
      raise<io_failure>(error::host_timeout);
    const auto packet = channel.try_receive(buffer);
    if (!packet)
      continue;
    const auto at = static_cast<std::size_t>(packet->payload.data() - buffer.data());
    const std::span<std::byte> message = std::span(buffer).subspan(at, packet->payload.size());
    host_time reading;
    const time_sync_heard heard = answer_time_sync(message, executor.now(), version, reading);
    if (heard == time_sync_heard::malformed)
      continue;
    // One answer to each message, in a ring that holds many: no room is a host that reads none.
    const bool sent = channel.try_send({.transaction = packet->transaction, .payload = message});
    if (heard == time_sync_heard::time)
      co_return reading;
    if (heard == time_sync_heard::refused)
      raise<io_failure>(error::no_common_version);
    if (!sent)
      raise<io_failure>(error::host_timeout);
  }
}

} // namespace vtr::hyperv
