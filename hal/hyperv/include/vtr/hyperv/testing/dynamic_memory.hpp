// The start of Hyper-V's Dynamic Memory protocol, the guest's side: something for a test to
// say on a VMBus channel that both QEMU's hv-balloon (hw/hyperv/hv-balloon.c,
// include/hw/hyperv/dynmem-proto.h) and Hyper-V answer. A guest proposes versions until the
// host accepts one, then says what it can do; it offers no ballooning here, so the host asks
// for none.
//
// The two differ (Hyper-V as seen on Windows build 26300, a VM with static memory):
//   - QEMU repeats the request's transaction id in its answer; Hyper-V's holds 0. So an answer
//     is known by its type alone, and one request is out at a time.
//   - QEMU accepts capabilities of none; Hyper-V's answer to them has no bit set.
#pragma once

#include <array>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/hyperv/vmbus_channel.hpp>
#include <vtr/hyperv/vmbus_message.hpp>

namespace vtr::hyperv::testing {

inline constexpr guid dynamic_memory_class = parse_guid("525074dc-8985-46e2-8057-a307dc18a502");

// The messages used here, by their number.
enum class dm_type : std::uint16_t {
  version_request = 1,
  version_response = 2,
  capabilities_report = 3,
  capabilities_response = 4,
};
// What every message starts with; `size` is the whole message's.
struct [[gnu::packed]] dm_header {
  dm_type type{};
  std::uint16_t size = 0;
  std::uint32_t transaction = 0;
};
// Proposes a version. `last_attempt` is 1 if the guest has none other to propose.
struct [[gnu::packed]] dm_version_request {
  dm_header header;
  std::uint16_t minor = 0, major = 0;
  std::uint32_t last_attempt = 0;
};
// Says what the guest can do, after a version was accepted.
struct [[gnu::packed]] dm_capabilities_report {
  dm_header header;
  std::uint64_t capabilities = 0; // none: neither ballooning nor hot add
  std::uint64_t pages_min = 0, page_number_max = 0;
};

// Sends `request` and returns the first 64-bit word of the next answer of type `answer`.
// Nothing within a second is no answer. Throws: what try_send and try_receive throw.
template <class Request>
task<std::optional<std::uint64_t>> dm_exchange(exec::executor& ex, vmbus_channel& channel,
                                               Request request, dm_type answer) {
  request.header.size = sizeof request;
  const auto bytes = std::as_bytes(std::span(&request, 1));
  const time::instant deadline = ex.now() + time::seconds(1);
  while (!channel.try_send({.payload = bytes})) {
    const auto how = co_await channel.writable(packet_bytes(0, bytes.size()), deadline);
    if (how != wait_outcome::ready)
      co_return std::nullopt;
  }
  for (;;) {
    std::array<std::byte, 256> into;
    const auto packet = channel.try_receive(into);
    if (!packet) {
      const auto how = co_await channel.readable(deadline);
      if (how != wait_outcome::ready)
        co_return std::nullopt;
      continue;
    }
    dm_header header;
    std::uint64_t word = 0;
    if (packet->payload.size() < sizeof header + sizeof word)
      continue;
    std::memcpy(&header, packet->payload.data(), sizeof header);
    std::memcpy(&word, packet->payload.data() + sizeof header, sizeof word);
    if (header.type == answer)
      co_return word;
  }
}

// The answers of a handshake; an empty one did not come.
struct dm_answers {
  std::optional<std::uint64_t> refused, accepted, capable;
  // Whether the host refused 9.9, accepted 2.0 and answered the capabilities, yes or no.
  [[nodiscard]] bool good() const noexcept {
    return refused == 0u && accepted && (*accepted & 1) != 0 && capable;
  }
};

// The handshake on an open channel: version 9.9, which does not exist, so the host refuses
// it, then 2.0, then the capabilities. Throws: as dm_exchange.
inline task<dm_answers> dm_handshake(exec::executor& ex, vmbus_channel& channel) {
  dm_answers out;
  out.refused = co_await dm_exchange(
      ex, channel,
      dm_version_request{.header = {dm_type::version_request, 0, 1}, .minor = 9, .major = 9},
      dm_type::version_response);
  out.accepted = co_await dm_exchange(
      ex, channel,
      dm_version_request{.header = {dm_type::version_request, 0, 2}, .major = 2, .last_attempt = 1},
      dm_type::version_response);
  out.capable = co_await dm_exchange(
      ex, channel, dm_capabilities_report{.header = {dm_type::capabilities_report, 0, 3}},
      dm_type::capabilities_response);
  co_return out;
}

} // namespace vtr::hyperv::testing
