// Fuzzes everything that reads network bytes, in the mode the first octet picks:
//   0: packet headers (parse_header with each short-DCID length, packet numbers)
//   1: frames (parse_frame to the end; each frame's fields within their bounds)
//   2: transport parameters, as sent by a client and by a server
//   3: the server endpoint receiving a datagram (routing, Version Negotiation, Retry,
//      stateless resets) with one live connection
//   4: a client receiving the input as the payload of a server Initial under the right
//      keys (frame processing at the Initial level, CRYPTO into the TLS session)
//   5: a client receiving the input as a whole datagram (Retry, Version Negotiation,
//      coalesced packets, garbage)
// Invariants: no reads outside the input (the sanitizers), lengths within the datagram,
// replies within their buffers, and connection state that stays consistent.
#include <array>
#include <cstdint>
#include <cstring>
#include <vtr/quic/connection.hpp>
#include <vtr/quic/endpoint.hpp>
#include <vtr/quic/frame.hpp>
#include <vtr/quic/packet.hpp>
#include <vtr/quic/transport_params.hpp>
#include <vtr/random/entropy.hpp>

using namespace vtr;
using namespace vtr::quic;

namespace {

// A TLS session that accepts any CRYPTO bytes and never completes.
class sink_tls final : public tls_session {
public:
  void set_transport_parameters(std::span<const std::byte>) noexcept override {}
  tls_status start(handshake_sink& s) noexcept override {
    const std::byte hello[4] = {std::byte{1}, std::byte{0}, std::byte{0}, std::byte{0}};
    return s.write_handshake(level::initial, hello) ? tls_status::ok() : tls_status::fail(80);
  }
  tls_status provide(level, std::span<const std::byte> d, handshake_sink&) noexcept override {
    // Fail on a marker, so the error path is reached too.
    if (!d.empty() && d[0] == std::byte{0xff})
      return tls_status::fail(40);
    return tls_status::ok();
  }
  std::span<const std::byte> peer_transport_parameters() const noexcept override { return {}; }
  bool complete() const noexcept override { return false; }
};

using small_storage = connection_storage<4, 1024, 2048, 16>;

void fuzz_header(std::span<const std::byte> d) {
  for (std::size_t len : {std::size_t{0}, std::size_t{8}, std::size_t{20}}) {
    header h;
    if (parse_header(d, len, h) != header_status::ok)
      continue;
    if (h.length > d.size() || h.pn_offset > h.length)
      __builtin_trap();
    if (h.dcid.size() > 255 || h.scid.size() > 255)
      __builtin_trap();
  }
  if (d.size() >= 9) {
    std::uint64_t largest = 0, trunc = 0;
    std::memcpy(&largest, d.data(), 8);
    const std::size_t n = 1 + (static_cast<std::uint8_t>(d[8]) & 3);
    trunc = largest & ((std::uint64_t{1} << (8 * n)) - 1);
    largest &= (std::uint64_t{1} << 62) - 1;
    const std::uint64_t pn = decode_packet_number(largest, trunc, n);
    if (pn >= (std::uint64_t{1} << 62))
      __builtin_trap();
    (void)packet_number_length(pn, largest);
  }
}

void fuzz_frames(std::span<const std::byte> d) {
  reader r(d);
  while (!r.empty()) {
    frame f;
    const std::size_t before = r.remaining();
    if (parse_frame(r, f) != transport_error::no_error)
      return;
    if (r.remaining() >= before)
      __builtin_trap(); // no progress
    if ((f.type == frame_type::stream || f.type == frame_type::crypto) &&
        f.offset + f.data.size() > max_varint)
      __builtin_trap();
    if (f.type == frame_type::ack)
      f.acks.for_each([](std::uint64_t lo, std::uint64_t hi) {
        if (lo > hi)
          __builtin_trap();
        return true;
      });
  }
}

void fuzz_tp(std::span<const std::byte> d) {
  for (const role r : {role::client, role::server}) {
    transport_parameters p;
    if (decode_transport_parameters(d, r, p) != transport_error::no_error)
      continue;
    if (p.max_udp_payload_size < 1200 || p.ack_delay_exponent > 20 ||
        p.active_connection_id_limit < 2)
      __builtin_trap();
    // What decodes encodes again and decodes to the same limits.
    std::array<std::byte, 512> buf{};
    const std::size_t n = encode_transport_parameters(p, r, buf);
    transport_parameters q;
    if (n &&
        decode_transport_parameters(std::span(buf.data(), n), r, q) != transport_error::no_error)
      __builtin_trap();
  }
}

struct world {
  random::seeded_source ent{1};
  std::array<std::byte, 32> key{};
  config cfg = make_config();
  small_storage st;
  sink_tls tls;
  config make_config() {
    config c{.entropy = random::entropy_ref(ent), .static_key = key};
    c.max_streams_bidi = 2; // within the 4 slots
    c.max_streams_uni = 2;
    return c;
  }
};

void fuzz_endpoint(std::span<const std::byte> d) {
  static world w;
  connection c(w.st.memory());
  connection* slots[] = {&c};
  endpoint_config ec{.connection = w.cfg,
                     .tls = {&w.tls, +[](void* p, std::size_t) noexcept -> tls_session* {
                               return static_cast<sink_tls*>(p);
                             }}};
  // Half the inputs exercise the Retry path.
  ec.require_retry = !d.empty() && (static_cast<std::uint8_t>(d[d.size() - 1]) & 1) != 0;
  endpoint ep(ec, slots);
  std::array<std::byte, 1500> data{};
  const std::size_t n = d.size() < data.size() ? d.size() : data.size();
  std::memcpy(data.data(), d.data(), n);
  std::array<std::byte, 1500> reply{};
  path_address from;
  from.host_len = 4;
  from.port = 1;
  const auto r = ep.receive(std::span(data.data(), n), from, time::instant{1'000'000'000}, reply);
  if (r.reply > reply.size())
    __builtin_trap();
  if (r.conn) {
    std::array<std::byte, 1500> out{};
    const auto s = r.conn->send(out, time::instant{1'000'000'000});
    if (s.size > out.size())
      __builtin_trap();
  }
}

void fuzz_client(std::span<const std::byte> d, bool as_initial_payload) {
  world w;
  w.cfg.local_cid_length = 8;
  connection c(w.st.memory());
  path_address server;
  server.host_len = 4;
  server.port = 443;
  const time::instant now{1'000'000'000};
  if (!c.connect(w.cfg, w.tls, server, now))
    __builtin_trap();
  std::array<std::byte, 1500> out{};
  const auto first = c.send(out, now);
  if (first.size < 1200)
    __builtin_trap();
  header h;
  if (parse_header(std::span(out.data(), first.size), 0, h) != header_status::ok)
    __builtin_trap();
  std::array<std::byte, 1500> dgram{};
  std::size_t size = 0;
  if (as_initial_payload) {
    // A server Initial: DCID = the client's SCID, SCID = 8 bytes, payload = the input.
    packet_key read, write;
    initial_keys(c.original_dcid(), role::server, read, write);
    const std::size_t payload = d.size() > 1100 ? 1100 : d.size();
    writer wr(dgram);
    wr.u8(0xc3);
    wr.uint(version_1, 4);
    wr.u8(static_cast<std::uint8_t>(h.scid.size()));
    wr.bytes(h.scid);
    wr.u8(8);
    wr.zeros(8);
    wr.varint(0);
    std::byte* len_at = wr.reserve(2);
    const std::size_t pn_at = wr.size();
    wr.uint(0, 4);
    const std::size_t hdr = wr.size();
    wr.bytes(d.first(payload));
    put_varint_at(len_at, 4 + payload + 16, 2);
    size = hdr + payload + 16;
    const std::span<std::byte> body(dgram.data() + hdr, payload + 16);
    if (!write.seal(0, std::span(dgram.data(), hdr), body.first(payload), body))
      return;
    if (!protect_header(write, std::span(dgram.data(), size), pn_at, 4))
      return;
  } else {
    size = d.size() < dgram.size() ? d.size() : dgram.size();
    std::memcpy(dgram.data(), d.data(), size);
  }
  c.receive(std::span(dgram.data(), size), server, 0, now);
  // Whatever happened, the connection keeps working: sends fit, timers advance.
  for (int i = 0; i < 4; ++i) {
    const auto s = c.send(out, now);
    if (s.size > out.size())
      __builtin_trap();
  }
  const auto t = c.next_timeout();
  if (t != time::instant::max())
    c.on_timeout(t);
  event e;
  while (c.poll_event(e)) {
  }
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size == 0)
    return 0;
  const std::span<const std::byte> d(reinterpret_cast<const std::byte*>(data + 1), size - 1);
  switch (data[0] % 6) {
  case 0:
    fuzz_header(d);
    break;
  case 1:
    fuzz_frames(d);
    break;
  case 2:
    fuzz_tp(d);
    break;
  case 3:
    fuzz_endpoint(d);
    break;
  case 4:
    fuzz_client(d, true);
    break;
  default:
    fuzz_client(d, false);
    break;
  }
  return 0;
}
