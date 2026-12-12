// Transport parameter encoding and validation (RFC 9000 18).
#include <algorithm>
#include <vtr/quic/transport_params.hpp>
#include <vtr/quic/varint.hpp>

namespace vtr::quic {

namespace {

void put_int(writer& w, tp_id id, std::uint64_t v) {
  w.varint(static_cast<std::uint8_t>(id));
  w.varint(varint_size(v));
  w.varint(v);
}
void put_bytes(writer& w, tp_id id, std::span<const std::byte> b) {
  w.varint(static_cast<std::uint8_t>(id));
  w.varint(b.size());
  w.bytes(b);
}

} // namespace

std::size_t encode_transport_parameters(const transport_parameters& p, role sender,
                                        std::span<std::byte> out) noexcept {
  writer w(out);
  const bool server = sender == role::server;
  if (server && p.has_original_dcid)
    put_bytes(w, tp_id::original_destination_connection_id, p.original_dcid.bytes());
  if (p.max_idle_timeout_ms)
    put_int(w, tp_id::max_idle_timeout, p.max_idle_timeout_ms);
  if (server && p.has_reset_token)
    put_bytes(w, tp_id::stateless_reset_token, p.reset_token);
  if (p.max_udp_payload_size != 65527)
    put_int(w, tp_id::max_udp_payload_size, p.max_udp_payload_size);
  if (p.initial_max_data)
    put_int(w, tp_id::initial_max_data, p.initial_max_data);
  if (p.initial_max_stream_data_bidi_local)
    put_int(w, tp_id::initial_max_stream_data_bidi_local, p.initial_max_stream_data_bidi_local);
  if (p.initial_max_stream_data_bidi_remote)
    put_int(w, tp_id::initial_max_stream_data_bidi_remote, p.initial_max_stream_data_bidi_remote);
  if (p.initial_max_stream_data_uni)
    put_int(w, tp_id::initial_max_stream_data_uni, p.initial_max_stream_data_uni);
  if (p.initial_max_streams_bidi)
    put_int(w, tp_id::initial_max_streams_bidi, p.initial_max_streams_bidi);
  if (p.initial_max_streams_uni)
    put_int(w, tp_id::initial_max_streams_uni, p.initial_max_streams_uni);
  if (p.ack_delay_exponent != 3)
    put_int(w, tp_id::ack_delay_exponent, p.ack_delay_exponent);
  if (p.max_ack_delay_ms != 25)
    put_int(w, tp_id::max_ack_delay, p.max_ack_delay_ms);
  if (p.disable_active_migration) {
    w.varint(static_cast<std::uint8_t>(tp_id::disable_active_migration));
    w.varint(0);
  }
  if (p.active_connection_id_limit != 2)
    put_int(w, tp_id::active_connection_id_limit, p.active_connection_id_limit);
  if (p.has_initial_scid)
    put_bytes(w, tp_id::initial_source_connection_id, p.initial_scid.bytes());
  if (server && p.has_retry_scid)
    put_bytes(w, tp_id::retry_source_connection_id, p.retry_scid.bytes());
  return w.ok() ? w.size() : 0;
}

transport_error decode_transport_parameters(std::span<const std::byte> in, role sender,
                                            transport_parameters& p) noexcept {
  constexpr auto bad = transport_error::transport_parameter_error;
  p = transport_parameters{};
  reader r(in);
  std::uint32_t seen = 0;
  while (!r.empty()) {
    std::uint64_t id = 0, len = 0;
    std::span<const std::byte> v;
    if (!r.varint(id) || !r.varint(len) || len > r.remaining() ||
        !r.bytes(static_cast<std::size_t>(len), v))
      return bad;
    if (id > static_cast<std::uint8_t>(tp_id::retry_source_connection_id))
      continue; // unknown or reserved (18.1): ignored
    const std::uint32_t bit = std::uint32_t{1} << id;
    if (seen & bit)
      return bad;
    seen |= bit;
    const auto t = static_cast<tp_id>(id);
    // Integer parameters: exactly one varint filling the value.
    std::uint64_t n = 0;
    const bool is_int = t != tp_id::original_destination_connection_id &&
                        t != tp_id::stateless_reset_token &&
                        t != tp_id::disable_active_migration && t != tp_id::preferred_address &&
                        t != tp_id::initial_source_connection_id &&
                        t != tp_id::retry_source_connection_id;
    if (is_int) {
      reader vr(v);
      if (!vr.varint(n) || !vr.empty())
        return bad;
    }
    const bool server_only = t == tp_id::original_destination_connection_id ||
                             t == tp_id::stateless_reset_token ||
                             t == tp_id::preferred_address ||
                             t == tp_id::retry_source_connection_id;
    if (server_only && sender != role::server)
      return bad;
    switch (t) {
    case tp_id::original_destination_connection_id:
      if (v.size() > max_cid_length)
        return bad;
      p.has_original_dcid = true;
      p.original_dcid = connection_id(v);
      break;
    case tp_id::max_idle_timeout:
      p.max_idle_timeout_ms = n;
      break;
    case tp_id::stateless_reset_token:
      if (v.size() != reset_token_size)
        return bad;
      p.has_reset_token = true;
      std::copy(v.begin(), v.end(), p.reset_token.begin());
      break;
    case tp_id::max_udp_payload_size:
      if (n < min_initial_datagram)
        return bad;
      p.max_udp_payload_size = n;
      break;
    case tp_id::initial_max_data:
      p.initial_max_data = n;
      break;
    case tp_id::initial_max_stream_data_bidi_local:
      p.initial_max_stream_data_bidi_local = n;
      break;
    case tp_id::initial_max_stream_data_bidi_remote:
      p.initial_max_stream_data_bidi_remote = n;
      break;
    case tp_id::initial_max_stream_data_uni:
      p.initial_max_stream_data_uni = n;
      break;
    case tp_id::initial_max_streams_bidi:
      if (n > max_streams_limit)
        return bad;
      p.initial_max_streams_bidi = n;
      break;
    case tp_id::initial_max_streams_uni:
      if (n > max_streams_limit)
        return bad;
      p.initial_max_streams_uni = n;
      break;
    case tp_id::ack_delay_exponent:
      if (n > 20)
        return bad;
      p.ack_delay_exponent = n;
      break;
    case tp_id::max_ack_delay:
      if (n >= (1u << 14))
        return bad;
      p.max_ack_delay_ms = n;
      break;
    case tp_id::disable_active_migration:
      if (!v.empty())
        return bad;
      p.disable_active_migration = true;
      break;
    case tp_id::preferred_address: {
      // 4 + 2 + 16 + 2 + 1 + CID (1 to 20) + 16.
      if (v.size() < 41 + 1)
        return bad;
      const std::size_t cid_len = static_cast<std::uint8_t>(v[24]);
      if (cid_len == 0 || cid_len > max_cid_length || v.size() != 41 + cid_len)
        return bad;
      p.has_preferred_address = true;
      break;
    }
    case tp_id::active_connection_id_limit:
      if (n < 2)
        return bad;
      p.active_connection_id_limit = n;
      break;
    case tp_id::initial_source_connection_id:
      if (v.size() > max_cid_length)
        return bad;
      p.has_initial_scid = true;
      p.initial_scid = connection_id(v);
      break;
    case tp_id::retry_source_connection_id:
      if (v.size() > max_cid_length)
        return bad;
      p.has_retry_scid = true;
      p.retry_scid = connection_id(v);
      break;
    }
  }
  return transport_error::no_error;
}

} // namespace vtr::quic
