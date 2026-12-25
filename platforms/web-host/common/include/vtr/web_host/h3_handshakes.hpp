// The HTTP/3 handshakes as operations of the event log (decision 0244), in TLS's shape
// (https_server's handshake_started, handshake and handshake_failed): each one from the
// first turn of a new QUIC connection, just after the endpoint took its first Initial, to
// its confirmation ("handshake, ALPN h3"), or to its close before that: the TLS alert of a
// CRYPTO_ERROR (RFC 9001 4.8), the client's or ours, else none (a timeout, another error).
// The watch reads each connection after the HTTP/3 server's turn of it
// (http3::server::serve's watch), so quic and http3 hold no log and a host without the
// event log does not build it (h3_service::serve).
//
// One record per endpoint slot, the block from `memory`'s heap for the serve: when the
// heap refuses it nothing is reported and refused() says so. A record knows its connection
// by the original DCID, so a slot that another client took before the first's handshake
// ended ends that one as failed without an alert. The operations still open when the serve
// ends are cancelled with the records (the server's stop cut them off).
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <new>
#include <span>
#include <string_view>
#include <utility>
#include <vtr/arena/arena.hpp>
#include <vtr/io/address.hpp>
#include <vtr/quic/connection.hpp>

namespace vtr::web_host {

// The client's address of `c`, an IPv4 one mapped.
inline io::ipv6_address quic_peer(const quic::connection& conn) noexcept {
  const quic::path_address p = conn.peer_address();
  io::ipv6_address a;
  if (p.host_len == 4) {
    std::uint32_t v = 0;
    for (std::size_t i = 0; i < 4; ++i)
      v = (v << 8) | static_cast<std::uint8_t>(p.host[i]);
    return io::ipv6_address::mapped(io::ipv4_address{v});
  }
  for (std::size_t i = 0; i < 16; ++i)
    a.bytes[i] = static_cast<std::uint8_t>(p.host[i]);
  return a;
}

// The watch (the header comment) over `Events`, the event log's host_events, which must
// outlive it, as must `slots` and `memory`.
template <class Events>
class h3_handshakes {
public:
  h3_handshakes(Events& events, std::span<quic::connection* const> slots,
                alloc::arena_memory& memory) noexcept
      : events_(&events), slots_(slots), memory_(&memory) {
    void* place = memory.take(memory.ctx, bytes(), alignof(record));
    if (place == nullptr)
      return;
    records_ = static_cast<record*>(place);
    for (std::size_t i = 0; i < slots_.size(); ++i)
      ::new (records_ + i) record{};
  }
  h3_handshakes(const h3_handshakes&) = delete;
  h3_handshakes& operator=(const h3_handshakes&) = delete;
  ~h3_handshakes() {
    if (records_ == nullptr)
      return;
    for (std::size_t i = 0; i < slots_.size(); ++i)
      records_[i].~record();
    memory_->give(memory_->ctx, records_, bytes(), alignof(record));
  }

  // Whether the heap refused the records (nothing is reported).
  [[nodiscard]] bool refused() const noexcept { return records_ == nullptr; }

  // After a turn of `conn`, one of the slots: starts, ends or leaves its handshake's
  // operation.
  void turned(const quic::connection& conn) noexcept {
    if (records_ == nullptr)
      return;
    std::size_t index = 0;
    while (index < slots_.size() && slots_[index] != &conn)
      ++index;
    if (index == slots_.size())
      return;
    record& slot = records_[index];
    const std::span<const std::byte> id = conn.original_dcid();
    if (!slot.names(id)) { // a new connection in the slot
      if (slot.op.open())
        events_->handshake_failed(slot.op, false, std::uint8_t{0}, false);
      slot.remember(id);
      if (conn.state() == quic::conn_state::handshaking)
        slot.op = events_->quic_handshake_started(quic_peer(conn));
    }
    if (!slot.op.open())
      return;
    if (conn.handshake_confirmed()) {
      events_->handshake(slot.op, std::string_view{}, std::string_view("h3"));
      return;
    }
    const quic::conn_state state = conn.state();
    if (state != quic::conn_state::closing && state != quic::conn_state::draining &&
        state != quic::conn_state::closed)
      return;
    const quic::close_info& why = conn.close_reason();
    const bool alert = !why.app && why.code >= 0x100 && why.code <= 0x1ff;
    const auto code = static_cast<std::uint8_t>(alert ? why.code - 0x100 : 0);
    events_->handshake_failed(slot.op, alert, code, alert && !why.local);
  }

private:
  using op_type = decltype(std::declval<Events&>().quic_handshake_started(io::ipv6_address{}));
  // A slot's: the connection it last saw (its original DCID) and that one's open handshake.
  struct record {
    op_type op{};
    std::array<std::byte, 20> odcid{};
    std::uint8_t id_size = 0; // 0: no connection seen

    [[nodiscard]] bool names(std::span<const std::byte> id) const noexcept {
      return id_size != 0 && id.size() == id_size &&
             std::memcmp(id.data(), odcid.data(), id_size) == 0;
    }
    void remember(std::span<const std::byte> id) noexcept {
      id_size = static_cast<std::uint8_t>(id.size() < odcid.size() ? id.size() : odcid.size());
      std::memcpy(odcid.data(), id.data(), id_size);
    }
  };
  [[nodiscard]] std::size_t bytes() const noexcept { return slots_.size() * sizeof(record); }

  Events* events_;
  std::span<quic::connection* const> slots_;
  alloc::arena_memory* memory_;
  record* records_ = nullptr; // one per slot; null when the heap refused them
};

} // namespace vtr::web_host
