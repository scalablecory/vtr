// A hostile firmware: the input is a property-channel response buffer (little-endian
// words, as the firmware writes them in place). Looking up every tag the drivers ask for
// must stay inside the buffer, and a value it gives out lies inside it and is no longer
// than the tag's value buffer.
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <vector>
#include <vtr/bcm2835/mailbox.hpp>

using vtr::bcm2835::property_buffer;
namespace tag = vtr::bcm2835::tag;

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  std::vector<std::uint32_t> words(size / 4);
  if (!words.empty())
    std::memcpy(words.data(), data, words.size() * 4);
  const std::span<const std::uint32_t> all(words);
  for (const std::uint32_t id : {tag::board_revision, tag::firmware_revision, tag::arm_memory,
                                 tag::vc_memory, tag::mac_address, tag::clock_rate,
                                 tag::set_power_state, tag::temperature, tag::throttled}) {
    for (std::size_t min = 0; min < 3; ++min) {
      const auto v = property_buffer::find_in(all, id, min);
      if (!v)
        continue;
      if (v->size() < min || v->data() < all.data() ||
          v->data() + v->size() > all.data() + all.size())
        std::abort();
      std::uint32_t sum = 0;
      for (const std::uint32_t w : *v)
        sum += w;
      (void)sum;
    }
  }
  return 0;
}
