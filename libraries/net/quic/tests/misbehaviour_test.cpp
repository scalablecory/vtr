// Every nameable misbehaviour of a peer, each answered with the error RFC 9000 names for
// it (and the connection closed), and the resource limits under abuse: what does not fit
// is dropped or refused and counted, and the connection survives.
#include <memory>
#include <vtr/quic/testing/harness.hpp>
#include <vtr/testing/testing.hpp>

#include "decode.hpp"
#include "peer.hpp"
#include "util.hpp"

using namespace vtr;
using namespace vtr::quic;
using namespace vtr::quic::testing;
using namespace quic_test;

TEST_CASE("quic misbehaviour: STREAM past the stream's flow-control limit is FLOW_CONTROL_ERROR") {
  established<> e;
  const std::uint64_t window = e.h.server.peer_parameters().initial_max_stream_data_bidi_remote;
  REQUIRE(window == 8192); // the client's limit for the server; ours for the client is the same
  e.to_server(stream_frame(0, 8192, 1, false));
  CHECK(e.server_failed(transport_error::flow_control_error));
  CHECK(e.client_told(transport_error::flow_control_error));
}

TEST_CASE("quic misbehaviour: data past MAX_DATA over two streams is FLOW_CONTROL_ERROR") {
  established<> e({}, [](harness& h) {
    h.scfg->max_data = 3000;
    h.reconfigure_server();
  });
  e.to_server(stream_frame(4, 0, 1500, false));
  CHECK(e.h.server.state() == conn_state::established);
  e.to_server(stream_frame(8, 0, 1600, false)); // 1 + 1500 + 1600 > 3000
  CHECK(e.server_failed(transport_error::flow_control_error));
}

TEST_CASE("quic misbehaviour: forged packets past the integrity limit are AEAD_LIMIT_REACHED") {
  // RFC 9001 6.6: past the integrity limit of failed authentications, the connection
  // ends. The limit is lowered to 3 so the test can reach it.
  established<> e({}, [](harness& h) {
    h.scfg->integrity_limit = 3;
    h.reconfigure_server();
  });
  // Sealed with the server's own secret: the server cannot authenticate them.
  packet_key wrong;
  REQUIRE(wrong.install(e.suite, e.h.stls.secret(level::application, true)));
  const auto f = stream_frame(4, 0, 10, false);
  for (int i = 0; i < 2; ++i)
    e.h.inject(dir::to_server, seal_packet(wrong, packet_type::one_rtt, e.server_cid, {}, e.pn++, f,
                                           0, e.h.client.key_phase()));
  CHECK(e.h.server.state() == conn_state::established);
  e.h.inject(dir::to_server, seal_packet(wrong, packet_type::one_rtt, e.server_cid, {}, e.pn++, f,
                                         0, e.h.client.key_phase()));
  CHECK(e.server_failed(transport_error::aead_limit_reached));
}

TEST_CASE("quic misbehaviour: a stream past MAX_STREAMS is STREAM_LIMIT_ERROR") {
  established<> e;
  e.to_server(stream_frame(4 * 8, 0, 1, false)); // the ninth client bidi stream
  CHECK(e.server_failed(transport_error::stream_limit_error));
}

TEST_CASE(
    "quic misbehaviour: STREAM on a send-only or unopened local stream is STREAM_STATE_ERROR") {
  {
    established<> e;
    e.to_server(stream_frame(3, 0, 1, false)); // the server's uni stream: it only sends
    CHECK(e.server_failed(transport_error::stream_state_error));
  }
  {
    established<> e;
    e.to_server(stream_frame(1, 0, 1, false)); // a server bidi stream it never opened
    CHECK(e.server_failed(transport_error::stream_state_error));
  }
}

TEST_CASE("quic misbehaviour: data past the final size, or a changed one, is FINAL_SIZE_ERROR") {
  {
    established<> e;
    e.to_server(stream_frame(4, 0, 10, true));
    e.to_server(stream_frame(4, 10, 1, false));
    CHECK(e.server_failed(transport_error::final_size_error));
  }
  {
    established<> e;
    e.to_server(stream_frame(4, 0, 10, false));
    e.to_server(frames([](writer& w) { write_reset_stream(w, 4, 0, 5); }));
    CHECK(e.server_failed(transport_error::final_size_error));
  }
  {
    established<> e;
    e.to_server(stream_frame(4, 0, 10, true));
    e.to_server(stream_frame(4, 0, 8, true)); // a second, smaller FIN
    CHECK(e.server_failed(transport_error::final_size_error));
  }
}

TEST_CASE("quic misbehaviour: MAX_STREAM_DATA or STOP_SENDING for a receive-only stream") {
  {
    established<> e;
    e.to_server(stream_frame(2, 0, 1, false)); // the client's uni stream 2 now exists
    e.to_server(frames([](writer& w) { write_max_stream_data(w, 2, 100000); }));
    CHECK(e.server_failed(transport_error::stream_state_error));
  }
  {
    established<> e;
    e.to_server(stream_frame(2, 0, 1, false));
    e.to_server(frames([](writer& w) { write_stop_sending(w, 2, 0); }));
    CHECK(e.server_failed(transport_error::stream_state_error));
  }
  {
    established<> e;
    e.to_server(frames([](writer& w) { write_reset_stream(w, 3, 0, 0); })); // server's uni
    CHECK(e.server_failed(transport_error::stream_state_error));
  }
}

TEST_CASE("quic misbehaviour: an ACK of a packet never sent is PROTOCOL_VIOLATION") {
  established<> e;
  const std::uint64_t r[] = {5'000'000, 5'000'000};
  e.to_server(frames([&](writer& w) { write_ack(w, 0, r); }));
  CHECK(e.server_failed(transport_error::protocol_violation));
}

TEST_CASE("quic misbehaviour: frames only a server sends, from a client, are PROTOCOL_VIOLATION") {
  {
    established<> e;
    e.to_server(
        frames([](writer& w) { w.u8(static_cast<std::uint8_t>(frame_type::handshake_done)); }));
    CHECK(e.server_failed(transport_error::protocol_violation));
  }
  {
    established<> e;
    e.to_server(frames([](writer& w) { write_new_token(w, hex("0102")); }));
    CHECK(e.server_failed(transport_error::protocol_violation));
  }
}

TEST_CASE(
    "quic misbehaviour: retiring an ID never issued, or the one in use, is PROTOCOL_VIOLATION") {
  {
    established<> e;
    e.to_server(frames([](writer& w) { write_retire_connection_id(w, 100); }));
    CHECK(e.server_failed(transport_error::protocol_violation));
  }
  {
    established<> e;
    // The packet's DCID is the server's sequence 0.
    e.to_server(frames([](writer& w) { write_retire_connection_id(w, 0); }));
    CHECK(e.server_failed(transport_error::protocol_violation));
  }
}

TEST_CASE("quic misbehaviour: NEW_CONNECTION_ID past our limit is CONNECTION_ID_LIMIT_ERROR") {
  established<> e;
  std::array<std::byte, 16> token{};
  // The client issued its 4 (our active_connection_id_limit); one more is over the limit,
  // though a slot is still free (the storage has 8).
  for (std::uint64_t s = 10; s < 11; ++s) {
    token[0] = static_cast<std::byte>(s);
    std::array<std::byte, 8> cid{};
    cid.fill(static_cast<std::byte>(s));
    e.to_server(frames([&](writer& w) { write_new_connection_id(w, s, 0, cid, token); }));
  }
  CHECK(e.server_failed(transport_error::connection_id_limit_error));
}

TEST_CASE("quic misbehaviour: a sequence number reused for another ID is PROTOCOL_VIOLATION") {
  established<> e;
  std::array<std::byte, 16> token{};
  std::array<std::byte, 8> a{}, b{};
  a.fill(std::byte{0xa1});
  b.fill(std::byte{0xb2});
  // Sequence 20 retires everything before it (so the active limit is not the issue).
  e.to_server(frames([&](writer& w) { write_new_connection_id(w, 20, 20, a, token); }));
  REQUIRE(e.h.server.state() == conn_state::established);
  // The same frame again is a repeat, and fine.
  e.to_server(frames([&](writer& w) { write_new_connection_id(w, 20, 20, a, token); }));
  REQUIRE(e.h.server.state() == conn_state::established);
  token[0] = std::byte{1};
  e.to_server(frames([&](writer& w) { write_new_connection_id(w, 20, 20, b, token); }));
  CHECK(e.server_failed(transport_error::protocol_violation));
}

TEST_CASE("quic misbehaviour: NEW_CONNECTION_ID to a peer using empty IDs is PROTOCOL_VIOLATION") {
  // A client with empty connection IDs: the server sends it packets with an empty DCID,
  // so a NEW_CONNECTION_ID from that client is a violation at the server.
  harness_options o;
  o.client_cid_length = 0;
  harness h(o);
  h.record = true;
  REQUIRE(h.handshake());
  // One 1-RTT packet from the client.
  const auto id = *h.client.open_stream(stream_kind::uni);
  REQUIRE(h.client.write(id, hex("01"), io::flush).has_value());
  h.flush();
  std::vector<std::byte> server_cid;
  for (const auto& [d, b] : h.log)
    if (d == dir::to_server && !is_long_header(b[0]))
      server_cid.assign(b.begin() + 1, b.begin() + 9);
  REQUIRE(server_cid.size() == 8);
  packet_key k;
  REQUIRE(k.install(cipher_suite::aes128_gcm_sha256, h.ctls.secret(level::application, true)));
  std::array<std::byte, 16> token{};
  std::array<std::byte, 8> cid{};
  cid.fill(std::byte{0x77});
  const auto f = frames([&](writer& w) { write_new_connection_id(w, 9, 0, cid, token); });
  h.inject(dir::to_server, seal_packet(k, packet_type::one_rtt, server_cid, {}, 1'000'000, f, 0,
                                       h.client.key_phase()));
  CHECK(h.server.close_reason().code ==
        static_cast<std::uint64_t>(transport_error::protocol_violation));
  CHECK(h.server.close_reason().local);
  CHECK(h.server.close_reason().frame == 0x18);
}

TEST_CASE("quic misbehaviour: an unknown frame type is FRAME_ENCODING_ERROR") {
  established<> e;
  e.to_server(hex("4021"));
  CHECK(e.server_failed(transport_error::frame_encoding_error));
  CHECK_EQ(e.h.server.close_reason().frame, 0x21u);
}

TEST_CASE("quic misbehaviour: a truncated frame is FRAME_ENCODING_ERROR") {
  established<> e;
  e.to_server(hex("0e000a05")); // STREAM with OFF and LEN, data missing
  CHECK(e.server_failed(transport_error::frame_encoding_error));
}

TEST_CASE("quic misbehaviour: reserved header bits set are PROTOCOL_VIOLATION") {
  established<> e;
  e.to_server(hex("01"), 1);
  CHECK(e.server_failed(transport_error::protocol_violation));
}

TEST_CASE("quic misbehaviour: either reserved bit of a short header is PROTOCOL_VIOLATION, "
          "told to the peer (17.3.1)") {
  for (const std::uint8_t reserved : {std::uint8_t{1}, std::uint8_t{2}, std::uint8_t{3}}) {
    established<> e;
    e.to_server(hex("01"), reserved);
    CHECK(e.server_failed(transport_error::protocol_violation));
    CHECK(e.client_told(transport_error::protocol_violation));
  }
  established<> e;
  e.to_server(hex("01"), 0); // the twin: clear bits, taken
  CHECK(e.h.server.state() == conn_state::established);
}

TEST_CASE("quic misbehaviour: the CONNECTION_CLOSE for an unknown or forbidden frame names its "
          "type (12.4, 19.19)") {
  // Unknown types of one, two and four bytes; frames only a server sends (19.7, 19.20).
  const std::pair<const char*, std::uint64_t> table[] = {
      {"1f", 0x1f}, {"4021", 0x21}, {"80003fff", 0x3fff}, {"1e", 0x1e}, {"070102", 0x07},
  };
  for (const auto& [payload, type] : table) {
    established<> e;
    auto down = sniff(e, dir::to_client);
    e.h.tap = std::ref(down);
    e.to_server(hex(payload));
    CHECK_EQ(e.h.server.close_reason().frame, type);
    REQUIRE(e.h.settle(time::milliseconds(50)));
    const auto closes = down.of(frame_type::connection_close);
    REQUIRE(!closes.empty());
    CHECK_EQ(closes[0].second.frame_kind, type);
    const auto want =
        type <= 0x1e ? transport_error::protocol_violation : transport_error::frame_encoding_error;
    CHECK_EQ(closes[0].second.error_code, static_cast<std::uint64_t>(want));
  }
}

TEST_CASE("quic misbehaviour: a packet with no frames is PROTOCOL_VIOLATION") {
  established<> e;
  e.to_server({});
  CHECK(e.server_failed(transport_error::protocol_violation));
}

TEST_CASE("quic misbehaviour: CRYPTO past the buffer is CRYPTO_BUFFER_EXCEEDED") {
  established<> e;
  e.to_client(frames([](writer& w) {
    const std::byte b[1] = {};
    write_crypto(w, 100'000, b);
  }));
  CHECK(e.client_failed(transport_error::crypto_buffer_exceeded));
}

TEST_CASE("quic misbehaviour: STREAM in an Initial packet is PROTOCOL_VIOLATION") {
  harness h;
  h.record = true;
  int n = 0;
  h.tap = [&](dir d, std::vector<std::byte>&) { return d != dir::to_server || ++n == 1; };
  REQUIRE(h.start());
  REQUIRE(
      h.run_until([&] { return h.server.state() == conn_state::handshaking; }, time::seconds(1)));
  // The client's SCID, from its first Initial.
  header hd;
  REQUIRE(parse_header(h.log[0].second, 0, hd) == header_status::ok);
  packet_key read, write;
  initial_keys(h.client.original_dcid(), role::client, read, write);
  const auto f = stream_frame(0, 0, 4, false);
  h.inject(dir::to_server,
           seal_packet(write, packet_type::initial, h.client.original_dcid(), hd.scid, 7, f, 1200));
  CHECK(h.server.close_reason().code ==
        static_cast<std::uint64_t>(transport_error::protocol_violation));
  CHECK(h.server.close_reason().frame == 0x0a);
}

TEST_CASE("quic misbehaviour: Initial CRYPTO past the ClientHello, after the server reads "
          "Handshake, is PROTOCOL_VIOLATION (RFC 9001 4.1.3)") {
  // Review P11T-10: data past the end of a level TLS has left, with a gap, never reached
  // TLS (which checks only what is contiguous) and was kept until the level went.
  harness h;
  h.record = true;
  int n = 0;
  h.tap = [&](dir d, std::vector<std::byte>&) { return d != dir::to_server || ++n == 1; };
  REQUIRE(h.start());
  REQUIRE(
      h.run_until([&] { return h.server.state() == conn_state::handshaking; }, time::seconds(1)));
  header hd;
  REQUIRE(parse_header(h.log[0].second, 0, hd) == header_status::ok);
  packet_key read, write;
  initial_keys(h.client.original_dcid(), role::client, read, write);
  const std::byte some[8] = {};
  // A retransmission of what the server has (offset 0): ignored.
  h.inject(dir::to_server,
           seal_packet(write, packet_type::initial, h.client.original_dcid(), hd.scid, 7,
                       frames([&](writer& w) { write_crypto(w, 0, some); }), 1200));
  CHECK(h.server.state() == conn_state::handshaking);
  // Past the ClientHello's end, with a gap: the flow had ended.
  h.inject(dir::to_server,
           seal_packet(write, packet_type::initial, h.client.original_dcid(), hd.scid, 8,
                       frames([&](writer& w) { write_crypto(w, 3000, some); }), 1200));
  CHECK_EQ(h.server.close_reason().code,
           static_cast<std::uint64_t>(transport_error::protocol_violation));
  CHECK(h.server.close_reason().frame == 0x06); // CRYPTO
}

TEST_CASE("quic misbehaviour: a TLS alert closes with CRYPTO_ERROR (0x100 + alert)") {
  harness_options o;
  o.server_tls.alert_on_message = msg_client_hello;
  o.server_tls.alert = 40;
  harness h(o);
  REQUIRE(h.start());
  REQUIRE(h.run_until(
      [&] {
        return h.client.state() == conn_state::draining || h.client.state() == conn_state::closed;
      },
      time::seconds(10)));
  CHECK_EQ(h.client.close_reason().code, 0x128u);
  CHECK(!h.client.close_reason().local);
  CHECK_EQ(h.server.close_reason().code, 0x128u);
}

TEST_CASE("quic misbehaviour: a bad Finished fails the handshake with CRYPTO_ERROR") {
  harness_options o;
  o.client_tls.bad_finished = true;
  harness h(o);
  REQUIRE(h.start());
  REQUIRE(h.run_until(
      [&] {
        return h.client.state() == conn_state::draining || h.client.state() == conn_state::closed;
      },
      time::seconds(10)));
  CHECK_EQ(h.server.close_reason().code, 0x100u + 51);
  CHECK(!h.server.handshake_confirmed());
}

TEST_CASE("quic misbehaviour: no transport parameters is a missing_extension alert") {
  harness_options o;
  o.client_tls.send_tp = false;
  harness h(o);
  REQUIRE(h.start());
  REQUIRE(h.run_until(
      [&] {
        return h.server.state() == conn_state::closing || h.server.state() == conn_state::closed;
      },
      time::seconds(10)));
  CHECK_EQ(h.server.close_reason().code, 0x100u + 109);
}

namespace {

// A session that completes without ever giving the 1-RTT secrets (a buggy TLS).
class no_app_keys final : public tls_session, public handshake_sink {
public:
  explicit no_app_keys(fake_tls& in) : in_(in) {}
  void set_transport_parameters(std::span<const std::byte> tp) noexcept override {
    in_.set_transport_parameters(tp);
  }
  tls_status start(handshake_sink& s) noexcept override {
    out_ = &s;
    return in_.start(*this);
  }
  tls_status provide(level l, std::span<const std::byte> d, handshake_sink& s) noexcept override {
    out_ = &s;
    return in_.provide(l, d, *this);
  }
  std::span<const std::byte> peer_transport_parameters() const noexcept override {
    return in_.peer_transport_parameters();
  }
  bool complete() const noexcept override { return in_.complete(); }
  bool write_handshake(level l, std::span<const std::byte> d) noexcept override {
    return out_->write_handshake(l, d);
  }
  bool set_write_secret(level l, cipher_suite s, std::span<const std::byte> k) noexcept override {
    return l == level::application ? true : out_->set_write_secret(l, s, k);
  }
  bool set_read_secret(level l, cipher_suite s, std::span<const std::byte> k) noexcept override {
    return l == level::application ? true : out_->set_read_secret(l, s, k);
  }

private:
  fake_tls& in_;
  handshake_sink* out_ = nullptr;
};

} // namespace

TEST_CASE("quic misbehaviour: a TLS session complete without 1-RTT secrets is CRYPTO_ERROR") {
  // Review P11Q-3: not a silent wedge until the idle timeout.
  constexpr std::uint64_t internal = 0x100u + alert_internal_error;
  {
    harness h;
    no_app_keys w(h.stls);
    endpoint_config ec{.connection = *h.scfg,
                       .tls = {&w, +[](void* c, std::size_t) noexcept -> tls_session* {
                                 return static_cast<no_app_keys*>(c);
                               }}};
    h.ep.reset();
    h.ep.emplace(ec, std::span<connection* const>(h.slots));
    REQUIRE(h.start());
    REQUIRE(h.run_until(
        [&] {
          return h.client.state() == conn_state::draining || h.client.state() == conn_state::closed;
        },
        time::seconds(5)));
    CHECK_EQ(h.server.close_reason().code, internal);
    CHECK(h.server.close_reason().local);
    CHECK(!h.server.close_reason().idle);
    CHECK_EQ(h.client.close_reason().code, internal); // told, not idled out
    CHECK(!h.client.close_reason().local);
  }
  {
    harness h;
    no_app_keys w(h.ctls);
    REQUIRE(h.client.connect(*h.ccfg, w, h.server_addr, h.now));
    REQUIRE(h.run_until(
        [&] {
          return h.server.state() == conn_state::draining || h.server.state() == conn_state::closed;
        },
        time::seconds(5)));
    CHECK_EQ(h.client.close_reason().code, internal);
    CHECK_EQ(h.server.close_reason().code, internal);
    CHECK(!h.server.close_reason().idle);
  }
}

TEST_CASE("quic misbehaviour: invalid transport parameters are TRANSPORT_PARAMETER_ERROR") {
  {
    harness_options o;
    o.client_tls.tp_override = hex("0302447f"); // max_udp_payload_size 1151
    harness h(o);
    REQUIRE(h.start());
    REQUIRE(h.run_until(
        [&] {
          return h.server.state() == conn_state::closing || h.server.state() == conn_state::closed;
        },
        time::seconds(10)));
    CHECK_EQ(h.server.close_reason().code,
             static_cast<std::uint64_t>(transport_error::transport_parameter_error));
  }
  {
    // Valid parameters with an initial_source_connection_id that is not the client's
    // SCID (7.3).
    transport_parameters p;
    p.initial_max_data = 100000;
    p.has_initial_scid = true;
    p.initial_scid = connection_id(hex("aaaaaaaaaaaaaaaa"));
    std::array<std::byte, 128> buf{};
    const std::size_t n = encode_transport_parameters(p, role::client, buf);
    harness_options o;
    o.client_tls.tp_override.assign(buf.begin(), buf.begin() + static_cast<std::ptrdiff_t>(n));
    harness h(o);
    REQUIRE(h.start());
    REQUIRE(h.run_until(
        [&] {
          return h.server.state() == conn_state::closing || h.server.state() == conn_state::closed;
        },
        time::seconds(10)));
    CHECK_EQ(h.server.close_reason().code,
             static_cast<std::uint64_t>(transport_error::transport_parameter_error));
  }
  {
    // A server whose original_destination_connection_id is wrong (7.3): the client fails.
    transport_parameters p;
    p.has_original_dcid = true;
    p.original_dcid = connection_id(hex("0000000000000000"));
    p.has_initial_scid = true;
    p.initial_scid = connection_id(hex("1111111111111111"));
    std::array<std::byte, 128> buf{};
    const std::size_t n = encode_transport_parameters(p, role::server, buf);
    harness_options o;
    o.server_tls.tp_override.assign(buf.begin(), buf.begin() + static_cast<std::ptrdiff_t>(n));
    harness h(o);
    REQUIRE(h.start());
    REQUIRE(h.run_until(
        [&] {
          return h.client.state() == conn_state::closing || h.client.state() == conn_state::closed;
        },
        time::seconds(10)));
    CHECK_EQ(h.client.close_reason().code,
             static_cast<std::uint64_t>(transport_error::transport_parameter_error));
  }
}

// Resources under abuse.

TEST_CASE("quic exhaustion: retiring every ID again and again stops at the issue budget") {
  established<> e({}, [](harness& h) {
    h.scfg->cid_budget = 6;
    h.reconfigure_server();
  });
  std::uint64_t next = 1;
  for (int round = 0; round < 40; ++round) {
    const std::uint64_t issued = e.h.server.statistics().cids_issued;
    if (next > issued) {
      // Let the server's NEW_CONNECTION_IDs out (and in).
      (void)e.h.run_until([] { return false; }, time::milliseconds(50));
      if (next > e.h.server.statistics().cids_issued)
        break;
    }
    e.to_server(frames([&](writer& w) { write_retire_connection_id(w, next); }));
    ++next;
    REQUIRE(e.h.server.state() == conn_state::established);
  }
  CHECK(e.h.server.statistics().cids_issued <= 6);
  CHECK(e.h.server.statistics().cid_budget_exhausted > 0);
  CHECK(e.h.server.state() == conn_state::established);
}

TEST_CASE("quic exhaustion: a flood of PATH_CHALLENGE gets one PATH_RESPONSE") {
  established<> e;
  const auto f = frames([](writer& w) {
    for (int i = 0; i < 100; ++i) {
      std::array<std::byte, 8> d{};
      d[0] = static_cast<std::byte>(i);
      write_path_frame(w, frame_type::path_challenge, d);
    }
  });
  auto ev = app_eavesdropper_for_server(e);
  std::size_t responses = 0;
  e.h.tap = [&](dir d, std::vector<std::byte>& b) {
    if (d == dir::to_client)
      for (const auto& p : ev.open(b))
        for (const auto& fr : p.frames())
          responses += fr.type == frame_type::path_response;
    return true;
  };
  e.to_server(f);
  e.h.flush();
  CHECK_EQ(responses, 1u);
  CHECK(e.h.server.state() == conn_state::established);
}

TEST_CASE(
    "quic exhaustion: STREAM fragments beyond the reassembly ranges are dropped, then healed") {
  established<> e;
  // 20 one-byte fragments with gaps: more than the 7 a stream tracks beside the bytes in order.
  for (std::uint64_t off = 2; off <= 40; off += 2) {
    const auto f = frames([&](writer& w) {
      write_stream_header(w, 4, off, 1, false);
      w.u8(static_cast<std::uint8_t>(off));
    });
    e.to_server(f);
  }
  CHECK(e.h.server.state() == conn_state::established);
  // The whole range at once heals it.
  const auto f = frames([&](writer& w) {
    write_stream_header(w, 4, 0, 42, true);
    for (int i = 0; i < 42; ++i)
      w.u8(static_cast<std::uint8_t>(i));
  });
  e.to_server(f);
  std::array<std::byte, 64> b{};
  bool fin = false;
  const auto r = e.h.server.read(4, b, fin);
  REQUIRE(r.has_value());
  CHECK_EQ(*r, 42u);
  CHECK(fin);
  CHECK_EQ(static_cast<int>(b[41]), 41);
  CHECK(e.h.server.statistics().range_overflows >= 13); // 20 fragments, 7 places
}

TEST_CASE(
    "quic exhaustion: bytes that come in order have room beside all gaps, a part of the first "
    "gap's too") {
  established<> e;
  const auto fragment = [&](std::uint64_t off) {
    return frames([&](writer& w) {
      write_stream_header(w, 4, off, 1, false);
      w.u8(static_cast<std::uint8_t>(off));
    });
  };
  for (std::uint64_t i = 0; i < 9; ++i) // more than it can remember
    e.to_server(fragment(4 + 4 * i));
  const auto overflows = e.h.server.statistics().range_overflows;
  REQUIRE(overflows > 0u);
  // A sender whose datagrams have another size now: what it sends again fills no gap whole. Were
  // it refused, every byte after it would wait for it, and it would be refused each time.
  for (std::uint64_t off = 0; off < 4; ++off) {
    e.to_server(fragment(off));
    std::array<std::byte, 64> b{};
    bool fin = false;
    const auto r = e.h.server.read(4, b, fin);
    REQUIRE(r.has_value());
    CHECK_EQ(*r, off == 3 ? 2u : 1u); // the last one meets the first fragment
    CHECK_EQ(static_cast<unsigned>(b[0]), off);
  }
  CHECK_EQ(e.h.server.statistics().range_overflows, overflows);
  // Six are left, from 8 to 28. Bytes in order that nobody has read have the range kept for them,
  // so two more fit beside them: no gap's place is lost for it.
  e.to_server(fragment(5));
  e.to_server(fragment(40));
  CHECK_EQ(e.h.server.statistics().range_overflows, overflows);
  e.to_server(fragment(44));
  CHECK_EQ(e.h.server.statistics().range_overflows, overflows + 1);
}

TEST_CASE("quic exhaustion: a copy of a packet whose fragment did not fit does nothing (12.3)") {
  established<> e;
  const auto fragment = [&](std::uint64_t off) {
    return frames([&](writer& w) {
      write_stream_header(w, 4, off, 1, false);
      w.u8(7);
    });
  };
  for (const std::uint64_t i : {0, 1, 2, 3, 4, 5, 6, 8}) // the eighth range is for bytes in order
    e.to_server(fragment(2 + 4 * i));
  const auto& stats = e.h.server.statistics();
  REQUIRE(stats.range_overflows == 1);
  const auto before = stats.duplicates;
  --e.pn; // the same number again: from the network, or from somebody who kept it
  e.to_server(fragment(2 + 4 * 8));
  CHECK_EQ(stats.range_overflows, 1u);
  CHECK_EQ(stats.duplicates, before + 1);
  // Under a new number, as its sender sends it again, it is read.
  e.to_server(fragment(2 + 4 * 8));
  CHECK_EQ(stats.range_overflows, 2u); // read, and there is no room yet
  e.to_server(frames([&](writer& w) {
    write_stream_header(w, 4, 0, 32, false);
    for (int i = 0; i < 32; ++i)
      w.u8(7);
  }));
  e.to_server(fragment(2 + 4 * 8));
  CHECK_EQ(stats.range_overflows, 2u);
  CHECK_EQ(stats.duplicates, before + 1);
  CHECK(e.h.server.state() == conn_state::established);
}

TEST_CASE("quic exhaustion: a packet whose fragment did not fit the ranges is not acknowledged") {
  // Review P11Q-1: the dropped bytes must come again, so the packet that carried them is
  // not acknowledged (the peer declares it lost and resends its frames). STREAM and CRYPTO.
  for (const bool crypto : {false, true}) {
    established<> e;
    if (crypto && e.h.sessions_done != 0)
      continue; // memory on demand: CRYPTO after the handshake is an error by itself
    const std::uint64_t first = e.pn;
    // Nine one-byte fragments with gaps, one per packet: the eighth and ninth need the range that
    // is kept for bytes in order, and one more.
    for (std::uint64_t i = 0; i < 9; ++i) {
      const auto f = frames([&](writer& w) {
        const std::byte one[1] = {static_cast<std::byte>(i)};
        if (crypto)
          write_crypto(w, 2 + 4 * i, one);
        else {
          write_stream_header(w, 4, 2 + 4 * i, 1, false);
          w.u8(static_cast<std::uint8_t>(i));
        }
      });
      e.to_server(f);
    }
    REQUIRE(e.h.server.state() == conn_state::established);
    CHECK_EQ(e.h.server.statistics().range_overflows, 2u);
    // What the server's ACKs say (they cannot go to the client: the packet numbers were
    // forged in its space).
    auto ev = app_eavesdropper_for_server(e);
    std::vector<std::uint64_t> acked;
    e.h.tap = [&](dir d, std::vector<std::byte>& b) {
      if (d == dir::to_client)
        for (const auto& p : ev.open(b))
          for (const auto& fr : p.frames())
            if (fr.type == frame_type::ack)
              fr.acks.for_each([&](std::uint64_t lo, std::uint64_t hi) {
                for (std::uint64_t pn = std::max(lo, first); pn <= hi; ++pn)
                  acked.push_back(pn);
                return true;
              });
      return false;
    };
    e.h.flush();
    (void)e.h.run_until([] { return false; }, time::milliseconds(100));
    auto has = [&](std::uint64_t pn) { return std::ranges::find(acked, pn) != acked.end(); };
    for (std::uint64_t i = 0; i < 7; ++i)
      CHECK(has(first + i));
    CHECK(!has(first + 7));
    CHECK(!has(first + 8));
    CHECK(e.h.server.state() == conn_state::established);
  }
}

TEST_CASE("quic exhaustion: fragments past the reassembly ranges come again from a real sender") {
  // Review P11Q-1's repro: 20 flushed 10-byte writes, every second datagram lost once,
  // leave ten holes in the receive window at once; the stream must still complete.
  harness h;
  REQUIRE(h.handshake());
  const auto id = *h.client.open_stream(stream_kind::uni);
  int n = 0;
  bool dropping = true;
  h.tap = [&](dir d, std::vector<std::byte>& b) {
    if (d != dir::to_server || !dropping || is_long_header(b[0]))
      return true;
    return (n++ % 2) == 0; // keep 0, 2, 4, ...; lose 1, 3, 5, ...
  };
  const auto data = pattern(200, 7);
  for (int i = 0; i < 20; ++i) {
    const io::write_mode opt = i == 19 ? io::flush | io::end : io::flush;
    const auto r = h.client.write(id, std::span(data.data() + 10 * i, 10), opt);
    REQUIRE(r.has_value());
    REQUIRE(*r == 10u);
    (void)h.flush();
  }
  dropping = false;
  std::vector<std::byte> got;
  bool fin = false;
  REQUIRE(h.run_until(
      [&] {
        std::array<std::byte, 512> b{};
        for (;;) {
          bool f = false;
          auto r = h.server.read(id, b, f);
          if (!r)
            break;
          got.insert(got.end(), b.begin(), b.begin() + static_cast<std::ptrdiff_t>(*r));
          fin = fin || f;
          if (*r == 0)
            break;
        }
        return fin;
      },
      time::seconds(20)));
  CHECK(got == data);
  CHECK(h.server.statistics().range_overflows > 0); // the case did happen
  CHECK(h.server.state() == conn_state::established);
}

TEST_CASE("quic exhaustion: packet number gaps past the ACK ranges keep the connection") {
  established<> e;
  for (int i = 0; i < 40; ++i) {
    e.pn += 2; // a gap each time: more ranges than the 16 tracked
    e.to_server(hex("01"));
  }
  CHECK(e.h.server.state() == conn_state::established);
  // An old packet number below what is still tracked is a duplicate.
  const auto before = e.h.server.statistics().duplicates;
  const auto saved = e.pn;
  e.pn = 1'000'001;
  e.to_server(hex("01"));
  e.pn = saved;
  CHECK(e.h.server.statistics().duplicates > before);
  // Its ACK carries at most the 16 ranges it tracks. (The client cannot take that ACK:
  // the packet numbers were forged in its space.)
  auto ev = app_eavesdropper_for_server(e);
  std::size_t acks = 0;
  e.h.tap = [&](dir d, std::vector<std::byte>& b) {
    if (d == dir::to_client)
      for (const auto& p : ev.open(b))
        for (const auto& f : p.frames())
          if (f.type == frame_type::ack) {
            ++acks;
            CHECK(f.acks.count() <= 16);
          }
    return false;
  };
  e.h.flush();
  (void)e.h.run_until([] { return false; }, time::milliseconds(100));
  CHECK(acks > 0);
}

TEST_CASE("quic exhaustion: a sent-packet ring smaller than the window limits what is in flight") {
  // Eight application records against a ten-packet initial window (and a stream ring
  // that holds more than that in flight).
  using tiny = connection_storage<16, 32768, 4096, 8>;
  basic_harness<tiny> h;
  REQUIRE(h.handshake());
  const auto id = *h.client.open_stream(stream_kind::uni);
  transfer up{h.client, h.server, id, pattern(60'000, 4)};
  std::uint64_t most = 0;
  REQUIRE(h.run_until([&] {
    most = std::max(most, h.client.congestion().in_flight());
    return up.pump();
  }));
  CHECK(up.got == up.data);
  // Never more than eight packets' worth in flight, and nothing evicted.
  CHECK(most <= 8 * 1200);
  CHECK_EQ(h.client.statistics().evicted_records, 0u);
}

TEST_CASE("quic exhaustion: with the ring full and no ACKs, PTO probes evict the oldest") {
  using tiny = connection_storage<16, 32768, 4096, 8>;
  basic_harness<tiny> h;
  REQUIRE(h.handshake());
  const auto id = *h.client.open_stream(stream_kind::uni);
  transfer up{h.client, h.server, id, pattern(40'000, 5)};
  // The server's ACKs are lost for a while: the client's ring fills, then PTOs fire.
  bool drop = true;
  h.tap = [&](dir d, std::vector<std::byte>&) { return !(drop && d == dir::to_client); };
  (void)h.run_until(
      [&] {
        up.pump();
        return h.client.statistics().evicted_records > 0;
      },
      time::seconds(30));
  CHECK(!h.stalled);
  CHECK(h.client.statistics().evicted_records > 0);
  CHECK(h.client.statistics().pto_count > 0);
  drop = false;
  REQUIRE(h.run_until([&] { return up.pump(); }, time::seconds(120)));
  CHECK(up.got == up.data);
}

TEST_CASE("quic exhaustion: streams of the peer beyond our slots are refused by the limit") {
  // Our limits never exceed the slots (the config is refused otherwise).
  harness h;
  h.scfg->max_streams_bidi = 12;
  h.scfg->max_streams_uni = 6; // 18 > 16 slots
  h.reconfigure_server();
  REQUIRE(h.start());
  (void)h.run_until([&] { return h.server.state() != conn_state::idle; }, time::seconds(1));
  CHECK(h.server.state() == conn_state::idle);
  CHECK(h.ep->statistics().refused >= 1);
}

TEST_CASE("quic misbehaviour: a repeated NEW_CONNECTION_ID does not revive an ID we retired") {
  // Review P11Q-20: the server issues three spare IDs and no more; the client migrates
  // three times, retiring one each time. The server's NEW_CONNECTION_IDs again (an ACK
  // of theirs was lost, say) must not make a retired ID usable.
  established<> e({}, [](harness& h) {
    h.scfg->cid_budget = 3;
    h.reconfigure_server();
  });
  // The fixture recorded the handshake and the first exchange: the server's
  // NEW_CONNECTION_IDs are there.
  std::vector<frame> issued;
  auto ev = app_eavesdropper_for_server(e);
  for (const auto& [d, b] : e.h.log)
    if (d == dir::to_client)
      for (const auto& p : ev.open(b))
        for (const auto& f : p.frames())
          if (f.type == frame_type::new_connection_id)
            issued.push_back(f);
  REQUIRE(issued.size() >= 3);
  std::uint8_t local = 1;
  for (int i = 0; i < 3; ++i) {
    REQUIRE(e.h.client.migrate(local));
    REQUIRE(e.h.run_until([&] { return e.h.client.local_path() == local; }, time::seconds(5)));
    local = 1 - local;
  }
  REQUIRE(!e.h.client.migrate(local)); // no spare ID left
  // Forged packet numbers: the client's ACK of them must not reach the server.
  e.h.tap = [](dir, std::vector<std::byte>&) { return false; };
  const auto repeats = frames([&](writer& w) {
    for (const auto& f : issued)
      write_new_connection_id(w, f.sequence, f.retire_prior_to, f.cid.bytes(), f.reset_token);
  });
  packet_key k;
  REQUIRE(k.install(e.suite, e.h.stls.secret(level::application, true)));
  const auto received = e.h.client.statistics().packets_received;
  // To the socket the client now uses (the one it left is gone).
  e.h.inject(dir::to_client,
             seal_packet(k, packet_type::one_rtt, e.client_cid, {}, e.pn++, repeats, 0,
                         e.h.server.key_phase()),
             e.h.client.local_path());
  CHECK_EQ(e.h.client.statistics().packets_received, received + 1);
  CHECK(e.h.client.state() == conn_state::established);
  CHECK(!e.h.client.migrate(local));
}

// Review P11Q-30: rules whose mutations survived the earlier tests.

TEST_CASE("quic key update: the peer's update is followed; the old phase opens with the old key") {
  // RFC 9001 6.2 to 6.5, from the client's side, forged: phase 1 then a reordered phase-0
  // packet, then a second update before the server acknowledged the first.
  established<> e;
  packet_key k0, k1, k2;
  REQUIRE(k0.install(e.suite, e.h.ctls.secret(level::application, true)));
  REQUIRE(k0.next(k1));
  REQUIRE(k1.next(k2));
  const bool phase0 = e.h.client.key_phase();
  const auto ping = hex("01");
  const std::uint64_t p = e.pn;
  e.pn += 4;
  auto& st = e.h.server.statistics();
  const auto updates = st.key_updates, received = st.packets_received,
             failures = st.decrypt_failures;
  // Phase 1 at p + 1: the server follows (its next packets are in phase 1 too).
  e.h.inject(dir::to_server,
             seal_packet(k1, packet_type::one_rtt, e.server_cid, {}, p + 1, ping, 0, !phase0));
  CHECK_EQ(st.key_updates, updates + 1);
  CHECK_EQ(e.h.server.key_phase(), !phase0);
  // A phase-0 packet numbered below the first of phase 1 was reordered: it opens with
  // the previous key (6.5), and is not taken as another update.
  e.h.inject(dir::to_server,
             seal_packet(k0, packet_type::one_rtt, e.server_cid, {}, p, ping, 0, phase0));
  CHECK_EQ(st.packets_received, received + 2);
  CHECK_EQ(st.decrypt_failures, failures);
  CHECK(e.h.server.state() == conn_state::established);
  // Phase 2 (the bit flips back) before the server acknowledged anything in phase 1:
  // consecutive key updates are KEY_UPDATE_ERROR (6.2).
  e.h.inject(dir::to_server,
             seal_packet(k2, packet_type::one_rtt, e.server_cid, {}, p + 2, ping, 0, phase0));
  CHECK(e.server_failed(transport_error::key_update_error));
}

TEST_CASE("quic key update: a second update after our ACK of the first is accepted") {
  established<> e;
  packet_key k0, k1, k2;
  REQUIRE(k0.install(e.suite, e.h.ctls.secret(level::application, true)));
  REQUIRE(k0.next(k1));
  REQUIRE(k1.next(k2));
  const bool phase0 = e.h.client.key_phase();
  const auto ping = hex("01");
  const std::uint64_t p = e.pn;
  e.pn += 4;
  e.h.tap = [](dir, std::vector<std::byte>&) { return false; }; // forged numbers: keep them
  e.h.inject(dir::to_server,
             seal_packet(k1, packet_type::one_rtt, e.server_cid, {}, p, ping, 0, !phase0));
  // The server acknowledges it (an ACK leaves within max_ack_delay).
  (void)e.h.run_until([] { return false; }, time::milliseconds(100));
  e.h.inject(dir::to_server,
             seal_packet(k2, packet_type::one_rtt, e.server_cid, {}, p + 1, ping, 0, phase0));
  CHECK(e.h.server.state() == conn_state::established);
  CHECK_EQ(e.h.server.key_phase(), phase0);
}

TEST_CASE("quic misbehaviour: a coalesced packet with another DCID is dropped (12.2)") {
  harness h;
  h.record = true;
  int n = 0;
  h.tap = [&](dir d, std::vector<std::byte>&) { return d != dir::to_server || ++n == 1; };
  REQUIRE(h.start());
  REQUIRE(
      h.run_until([&] { return h.server.state() == conn_state::handshaking; }, time::seconds(1)));
  h.flush(); // the server's first flight: its SCID
  header ch, sh;
  REQUIRE(parse_header(h.log[0].second, 0, ch) == header_status::ok);
  bool found = false;
  for (const auto& [d, b] : h.log)
    if (d == dir::to_client && !found)
      found = parse_header(b, 0, sh) == header_status::ok;
  REQUIRE(found);
  const std::vector<std::byte> server_scid(sh.scid.begin(), sh.scid.end());
  packet_key read, write;
  initial_keys(h.client.original_dcid(), role::client, read, write);
  // Both IDs are the server's (the client's first DCID and the server's SCID): only the
  // first packet of the datagram counts.
  auto d = seal_packet(write, packet_type::initial, h.client.original_dcid(), ch.scid, 100,
                       hex("01"), 1200);
  const auto second =
      seal_packet(write, packet_type::initial, server_scid, ch.scid, 101, hex("01"), 0);
  d.insert(d.end(), second.begin(), second.end());
  const auto& st = h.server.statistics();
  const auto received = st.packets_received, wrong = st.wrong_cid;
  h.inject(dir::to_server, d);
  CHECK_EQ(st.packets_received, received + 1);
  CHECK_EQ(st.wrong_cid, wrong + 1);
  // The same packet first in its own datagram is taken.
  h.inject(dir::to_server,
           seal_packet(write, packet_type::initial, server_scid, ch.scid, 102, hex("01"), 1200));
  CHECK_EQ(st.packets_received, received + 2);
}

TEST_CASE("quic amplification: only authenticated datagrams earn the server credit (8.1)") {
  harness h;
  h.record = true;
  std::vector<std::byte> first;
  int client_packets = 0;
  h.tap = [&](dir d, std::vector<std::byte>& b) {
    if (d == dir::to_server && ++client_packets == 1)
      first = b;
    return d == dir::to_client || client_packets == 1;
  };
  h.stls = fake_tls({.side = role::server, .seed = 2, .padding = 3600});
  REQUIRE(h.start());
  REQUIRE(
      h.run_until([&] { return h.server.state() == conn_state::handshaking; }, time::seconds(1)));
  // Forged copies of the first datagram that do not authenticate (a changed tag byte).
  for (int i = 0; i < 4; ++i) {
    auto bad = first;
    bad[1199] ^= std::byte{1};
    h.inject(dir::to_server, bad);
  }
  CHECK(h.server.statistics().decrypt_failures >= 4);
  (void)h.run_until([] { return false; }, time::seconds(5));
  std::size_t server_sent = 0;
  for (const auto& [d, b] : h.log)
    if (d == dir::to_client)
      server_sent += b.size();
  CHECK(server_sent <= 3 * first.size());
  CHECK(!h.server.address_validated());
}
