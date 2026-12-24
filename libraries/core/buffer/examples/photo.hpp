// A photo that arrives in packets, for two of the examples.
#pragma once

#include <array>
#include <cstring>
#include <optional>
#include <string_view>
#include <vtr/buffer/chain.hpp>

// Stands in for the network: a packet with these bytes, in memory of its own.
inline int packets_out = 0;

inline vtr::lease packet(std::string_view bytes) {
  ++packets_out;
  vtr::lease p(
      new std::byte[1500], 1500,
      [](void*, std::byte* memory) noexcept {
        --packets_out;
        delete[] memory;
      },
      nullptr);
  std::memcpy(p.append(static_cast<std::uint32_t>(bytes.size())).data(), bytes.data(),
              bytes.size());
  return p;
}

// guide: photo
// Four bytes that say how large the photo is, and then the photo.
class incoming_photo {
public:
  // Takes the packet out of your lease. When eight wait already, it leaves it with you.
  bool add(vtr::lease& packet) {
    if (packet.size() == 0) { // the chain would keep it for ever
      packet.reset();
      return true;
    }
    return !packets_.full() && packets_.push_back(std::move(packet));
  }
  // The photo's size, once its four bytes are here.
  [[nodiscard]] std::optional<std::size_t> size() const {
    std::array<std::byte, 4> four{};
    if (packets_.copy_out(0, four) < four.size())
      return std::nullopt;
    std::size_t bytes = 0;
    for (const std::byte b : four)
      bytes = bytes * 256 + std::to_integer<std::size_t>(b);
    return bytes;
  }
  [[nodiscard]] bool complete() const {
    const auto bytes = size();
    return bytes && packets_.size() - 4 >= *bytes;
  }
  // Hands a complete photo to `write`, a piece from each packet, and gives the packets back.
  void save(auto&& write) {
    std::size_t left = *size();
    packets_.consume(4);
    while (left > 0) {
      const auto piece = packets_.segment(0).bytes();
      const std::size_t length = std::min(left, piece.size());
      write(piece.first(length));
      packets_.consume(length);
      left -= length;
    }
  }

private:
  vtr::chain<vtr::lease, 8> packets_;
};
// guide: end
