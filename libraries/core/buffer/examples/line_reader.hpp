// The lines of a conversation that arrives in packets, for two of the examples.
#pragma once

#include <cstring>
#include <optional>
#include <string>
#include <string_view>
#include <vtr/buffer/chain.hpp>

// Stands in for the network: an empty packet, in memory of its own.
inline int packets_out = 0;

inline vtr::lease empty_packet() {
  ++packets_out;
  return {new std::byte[1500], 1500,
          [](void*, std::byte* memory) noexcept {
            --packets_out;
            delete[] memory;
          },
          nullptr};
}

// A packet with this text.
inline vtr::lease packet(std::string_view text) {
  vtr::lease p = empty_packet();
  std::memcpy(p.append(static_cast<std::uint32_t>(text.size())).data(), text.data(), text.size());
  return p;
}

// guide: reader
class line_reader {
public:
  static constexpr std::size_t longest = 1000; // no mail command is as long as this

  // Takes the packet out of your lease. When the line has grown too long, it leaves it
  // with you.
  bool add(vtr::lease& packet) {
    if (packets_.size() > longest)
      return false;
    if (packet.size() == 0) { // it would take a place in the chain and never leave it
      packet.reset();
      return true;
    }
    if (packets_.full())
      gather();
    return packets_.push_back(std::move(packet));
  }
  // The next whole line, once its end has arrived.
  std::optional<std::string> next() {
    const auto end = packets_.find(std::byte{'\n'});
    if (!end)
      return std::nullopt;
    std::string line(*end, '\0');
    packets_.copy_out(0, std::as_writable_bytes(std::span(line)));
    packets_.consume(*end + 1);
    return line;
  }

private:
  // Eight packets with little in them become one.
  void gather() {
    vtr::lease all = empty_packet();
    packets_.copy_out(0, all.append(static_cast<std::uint32_t>(packets_.size())));
    packets_.consume(packets_.size());
    (void)packets_.push_back(std::move(all));
  }

  vtr::chain<vtr::lease, 8> packets_;
};
// guide: end
