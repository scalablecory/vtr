// Packet protection against RFC 9001 Appendix A, byte for byte: the Initial secrets and
// keys (A.1), the client's and the server's Initial packets both ways (A.2, A.3), the Retry
// integrity tag (A.4), the ChaCha20-Poly1305 short header packet and the key update secret
// (A.5); then the AES-256 suite, header protection's bounds and tampering.
#include <array>
#include <vector>
#include <vtr/crypto/sha2.hpp>
#include <vtr/quic/packet.hpp>
#include <vtr/quic/protection.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/tls/key_schedule.hpp>

#include "rfc9001_vectors.hpp"
#include "util.hpp"

using namespace vtr;
using namespace vtr::quic;
using namespace quic_test;
namespace v = quic_test::rfc9001;

namespace {

// The key, IV and hp key a secret gives (RFC 9001 5.1), through the same labels.
void check_keys(cipher_suite s, std::span<const std::byte> secret, const char* key,
                const char* iv, const char* hp) {
  std::array<std::byte, 32> k{}, h{};
  std::array<std::byte, 12> i{};
  const std::size_t ks = s == cipher_suite::aes128_gcm_sha256 ? 16 : 32;
  REQUIRE(expand_label(s, secret, "quic key", std::span(k.data(), ks)));
  REQUIRE(expand_label(s, secret, "quic iv", i));
  REQUIRE(expand_label(s, secret, "quic hp", std::span(h.data(), ks)));
  CHECK_EQ(to_hex(std::span(k.data(), ks)), std::string(key));
  CHECK_EQ(to_hex(i), std::string(iv));
  CHECK_EQ(to_hex(std::span(h.data(), ks)), std::string(hp));
}

std::vector<std::byte> client_payload() {
  auto p = hex(v::client_crypto_frame);
  p.resize(1162, std::byte{0}); // PADDING frames
  return p;
}

} // namespace

TEST_CASE("rfc9001 A.1: Initial secrets, keys, IVs and hp keys byte for byte") {
  const auto dcid = hex(v::dcid);
  const std::byte salt[] = {std::byte{0x38}, std::byte{0x76}, std::byte{0x2c}, std::byte{0xf7},
                            std::byte{0xf5}, std::byte{0x59}, std::byte{0x34}, std::byte{0xb3},
                            std::byte{0x4d}, std::byte{0x17}, std::byte{0x9a}, std::byte{0xe6},
                            std::byte{0xa4}, std::byte{0xc8}, std::byte{0x0c}, std::byte{0xad},
                            std::byte{0xcc}, std::byte{0xbb}, std::byte{0x7f}, std::byte{0x0a}};
  CHECK_EQ(to_hex(crypto::hkdf_extract<crypto::sha256>(salt, dcid)),
           std::string(v::initial_secret));
  std::array<std::byte, 32> c{}, s{};
  initial_secrets(dcid, c, s);
  CHECK_EQ(to_hex(c), std::string(v::client_initial_secret));
  CHECK_EQ(to_hex(s), std::string(v::server_initial_secret));
  check_keys(cipher_suite::aes128_gcm_sha256, c, v::client_key, v::client_iv, v::client_hp);
  check_keys(cipher_suite::aes128_gcm_sha256, s, v::server_key, v::server_iv, v::server_hp);
  packet_key read, write;
  initial_keys(dcid, role::client, read, write);
  CHECK_EQ(to_hex(write.iv()), std::string(v::client_iv));
  CHECK_EQ(to_hex(read.iv()), std::string(v::server_iv));
}

TEST_CASE("rfc9001 A.2: the client Initial is protected byte for byte, and opens again") {
  packet_key read, write;
  initial_keys(hex(v::dcid), role::client, read, write);
  auto header = hex(v::client_header);
  const auto payload = client_payload();
  std::vector<std::byte> pkt(header.size() + payload.size() + 16);
  std::copy(header.begin(), header.end(), pkt.begin());
  std::copy(payload.begin(), payload.end(), pkt.begin() + header.size());
  const std::span<std::byte> body(pkt.data() + header.size(), payload.size() + 16);
  REQUIRE(write.seal(2, header, body.first(payload.size()), body));
  CHECK_EQ(to_hex(std::span(pkt.data() + 22, 16)), std::string(v::client_sample));
  const auto m = write.mask(std::span<const std::byte, 16>(pkt.data() + 22, 16));
  CHECK_EQ(to_hex(m), std::string(v::client_mask));
  REQUIRE(protect_header(write, pkt, 18, 4));
  CHECK_EQ(to_hex(pkt), std::string(v::client_packet));

  // The server's side: remove header protection, then open.
  packet_key sread, swrite;
  initial_keys(hex(v::dcid), role::server, sread, swrite);
  auto in = hex(v::client_packet);
  quic::header h;
  REQUIRE(parse_header(in, 0, h) == header_status::ok);
  CHECK(h.type == packet_type::initial);
  CHECK_EQ(h.pn_offset, 18u);
  CHECK_EQ(h.length, in.size());
  CHECK_EQ(unprotect_header(sread, in, h.pn_offset), 4u);
  CHECK_EQ(to_hex(std::span(in.data(), 22)), std::string(v::client_header));
  const std::span<std::byte> sealed(in.data() + 22, in.size() - 22);
  REQUIRE(sread.open(2, std::span(in.data(), 22), sealed, sealed.first(sealed.size() - 16)));
  CHECK(same(sealed.first(1162), payload));
}

TEST_CASE("rfc9001 A.3: the server Initial is protected byte for byte, and opens again") {
  packet_key read, write;
  initial_keys(hex(v::dcid), role::server, read, write);
  const auto header = hex(v::server_header);
  const auto payload = hex(v::server_payload);
  std::vector<std::byte> pkt(header.size() + payload.size() + 16);
  std::copy(header.begin(), header.end(), pkt.begin());
  std::copy(payload.begin(), payload.end(), pkt.begin() + header.size());
  const std::span<std::byte> body(pkt.data() + header.size(), payload.size() + 16);
  REQUIRE(write.seal(1, header, body.first(payload.size()), body));
  // The packet number is 2 bytes long, so the sample starts at its third protected byte.
  CHECK_EQ(to_hex(std::span(pkt.data() + 18 + 4, 16)), std::string(v::server_sample));
  CHECK_EQ(to_hex(write.mask(std::span<const std::byte, 16>(pkt.data() + 22, 16))),
           std::string(v::server_mask));
  REQUIRE(protect_header(write, pkt, 18, 2));
  CHECK_EQ(to_hex(pkt), std::string(v::server_packet));

  packet_key cread, cwrite;
  initial_keys(hex(v::dcid), role::client, cread, cwrite);
  auto in = hex(v::server_packet);
  quic::header h;
  REQUIRE(parse_header(in, 0, h) == header_status::ok);
  CHECK_EQ(unprotect_header(cread, in, h.pn_offset), 2u);
  CHECK_EQ(to_hex(std::span(in.data(), 20)), std::string(v::server_header));
  const std::span<std::byte> sealed(in.data() + 20, in.size() - 20);
  REQUIRE(cread.open(1, std::span(in.data(), 20), sealed, sealed.first(sealed.size() - 16)));
  CHECK(same(sealed.first(payload.size()), payload));
}

TEST_CASE("rfc9001 A.4: the Retry integrity tag byte for byte; a changed byte fails it") {
  const auto retry = hex(v::retry_packet);
  const auto dcid = hex(v::dcid);
  CHECK(verify_retry(retry, dcid));
  // Built from its fields, the packet is the same (unused bits 0xf of the first byte).
  header h;
  REQUIRE(parse_header(retry, 0, h) == header_status::ok);
  CHECK(h.type == packet_type::retry);
  CHECK_EQ(std::string(reinterpret_cast<const char*>(h.token.data()), h.token.size()),
           std::string("token"));
  std::array<std::byte, 128> out{};
  const std::size_t n = write_retry(out, h.dcid, h.scid, dcid, h.token, 0x0f);
  CHECK_EQ(to_hex(std::span(out.data(), n)), std::string(v::retry_packet));
  auto bad = retry;
  bad[10] ^= std::byte{1};
  CHECK(!verify_retry(bad, dcid));
  auto other = dcid;
  other[0] ^= std::byte{1};
  CHECK(!verify_retry(retry, other)); // the tag binds the original DCID
}

TEST_CASE("rfc9001 A.5: the ChaCha20-Poly1305 short header packet and the key update secret") {
  const auto secret = hex(v::chacha_secret);
  check_keys(cipher_suite::chacha20_poly1305_sha256, secret, v::chacha_key, v::chacha_iv,
             v::chacha_hp);
  std::array<std::byte, 32> ku{};
  REQUIRE(expand_label(cipher_suite::chacha20_poly1305_sha256, secret, "quic ku", ku));
  CHECK_EQ(to_hex(ku), std::string(v::chacha_ku));

  packet_key k;
  REQUIRE(k.install(cipher_suite::chacha20_poly1305_sha256, secret));
  CHECK_EQ(to_hex(k.nonce(v::chacha_pn)), std::string(v::chacha_nonce));
  const auto header = hex(v::chacha_header);
  std::vector<std::byte> pkt(header.begin(), header.end());
  pkt.push_back(std::byte{0x01}); // PING
  pkt.resize(pkt.size() + 16);
  const std::span<std::byte> body(pkt.data() + 4, 17);
  REQUIRE(k.seal(v::chacha_pn, header, body.first(1), body));
  CHECK_EQ(to_hex(body), std::string(v::chacha_ciphertext));
  // The 3-byte packet number: the sample starts one byte after it.
  CHECK_EQ(to_hex(std::span(pkt.data() + 1 + 4, 16)), std::string(v::chacha_sample));
  CHECK_EQ(to_hex(k.mask(std::span<const std::byte, 16>(pkt.data() + 5, 16))),
           std::string(v::chacha_mask));
  REQUIRE(protect_header(k, pkt, 1, 3));
  CHECK_EQ(to_hex(pkt), std::string(v::chacha_packet));
  // And back.
  auto in = hex(v::chacha_packet);
  CHECK_EQ(unprotect_header(k, in, 1), 3u);
  CHECK_EQ(to_hex(std::span(in.data(), 4)), std::string(v::chacha_header));
  CHECK_EQ(decode_packet_number(654360563, 0xbff4, 3), std::uint64_t{v::chacha_pn});
  const std::span<std::byte> sealed(in.data() + 4, 17);
  REQUIRE(k.open(v::chacha_pn, std::span(in.data(), 4), sealed, sealed.first(1)));
  CHECK(sealed[0] == std::byte{0x01});

  // The next key phase derives from "quic ku" and keeps the hp key (RFC 9001 6.1).
  packet_key next;
  REQUIRE(k.next(next));
  CHECK_EQ(to_hex(next.secret()), std::string(v::chacha_ku));
  packet_key direct;
  REQUIRE(direct.install(cipher_suite::chacha20_poly1305_sha256, ku));
  CHECK_EQ(to_hex(next.iv()), to_hex(direct.iv()));
  const auto sample = hex(v::chacha_sample);
  CHECK_EQ(to_hex(next.mask(std::span<const std::byte, 16>(sample.data(), 16))),
           std::string(v::chacha_mask));
}

TEST_CASE("quic protection: AES-256-GCM seals and opens; a changed byte or header fails") {
  std::array<std::byte, 48> secret{};
  for (std::size_t i = 0; i < secret.size(); ++i)
    secret[i] = static_cast<std::byte>(i * 7 + 1);
  packet_key k;
  CHECK(!k.install(cipher_suite::aes256_gcm_sha384, std::span(secret.data(), 32))); // length
  REQUIRE(k.install(cipher_suite::aes256_gcm_sha384, secret));
  CHECK(k.suite() == cipher_suite::aes256_gcm_sha384);
  const std::array<std::byte, 3> header{std::byte{0x40}, std::byte{1}, std::byte{2}};
  std::array<std::byte, 40> buf{};
  for (std::size_t i = 0; i < 24; ++i)
    buf[i] = static_cast<std::byte>(i);
  REQUIRE(k.seal(9, header, std::span(buf.data(), 24), buf));
  auto copy = buf;
  std::array<std::byte, 24> out{};
  CHECK(k.open(9, header, buf, out));
  CHECK_EQ(static_cast<int>(out[23]), 23);
  copy[5] ^= std::byte{1};
  CHECK(!k.open(9, header, copy, out));
  CHECK(!k.open(10, header, buf, out)); // another packet number is another nonce
  auto h2 = header;
  h2[0] = std::byte{0x44};
  CHECK(!k.open(9, h2, buf, out)); // the header is authenticated
  packet_key n;
  REQUIRE(k.next(n));
  CHECK(!n.open(9, header, buf, out)); // the next phase is another key
  packet_key empty;
  CHECK(!empty.valid());
  CHECK(!empty.seal(0, header, {}, std::span(buf.data(), 16)));
  CHECK(!empty.next(n));
}

TEST_CASE("quic protection: header protection needs a full sample after the packet number") {
  packet_key k;
  std::array<std::byte, 32> secret{};
  REQUIRE(k.install(cipher_suite::aes128_gcm_sha256, secret));
  std::array<std::byte, 24> pkt{};
  pkt[0] = std::byte{0x40};
  // pn at 1: the sample needs bytes 5..21.
  CHECK(protect_header(k, pkt, 1, 1));
  CHECK(unprotect_header(k, std::span(pkt.data(), 21), 1) != 0u); // exactly enough
  CHECK_EQ(unprotect_header(k, std::span(pkt.data(), 20), 1), 0u);
  CHECK(!protect_header(k, std::span(pkt.data(), 20), 1, 1));
  // A long header masks the low 4 bits of the first byte, a short one 5.
  std::array<std::byte, 5> mask{std::byte{0xff}, std::byte{0}, std::byte{0}, std::byte{0},
                                std::byte{0}};
  std::array<std::byte, 8> lng{std::byte{0xc0}}, shrt{std::byte{0x40}};
  apply_header_mask(lng, 1, 1, mask);
  apply_header_mask(shrt, 1, 1, mask);
  CHECK_EQ(static_cast<int>(lng[0]), 0xcf);
  CHECK_EQ(static_cast<int>(shrt[0]), 0x5f);
}

TEST_CASE("quic protection: the AEAD limits are RFC 9001 6.6's") {
  CHECK_EQ(limits_of(cipher_suite::aes128_gcm_sha256).confidentiality, std::uint64_t{1} << 23);
  CHECK_EQ(limits_of(cipher_suite::aes256_gcm_sha384).integrity, std::uint64_t{1} << 52);
  CHECK_EQ(limits_of(cipher_suite::chacha20_poly1305_sha256).integrity, std::uint64_t{1} << 36);
}
