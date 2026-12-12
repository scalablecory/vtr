// The server side of a UDP port (RFC 9000 5.2, 6, 8.1, 10.3): routes datagrams to
// connections by Destination Connection ID, starts a connection for a client's first
// Initial, and answers what no connection owns: Version Negotiation for versions we do not
// speak, Retry (when address validation by token is required), and stateless resets for
// short-header packets of connections we do not hold, rate limited and always smaller than
// the packet that caused them. Sans-I/O; the connections live in the caller's slots.
//
// Routing is a linear search of the slots' connection IDs (decision 0063): fine for tens
// of connections.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vtr/quic/connection.hpp>

namespace vtr::quic {

// Makes the TLS session for the connection in `slot` (a fresh one each time the slot is
// reused). Null refuses the connection.
struct tls_factory {
  void* ctx;
  tls_session* (*make)(void* ctx, std::size_t slot) noexcept;
};

struct endpoint_config {
  // The connections' config; its entropy and static_key also serve the endpoint (Retry
  // tokens and connection IDs, stateless reset tokens).
  config connection;
  tls_factory tls;
  bool require_retry = false; // validate every client address with a Retry first (8.1.2)
  // Without require_retry, a client Initial without a token gets a Retry when at most
  // this many slots are free (0: when none is), so a spoofed source address cannot take
  // the last slots; a client with a valid token may then take the slot of a handshake
  // whose address was never validated (review P11Q-2).
  std::size_t retry_reserve = 0;
  duration token_lifetime = time::seconds(10);
  // Stateless resets: at most this many per reset_window.
  std::uint32_t resets_per_window = 16;
  duration reset_window = time::milliseconds(100);
};

struct endpoint_stats {
  std::uint64_t datagrams = 0, routed = 0, accepted = 0, version_negotiations = 0, retries = 0,
                stateless_resets = 0;
  std::uint64_t dropped = 0, // unparsable, or a long header for no connection
      refused = 0,           // no slot for a validated client, or the TLS factory refused
      short_initials = 0,    // Initials under 1200 bytes, or first DCIDs under 8 bytes
      invalid_tokens = 0,    // a Retry token that failed its check or expired
      resets_limited = 0,    // stateless resets not sent (rate, or packet too small)
      evicted = 0;           // unvalidated handshakes that gave their slot to a validated client
};

class endpoint {
public:
  endpoint(const endpoint_config& cfg, std::span<connection* const> slots) noexcept;

  struct outcome {
    connection* conn = nullptr; // the connection the datagram went to (or was started)
    std::size_t reply = 0;      // bytes in `reply` to send back to the sender
    bool accepted = false;      // conn is new
  };
  // Handles one datagram from `from`. A reply (Version Negotiation, Retry, stateless
  // reset) is written into `reply` (at least 1200 bytes; a smaller span gets none).
  outcome receive(std::span<std::byte> datagram, const path_address& from, instant now,
                  std::span<std::byte> reply) noexcept;

  [[nodiscard]] const endpoint_stats& statistics() const noexcept { return stats_; }
  [[nodiscard]] std::span<connection* const> slots() const noexcept { return slots_; }

  // Retry tokens (exposed for tests): bound to the client's address, its original DCID and
  // our Retry SCID, valid for token_lifetime.
  [[nodiscard]] std::size_t make_token(const path_address& client, std::span<const std::byte> odcid,
                                       std::span<const std::byte> scid, instant now,
                                       std::span<std::byte> out) const noexcept;
  // On success, `odcid` receives the original DCID the token carries.
  [[nodiscard]] bool check_token(std::span<const std::byte> token, const path_address& client,
                                 std::span<const std::byte> scid, instant now,
                                 connection_id& odcid) const noexcept;

private:
  std::size_t stateless_reset(std::span<const std::byte> d, std::span<const std::byte> dcid,
                              instant now, std::span<std::byte> reply) noexcept;

  endpoint_config cfg_;
  std::span<connection* const> slots_;
  endpoint_stats stats_{};
  instant window_start_{};
  std::uint32_t window_resets_ = 0;
};

} // namespace vtr::quic
