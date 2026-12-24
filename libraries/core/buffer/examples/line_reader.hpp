// The lines of a conversation that arrives in packets, for two of the examples.
#pragma once

#include <cstring>
#include <optional>
#include <string>
#include <string_view>
#include <vtr/buffer/chain.hpp>

// guide: reader
class line_reader {
public:
  // Takes the packet out of your lease. When eight wait already, it leaves it with you.
  bool add(vtr::lease& packet) { return !packets_.full() && packets_.push_back(std::move(packet)); }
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
  vtr::chain<vtr::lease, 8> packets_;
};
// guide: end

// Stands in for the network: a packet with this text, in memory of its own.
inline int packets_out = 0;

inline vtr::lease packet(std::string_view text) {
  const auto size = static_cast<std::uint32_t>(text.size());
  ++packets_out;
  vtr::lease p(
      new std::byte[1500], 1500,
      [](void*, std::byte* memory) noexcept {
        --packets_out;
        delete[] memory;
      },
      nullptr);
  std::memcpy(p.append(size).data(), text.data(), size);
  return p;
}
