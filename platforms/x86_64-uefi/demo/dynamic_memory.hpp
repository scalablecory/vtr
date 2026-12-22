// The start of Hyper-V's Dynamic Memory protocol, as a VMBus device for the VMBus demos to
// talk to: QEMU's hv-balloon (hw/hyperv/hv-balloon.c, include/hw/hyperv/dynmem-proto.h). A
// guest proposes versions until the host accepts one, then says what it can do; it offers no
// ballooning here, so the host asks for none.
#pragma once

#include <array>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <vtr/allocators/pages.hpp>
#include <vtr/buffer/lease.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/hyperv/vmbus_channel.hpp>
#include <vtr/hyperv/vmbus_message.hpp>
#include <vtr/platform/platform.hpp>

namespace demo {
using namespace vtr;

inline constexpr hyperv::guid dynamic_memory_class =
    hyperv::parse_guid("525074dc-8985-46e2-8057-a307dc18a502");

// Whole pages from the image's page heap.
inline lease page_lease(std::size_t bytes) {
  void* const start = alloc::pages::allocate(bytes);
  if (start == nullptr)
    return {};
  return lease(
      static_cast<std::byte*>(start), static_cast<std::uint32_t>(bytes),
      [](void* size, std::byte* storage) noexcept {
        alloc::pages::deallocate(storage, reinterpret_cast<std::size_t>(size));
      },
      reinterpret_cast<void*>(bytes));
}

enum class dm_type : std::uint16_t {
  version_request = 1,
  version_response = 2,
  capabilities_report = 3,
  capabilities_response = 4,
};
struct [[gnu::packed]] dm_header {
  dm_type type{};
  std::uint16_t size = 0;
  std::uint32_t transaction = 0;
};
struct [[gnu::packed]] dm_version_request {
  dm_header header;
  std::uint16_t minor = 0, major = 0;
  std::uint32_t last_attempt = 0;
};
struct [[gnu::packed]] dm_capabilities_report {
  dm_header header;
  std::uint64_t capabilities = 0; // none: neither ballooning nor hot add
  std::uint64_t pages_min = 0, page_number_max = 0;
};

// Sends `request` and returns the first 64-bit word of the answer, which must be of type
// `answer` and carry the request's transaction id. Nothing within a second is no answer.
template <class Request>
task<std::optional<std::uint64_t>> dm_exchange(exec::executor& ex, hyperv::vmbus_channel& channel,
                                               Request request, dm_type answer) {
  request.header.size = sizeof request;
  const auto bytes = std::as_bytes(std::span(&request, 1));
  const time::instant deadline = ex.now() + time::seconds(1);
  while (!channel.try_send({.payload = bytes})) {
    const auto how = co_await channel.writable(hyperv::packet_bytes(0, bytes.size()), deadline);
    if (how != hyperv::wait_outcome::ready)
      co_return std::nullopt;
  }
  for (;;) {
    std::array<std::byte, 256> into;
    const auto packet = channel.try_receive(into);
    if (!packet) {
      if (co_await channel.readable(deadline) != hyperv::wait_outcome::ready)
        co_return std::nullopt;
      continue;
    }
    dm_header header;
    std::uint64_t word = 0;
    if (packet->payload.size() < sizeof header + sizeof word)
      continue;
    std::memcpy(&header, packet->payload.data(), sizeof header);
    std::memcpy(&word, packet->payload.data() + sizeof header, sizeof word);
    if (header.type == answer && header.transaction == request.header.transaction)
      co_return word;
  }
}

// The handshake on an open channel: a version that does not exist, which the host refuses,
// then 2.0, then the capabilities. True if the host answered each as it should.
inline task<bool> dm_handshake(exec::executor& ex, hyperv::vmbus_channel& channel) {
  const auto refused = co_await dm_exchange(
      ex, channel,
      dm_version_request{.header = {dm_type::version_request, 0, 1}, .minor = 9, .major = 9},
      dm_type::version_response);
  const auto accepted = co_await dm_exchange(
      ex, channel,
      dm_version_request{.header = {dm_type::version_request, 0, 2}, .major = 2, .last_attempt = 1},
      dm_type::version_response);
  const auto capable = co_await dm_exchange(
      ex, channel, dm_capabilities_report{.header = {dm_type::capabilities_report, 0, 3}},
      dm_type::capabilities_response);
  const auto word = [](const auto& got) { return got ? static_cast<long long>(*got) : -1ll; };
  platform::print("vmbus: dynamic memory 9.9 -> %lld, 2.0 -> %lld, capabilities -> %lld\n",
                  word(refused), word(accepted), word(capable));
  co_return refused == 0u && accepted && (*accepted & 1) != 0 && capable && (*capable & 1) != 0;
}

} // namespace demo
