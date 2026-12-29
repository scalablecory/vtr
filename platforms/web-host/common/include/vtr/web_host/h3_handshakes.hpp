// The HTTP/3 connections and their handshakes as operations of the event log (decision
// 0244), in the TCP server's shape (https_server's connection_started, handshake_started,
// handshake and handshake_failed): each connection from the first turn of a new QUIC
// connection, just after the endpoint took its first Initial, to its close ("QUIC client
// 10.0.0.4", "closed after N requests"), the parent of its handshake and of its requests;
// the handshake to its confirmation ("handshake, ALPN h3"), or to the connection's close
// before that: the TLS alert of a CRYPTO_ERROR (RFC 9001 4.8), the client's or ours, else
// none (a timeout, another error). A request ends when the packet carrying its response's
// FIN went to the socket (quic::connection::send_ended, read after each turn's send: the
// watch's `sent`), not when its handler answered. The watch reads each connection after
// the HTTP/3 server's turn of it (http3::server::serve's watch), and h3_told tells the
// logged handler each call's connection (http3's stream_started), so quic and http3 hold
// no log and a host without the event log does not build it (h3_service::serve).
//
// One record per endpoint slot, the block from `memory`'s heap for the serve: when the
// heap refuses it nothing is reported and refused() says so. A record knows its connection
// by the original DCID, so a slot that another client took before the first's handshake
// ended ends that one as failed without an alert, and its connection. The operations still
// open when the serve ends end with the records (the server's stop cut them off).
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
#include <vtr/quic/endpoint.hpp>
#include <vtr/web_host/delivery.hpp>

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
// outlive it, as must `slots`, an endpoint's, and `memory`.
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
    for (std::size_t i = 0; i < slots_.size(); ++i) {
      end_connection(records_[i]);
      records_[i].~record();
    }
    memory_->give(memory_->ctx, records_, bytes(), alignof(record));
  }

  // Whether the heap refused the records (nothing is reported).
  [[nodiscard]] bool refused() const noexcept { return records_ == nullptr; }

  // After a turn of `conn`, one of the slots: starts or ends its connection's operation, and
  // starts, ends or leaves its handshake's.
  void turned(const quic::connection& conn) noexcept {
    record* slot = find(conn);
    if (slot == nullptr)
      return;
    const std::span<const std::byte> id = conn.original_dcid();
    if (!slot->names(id)) { // a new connection in the slot
      if (slot->op.open())
        events_->handshake_failed(slot->op, false, std::uint8_t{0}, false);
      end_connection(*slot);
      slot->remember(id);
      if (conn.state() == quic::conn_state::handshaking) {
        const io::ipv6_address peer = quic_peer(conn);
        events_->quic_connection_started(slot->conn, peer);
        slot->conn.follow_told();
        slot->conn.responses_told();
        slot->op = events_->quic_handshake_started(peer, &slot->conn);
      }
    }
    const quic::conn_state state = conn.state();
    const bool ending = state == quic::conn_state::closing || state == quic::conn_state::draining ||
                        state == quic::conn_state::closed;
    if (slot->op.open()) {
      if (conn.handshake_confirmed()) {
        events_->handshake(slot->op, std::string_view{}, std::string_view("h3"));
      } else if (ending) {
        const quic::close_info& why = conn.close_reason();
        const bool alert = !why.app && why.code >= 0x100 && why.code <= 0x1ff;
        const auto code = static_cast<std::uint8_t>(alert ? why.code - 0x100 : 0);
        events_->handshake_failed(slot->op, alert, code, alert && !why.local);
      }
    }
    if (ending)
      end_connection(*slot);
  }

  // After a turn's packets went to the socket: the requests on `conn` whose response's FIN
  // went with them end.
  void sent(const quic::connection& conn) noexcept {
    record* slot = find(conn);
    if (slot == nullptr || slot->conn.op.id == 0 || !slot->names(conn.original_dcid()))
      return;
    events_->deliveries().written_if(
        slot->conn, [&conn](std::uint32_t stream) { return conn.send_ended(stream_of(stream)); });
  }

  // The followed connection of `conn` (null: none), for h3_told.
  [[nodiscard]] connection_watch* connection_of(const quic::connection& conn) noexcept {
    record* slot = find(conn);
    if (slot == nullptr || slot->conn.op.id == 0 || !slot->names(conn.original_dcid()))
      return nullptr;
    return &slot->conn;
  }

  // The key a request stream's held end takes (held_request::stream): its index among the
  // client's bidirectional streams (RFC 9000 2.1: ids 0, 4, 8, ...), plus one, as 0 is an
  // HTTP/1.1 end's; and back. An id past 2^34 wraps (a connection's 17 billionth request).
  [[nodiscard]] static constexpr std::uint32_t held_key(quic::stream_id id) noexcept {
    return static_cast<std::uint32_t>(id / 4 + 1);
  }
  [[nodiscard]] static constexpr quic::stream_id stream_of(std::uint32_t key) noexcept {
    return quic::stream_id{key - 1u} * 4;
  }

private:
  using op_type = decltype(std::declval<Events&>().quic_handshake_started(io::ipv6_address{}));
  // A slot's: the connection it last saw (its original DCID), that one's operation and its
  // open handshake.
  struct record {
    op_type op{};
    connection_watch conn; // the connection's operation (id 0: none open) and held ends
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
  [[nodiscard]] record* find(const quic::connection& conn) noexcept {
    const std::size_t at = quic::endpoint::slot_of(conn);
    const bool ours = records_ != nullptr && at < slots_.size() && slots_[at] == &conn;
    return ours ? records_ + at : nullptr;
  }
  // Ends the slot's connection's operation, when one is open (its held requests with it).
  void end_connection(record& slot) noexcept {
    if (slot.conn.op.id == 0)
      return;
    events_->connection_ended(slot.conn);
  }

  Events* events_;
  std::span<quic::connection* const> slots_;
  alloc::arena_memory* memory_;
  record* records_ = nullptr; // one per slot; null when the heap refused them
};

// An HTTP/3 server's handler with an event log: the host's logged handler (`Handler`, a
// web_host::logged_handler, copied) told each call's connection and stream by http3's
// stream_started, through `watch` (which must outlive it), so the request is that
// connection's child and its end is held until its response is sent.
template <class Handler, class Watch>
class h3_told : public Handler {
public:
  h3_told(const Handler& handler, Watch& watch) noexcept : Handler(handler), watch_(&watch) {}
  void stream_started(const quic::connection& conn, quic::stream_id id) noexcept {
    this->told_stream(watch_->connection_of(conn), Watch::held_key(id));
  }

private:
  Watch* watch_;
};

} // namespace vtr::web_host
