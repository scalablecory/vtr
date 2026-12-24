// Fuzzes what a device hands in: the header, the tag, and ARP into a resolver that also looks for
// addresses, with time that moves on. The input is a list of frames, each behind a byte with its
// length and one with the time before it. What is written must be read back the same, what is
// asked must be for a neighbor, and next_output must come to an end.
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <vector>
#include <vtr/ethernet/resolver.hpp>

namespace {
void require(bool holds) {
  if (!holds)
    __builtin_trap();
}
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  using namespace vtr;
  constexpr io::mac_address mine{{2, 0, 0, 0, 0, 0x20}};
  constexpr ip::interface_config net{
      .address = {0xc0a8'0114}, .prefix_length = 24, .gateway = {0xc0a8'0101}};
  ethernet::resolver<4> who(mine, net);
  time::instant now{};
  std::byte room[ethernet::min_frame];
  while (size >= 2) {
    const std::size_t length = std::min<std::size_t>(data[0], size - 2);
    now = now + time::milliseconds(data[1] * 20);
    // Exactly the frame's size, so a read past its end is one past the allocation.
    std::vector<std::byte> frame(length);
    if (length != 0)
      std::memcpy(frame.data(), data + 2, length);
    data += 2 + length;
    size -= 2 + length;

    const auto outer = ethernet::parse(frame);
    if (const auto inside = ethernet::parse_tag(frame); inside && inside->tag.id < 4095) {
      require(outer.has_value());
      std::vector<std::byte> again(300);
      const auto written = ethernet::write_frame(
          again, {outer->destination, outer->source, inside->type}, inside->tag, inside->payload);
      require(written && std::memcmp(written->data(), frame.data(), frame.size()) == 0);
    }
    if (!outer)
      continue;
    const auto arp = ethernet::parse_arp(std::span(frame).subspan(ethernet::header_size));
    if (!arp)
      continue;
    if (who.learn(*arp, now) == ethernet::heard::question) {
      require(arp->target_ip == net.address);
      require(ethernet::write_arp_reply(room, *arp, mine).has_value());
    }
    (void)who.find(arp->target_ip, now);
    for (int i = 0;; ++i) {
      const auto out = who.next_output(room, now);
      if (!out)
        break;
      require(i < 8);
      require(net.on_link(out->who) && out->who != net.address);
    }
    require(who.next_deadline() > now);
  }
  return 0;
}
