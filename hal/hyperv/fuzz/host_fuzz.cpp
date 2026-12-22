// A hostile Hyper-V host: a message slot and a reference TSC page of any bytes. A decoded
// message has a type and a payload within its slot, and equals the slot's bytes; the time
// is computed without undefined behaviour, and the read ends.
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <span>
#include <vtr/hyperv/reference_time.hpp>
#include <vtr/hyperv/synic.hpp>

namespace hv = vtr::hyperv;

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  std::byte slot[hv::message_slot_bytes] = {};
  std::memcpy(slot, data, std::min(size, sizeof slot));
  if (const auto got = hv::decode_message(slot)) {
    if (got->type == 0 || got->payload_size > hv::message_payload_max)
      std::abort();
    if (std::memcmp(got->payload().data(), slot + 16, got->payload().size()) != 0)
      std::abort();
  }

  hv::reference_tsc_page page{};
  std::memcpy(&page, slot, sizeof page);
  std::uint64_t tsc = 0;
  std::memcpy(&tsc, slot + sizeof page, sizeof tsc);
  // The host rewrites the sequence, from the input, on every read of the TSC.
  std::size_t at = 32;
  int reads = 0;
  const std::uint64_t ticks = hv::reference_ticks_now(
      page,
      [&] {
        if (++reads > 100)
          std::abort();
        if (slot[at % sizeof slot] != std::byte{0})
          page.sequence += std::to_integer<std::uint32_t>(slot[at % sizeof slot]);
        ++at;
        return tsc;
      },
      [] { return std::uint64_t{0}; });
  volatile std::uint64_t sink = ticks;
  (void)sink;
  return 0;
}
