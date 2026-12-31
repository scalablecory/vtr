// How a simulated switch spreads an adapter's frames over its channels: what it says that it
// can do, the key and the table that the guest gives it, and the channel of each frame. The
// part of netvsp_model.hpp that needs no host, no channel and no time.
//
// The structures are NDIS' for receive side scaling, revision 2 (ntddndis.h), and the hash is
// Toeplitz's as Microsoft Learn's "RSS Hashing Functions" writes it down, bit by bit.
//
// As the one real Hyper-V that was asked (Windows build 26300, decision 0292): it names hashes
// of TCP alone and spreads UDP by the ports all the same; until it has a table, and for a frame
// without a hash, it takes the first channel.
// Assumes: a frame of any other protocol, or a fragment, is hashed by its addresses alone where
// the guest asked for that; and parameters that turn the hash off forget the table. The real
// host was not asked for either.
// Does not model: interrupt moderation, a base processor, processor masks (a guest of Hyper-V
// sets none, as the entries are channel numbers).
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <vector>
#include <vtr/core/endian.hpp>

namespace vtr::hyperv::testing {

// The spreading part of a switch port. A test sets how it behaves; netvsp gives it what the
// guest says.
class switch_spread {
public:
  static constexpr std::uint32_t capabilities_object = 0x0001'0203, parameters_object = 0x0001'0204;
  static constexpr std::size_t capabilities_bytes = 18, key_bytes = 40;
  // The kinds of hash that parameters name.
  static constexpr std::uint32_t ipv4 = 0x100, tcp_ipv4 = 0x200, ipv6 = 0x400, tcp_ipv6 = 0x1000,
                                 udp_ipv4 = 0x4000, udp_ipv6 = 0x8000;

  // --- how this host does things -------------------------------------------------------
  std::uint32_t queues = 64;   // that it says it has
  std::uint16_t entries = 128; // of the table, that it says it takes
  bool names_udp = false;      // among its kinds of hash
  bool takes_udp = true;       // or refuses parameters that name UDP
  // How it hashes UDP.
  enum class udp_hash : std::uint8_t {
    by_ports,     // whatever it was asked
    as_asked,     // by the ports if the guest named UDP, else by the addresses
    by_addresses, // whatever it was asked
  };
  udp_hash udp = udp_hash::by_ports;

  // --- faults --------------------------------------------------------------------------
  enum class obedience : std::uint8_t {
    table,         // as the guest said
    first_channel, // takes the table, and goes on as without
    next_entry,    // takes it, and looks one entry too far
  };
  obedience obeys = obedience::table;
  unsigned stray_every = 0; // of the frames with a hash, on another channel of the table; 0: none
  std::optional<std::uint32_t> only = {}; // every frame comes on this channel

  // --- what a test reads ---------------------------------------------------------------
  bool hashing = false;
  std::uint32_t kinds = 0;                   // that the guest asked for
  std::array<std::byte, key_bytes> key = {}; // the guest's
  std::vector<std::uint32_t> table;          // the guest's; empty while hashing is off

  // The value of the answer to the question what the host can do.
  [[nodiscard]] std::array<std::byte, capabilities_bytes> capabilities() const noexcept {
    std::array<std::byte, capabilities_bytes> out{};
    out[0] = std::byte{0x88}; // NDIS_OBJECT_TYPE_RSS_CAPABILITIES
    out[1] = std::byte{2};
    store_le16(out, 2, capabilities_bytes);
    store_le32(out, 4, 0x301u | (names_udp ? 0x1800u : 0u));
    store_le32(out, 8, 1); // interrupt messages
    store_le32(out, 12, queues);
    store_le16(out, 16, entries);
    return out;
  }

  // Whether this host does not know a kind of hash that parameters name.
  [[nodiscard]] bool refuses(std::span<const std::byte> value) const {
    return !takes_udp && value.size() >= head_bytes &&
           (load_le32(value, 8) & (udp_ipv4 | udp_ipv6)) != 0;
  }
  // Takes parameters. Null, or what is wrong with them; they then change nothing.
  // `open` says of each channel whether it is open: a table may name those alone.
  [[nodiscard]] const char* take(std::span<const std::byte> value, const std::vector<bool>& open);
  // The guest has gone: all that it said is forgotten.
  void forget() noexcept {
    hashing = false;
    kinds = 0;
    key = {};
    table.clear();
  }

  // Of a whole Ethernet frame; empty if nothing that the guest named covers it.
  [[nodiscard]] std::optional<std::uint32_t> hash(std::span<const std::byte> frame) const;
  // Where a frame goes.
  [[nodiscard]] std::uint32_t channel_of(std::span<const std::byte> frame);

private:
  static constexpr std::size_t head_bytes = 40;

  [[nodiscard]] std::uint32_t toeplitz(std::span<const std::byte> input) const noexcept {
    std::uint32_t out = 0;
    for (std::size_t bit = 0; bit < input.size() * 8; ++bit)
      if ((std::to_integer<unsigned>(input[bit / 8]) >> (7 - bit % 8) & 1) != 0)
        for (std::size_t i = 0; i < 32; ++i) { // the key's 32 bits from this one on
          const std::size_t at = bit + i;
          const unsigned one =
              at < key_bytes * 8 ? std::to_integer<unsigned>(key[at / 8]) >> (7 - at % 8) & 1 : 0;
          out ^= one << (31 - i);
        }
    return out;
  }

  unsigned hashed_ = 0; // frames, for stray_every
};

inline const char* switch_spread::take(std::span<const std::byte> value,
                                       const std::vector<bool>& open) {
  if (value.size() < head_bytes || value[0] != std::byte{0x89} || value[1] != std::byte{2} ||
      load_le16(value, 2) != head_bytes)
    return "a table for receiving that is none";
  if ((load_le16(value, 4) & 0x10) != 0) { // NDIS_RSS_PARAM_FLAG_DISABLE_RSS
    forget();
    return nullptr;
  }
  const std::uint32_t information = load_le32(value, 8);
  const std::size_t table_bytes = load_le16(value, 12), table_at = load_le32(value, 16),
                    key_size = load_le16(value, 20), key_at = load_le32(value, 24);
  const std::size_t count = table_bytes / 4;
  const auto inside = [&](std::size_t at, std::size_t bytes) {
    return at >= head_bytes && at <= value.size() && bytes <= value.size() - at;
  };
  if ((information & 0xff) != 1) // NdisHashFunctionToeplitz
    return "a table for receiving with an unknown hash";
  if (table_bytes % 4 != 0 || count == 0 || count > entries || (count & (count - 1)) != 0 ||
      !inside(table_at, table_bytes))
    return "a table for receiving of a wrong size";
  if (key_size != key_bytes || !inside(key_at, key_size))
    return "a table for receiving without its key";
  std::vector<std::uint32_t> wanted(count);
  for (std::size_t i = 0; i < count; ++i) {
    wanted[i] = load_le32(value, table_at + 4 * i);
    if (wanted[i] >= open.size() || !open[wanted[i]])
      return "a table for receiving that names a channel which is not open";
  }
  table = std::move(wanted);
  std::memcpy(key.data(), value.data() + key_at, key_bytes);
  kinds = information & ~0xffu;
  hashing = true;
  return nullptr;
}

inline std::optional<std::uint32_t> switch_spread::hash(std::span<const std::byte> frame) const {
  if (!hashing || frame.size() < 14)
    return std::nullopt;
  std::size_t at = 12;
  if (load_be16(frame, at) == 0x8100 && frame.size() >= 18)
    at = 16;
  const unsigned type = load_be16(frame, at);
  const std::span<const std::byte> packet = frame.subspan(at + 2);
  std::size_t addresses_at = 0, address_bytes = 0, ports_at = 0;
  unsigned protocol = 0;
  bool fragment = false;
  if (type == 0x0800 && packet.size() >= 20) {
    addresses_at = 12;
    address_bytes = 8;
    ports_at = (std::to_integer<std::size_t>(packet[0]) & 15) * 4;
    protocol = std::to_integer<unsigned>(packet[9]);
    fragment = (load_be16(packet, 6) & 0x3fff) != 0;
  } else if (type == 0x86dd && packet.size() >= 40) {
    addresses_at = 8;
    address_bytes = 32;
    ports_at = 40;
    protocol = std::to_integer<unsigned>(packet[6]); // a header between: by the addresses
  } else {
    return std::nullopt;
  }
  const bool four = address_bytes == 8;
  const std::uint32_t tcp = four ? tcp_ipv4 : tcp_ipv6, datagrams = four ? udp_ipv4 : udp_ipv6;
  bool by_ports = false;
  if (protocol == 6)
    by_ports = (kinds & tcp) != 0;
  else if (protocol == 17)
    by_ports = udp == udp_hash::by_ports || (udp == udp_hash::as_asked && (kinds & datagrams) != 0);
  by_ports = by_ports && !fragment && packet.size() >= ports_at + 4;
  if (!by_ports && (kinds & (four ? ipv4 : ipv6)) == 0)
    return std::nullopt;
  std::vector<std::byte> input(packet.begin() + static_cast<std::ptrdiff_t>(addresses_at),
                               packet.begin() +
                                   static_cast<std::ptrdiff_t>(addresses_at + address_bytes));
  if (by_ports)
    input.insert(input.end(), packet.begin() + static_cast<std::ptrdiff_t>(ports_at),
                 packet.begin() + static_cast<std::ptrdiff_t>(ports_at + 4));
  return toeplitz(input);
}

inline std::uint32_t switch_spread::channel_of(std::span<const std::byte> frame) {
  if (only)
    return *only;
  const std::optional<std::uint32_t> of = hash(frame);
  if (!of || obeys == obedience::first_channel)
    return 0;
  const std::size_t entry = *of + (obeys == obedience::next_entry ? 1 : 0);
  const std::uint32_t channel = table[entry & (table.size() - 1)];
  if (stray_every != 0 && ++hashed_ % stray_every == 0)
    for (const std::uint32_t other : table)
      if (other != channel)
        return other;
  return channel;
}

} // namespace vtr::hyperv::testing
