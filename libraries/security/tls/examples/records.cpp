// Standalone example: derive traffic keys with the TLS 1.3 key schedule, seal an
// application_data record with padding, frame and open it, and build a KeyUpdate message.
#include <cstdio>
#include <string_view>
#include <vtr/tls/handshake.hpp>
#include <vtr/tls/key_schedule.hpp>
#include <vtr/tls/record.hpp>

int main() {
  using namespace vtr::tls;
  using suite = chacha20_poly1305_sha256;
  using H = suite::hash;
  // A full handshake without a PSK; the (EC)DHE secret and transcript hashes are stand-ins.
  const early_secret<H> early;
  const std::byte ecdhe[32] = {std::byte{1}};
  const auto hs = early.handshake(ecdhe);
  const auto transcript_hash = H::hash(std::as_bytes(std::span("ClientHello...ServerHello", 25)));
  const auto c_hs = hs.client_handshake_traffic_secret(transcript_hash);

  record_protection<suite> client(c_hs.view()), server(c_hs.view());
  constexpr std::string_view text = "hello, record layer";
  std::byte rec[record_protection<suite>::sealed_size(text.size(), 8)];
  const auto n = client.seal(content_type::application_data,
                             std::as_bytes(std::span(text.data(), text.size())), 8, rec);
  if (!n)
    return 1;
  const auto f = frame_record(rec);
  if (!f || f->size != *n)
    return 1;
  receive_rules rules;
  const auto r = server.open(std::span(rec, f->size), rules);
  if (!r)
    return 1;
  std::printf("record of %zu bytes carried %zu bytes: %.*s\n", *n, r->content.size(),
              static_cast<int>(r->content.size()),
              reinterpret_cast<const char*>(r->content.data()));
  std::byte msg[8];
  writer w(msg);
  write_key_update(w, key_update_request::update_requested);
  std::printf("KeyUpdate message: %zu bytes, ok %d\n", w.size(), w.ok() ? 1 : 0);
  return w.ok() ? 0 : 1;
}
