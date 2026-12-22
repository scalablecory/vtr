// A hostile Hyper-V host: a message slot and a reference TSC page of any bytes. A decoded
// message has a type and a payload within its slot, and equals the slot's bytes; the time
// is computed without undefined behaviour, and the read ends. The same bytes as a source's
// slot and event flags, taken through a SynIC: what comes out is what they say, once.
#include <algorithm>
#include <bit>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <span>
#include <vtr/hyperv/reference_time.hpp>
#include <vtr/hyperv/synic.hpp>

namespace hv = vtr::hyperv;

namespace {

// Registers that remember nothing but how often a message was ended.
struct counting_access {
  int* ends;
  static std::uint64_t read(hv::reg) noexcept { return 0; }
  void write(hv::reg which, std::uint64_t) const noexcept {
    *ends += which == hv::reg::end_of_message ? 1 : 0;
  }
  static void make_executable(std::uint64_t) noexcept {}
};

void through_synic(const std::byte (&slot)[hv::message_slot_bytes]) {
  constexpr hv::features everything{~std::uint64_t{0}, true};
  constexpr unsigned source = 2;
  static hv::page messages, events;
  int ends = 0;
  hv::basic_synic synic(everything, messages, events, counting_access{&ends});
  std::memcpy(messages.bytes + source * sizeof slot, slot, sizeof slot);
  std::memcpy(events.bytes + source * sizeof slot, slot, sizeof slot);

  std::uint32_t type = 0;
  std::memcpy(&type, slot, sizeof type);
  const auto decoded = hv::decode_message(slot);
  const auto taken = synic.take(source);
  if (taken.has_value() != decoded.has_value() ||
      (taken && std::memcmp(&*taken, &*decoded, sizeof *taken) != 0))
    std::abort();
  const bool pending = (slot[5] & std::byte{1}) != std::byte{0};
  if (ends != (type != 0 && pending ? 1 : 0) || synic.malformed() != (type != 0 && !decoded))
    std::abort();
  if (synic.take(source)) // the slot was freed
    std::abort();

  int expected = 0, seen = 0, last = -1;
  for (const std::byte b : slot)
    expected += std::popcount(std::to_integer<unsigned>(b));
  synic.take_events(source, [&](unsigned flag) noexcept {
    if (static_cast<int>(flag) <= last || flag >= hv::event_flags_per_source ||
        (slot[flag / 8] & std::byte{static_cast<unsigned char>(1u << (flag % 8))}) == std::byte{0})
      std::abort();
    last = static_cast<int>(flag);
    ++seen;
  });
  if (seen != expected)
    std::abort();
  synic.take_events(source, [](unsigned) noexcept { std::abort(); });
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  std::byte slot[hv::message_slot_bytes] = {};
  std::memcpy(slot, data, std::min(size, sizeof slot));
  if (const auto got = hv::decode_message(slot)) {
    if (got->type == 0 || got->payload_size > hv::message_payload_max)
      std::abort();
    if (std::memcmp(got->payload().data(), slot + 16, got->payload().size()) != 0)
      std::abort();
  }
  through_synic(slot);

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
