// Datagrams larger than config::max_datagram_size where the path takes them (RFC 9000 14.3,
// RFC 8899), for a connection whose memory has one of these: connection_memory::larger.
//
// A connection that has sent a number of full datagrams sends one probe of larger_datagrams::size
// octets, with no bytes of a stream in it, before the next packet that it has to send. When the
// peer acknowledges it, the datagrams made from then on are as large. A lost probe is no sign of
// congestion; after a few the connection stays as it is, and asks again after ten minutes. When
// larger ones are lost later and none sent after them arrives, the datagrams are as small as
// before, and the search begins again. Each other host that the connection moves to is searched
// anew. A connection that sends little never probes, and no timer is set for any of this.
//
// Only for a socket that never cuts a datagram into fragments (io::whole_datagram_socket, whose
// never_fragment() was true): over another one a probe arrives in pieces and proves nothing.
//
// The peer's max_udp_payload_size and the buffer given to connection::send bound the probe; when
// either is no larger than what is sent already, there is none.
//
// One for each connection, in the program's memory, which outlives the connection. A program that
// makes none links nothing of it.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vtr/quic/connection_memory.hpp>
#include <vtr/quic/types.hpp>

namespace vtr::quic {

// One connection's search for the datagrams that its path takes (this header's comment).
class larger_datagrams {
public:
  // A UDP payload that an IPv6 packet of 1492 octets holds (PPPoE), and so an IPv4 one.
  static constexpr std::size_t size = 1444;

  larger_datagrams() noexcept : calls_(ours) {}
  larger_datagrams(const larger_datagrams&) = delete;
  larger_datagrams& operator=(const larger_datagrams&) = delete;

  // Of the connection's life so far: probes sent, those of them that were lost, and how often its
  // datagrams became small again because the larger ones did not arrive.
  [[nodiscard]] std::uint32_t probes() const noexcept { return now_.probes; }
  [[nodiscard]] std::uint32_t probes_lost() const noexcept { return now_.probes_lost; }
  [[nodiscard]] std::uint32_t falls() const noexcept { return now_.falls; }

private:
  friend class connection;
  static constexpr std::uint64_t none = ~std::uint64_t{0};

  struct state {
    std::uint64_t probe = none;    // the packet number of the one on its way
    std::uint64_t arrived = 0;     // the last larger packet that was acknowledged
    instant next = instant::min(); // no probe before it
    std::uint32_t probes = 0, probes_lost = 0, falls = 0;
    std::uint16_t small = 0;      // what config::max_datagram_size was; 0 before the first look
    std::uint8_t full = 0;        // full datagrams sent on this path, up to what a probe wants
    std::uint8_t missing = 0;     // larger packets lost that were sent after `arrived`
    std::uint8_t tries = 0;       // probes lost in a row
    std::uint8_t falls_here = 0;  // since the last long wait
    bool sending = false;         // the packet being built is a probe
    bool of_another_path = false; // the connection moved since the probe went: it says nothing
  };

  // What a connection does for this, called through the object alone.
  struct calls {
    void (*begin)(larger_datagrams&) noexcept; // a new connection has it: nothing is known yet
    // The size of a probe to send now, or 0. Lowers `limit` for a packet that has to arrive.
    std::size_t (*next)(connection&, std::size_t room, std::size_t& limit) noexcept;
    void (*sent)(connection&, std::size_t octets) noexcept; // a datagram; 0: none came of it
    void (*acked)(connection&, const detail::sent_packet&) noexcept;
    // True: it was the probe, and its loss no sign of congestion.
    bool (*lost)(connection&, const detail::sent_packet&) noexcept;
    void (*new_host)(connection&) noexcept;
  };
  static const calls ours;

  static void begin(larger_datagrams& larger) noexcept;
  static std::size_t next(connection& c, std::size_t room, std::size_t& limit) noexcept;
  static void sent(connection& c, std::size_t octets) noexcept;
  static void acked(connection& c, const detail::sent_packet& packet) noexcept;
  static bool lost(connection& c, const detail::sent_packet& packet) noexcept;
  static void new_host(connection& c) noexcept;
  static void use(connection& c, std::size_t octets) noexcept;

  [[nodiscard]] bool is_probe(const detail::sent_packet& packet) const noexcept {
    return packet.pn == now_.probe;
  }

  const calls& calls_;
  state now_{};
};

} // namespace vtr::quic
