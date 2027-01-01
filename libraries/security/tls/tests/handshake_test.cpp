// The handshake message codec: RFC 8448's messages parsed and serialized back byte for
// byte (each extension in scope decoded and encoded again by its typed functions), every
// length field at 0, 1, its maximum and maximum + 1, the RFC 8446 4.2 rules (duplicates,
// contexts, pre_shared_key last), and reassembly across and within records.
#include "vectors.hpp"
#include <algorithm>
#include <cstring>
#include <string>
#include <vector>
#include <vtr/testing/testing.hpp>
#include <vtr/tls/handshake.hpp>

using namespace vtr;
using namespace vtr::tls;
using namespace vtr::tls::testing;

namespace {

using bytes = std::vector<std::byte>;

// A byte-string builder for hand-made messages (independent of the library's writer).
struct B {
  bytes v;
  B& u8(unsigned x) {
    v.push_back(static_cast<std::byte>(x));
    return *this;
  }
  B& u16(unsigned x) { return u8(x >> 8).u8(x); }
  B& u24(unsigned x) { return u8(x >> 16).u8(x >> 8).u8(x); }
  B& u32(unsigned x) { return u16(x >> 16).u16(x); }
  B& fill(std::size_t n, unsigned x = 0x61) {
    v.insert(v.end(), n, static_cast<std::byte>(x));
    return *this;
  }
  B& add(const bytes& b) {
    v.insert(v.end(), b.begin(), b.end());
    return *this;
  }
  B& vec(std::size_t prefix, const bytes& b) {
    for (std::size_t i = prefix; i-- > 0;)
      u8(static_cast<unsigned>(b.size() >> (8 * i)));
    return add(b);
  }
};
bytes vec(std::size_t prefix, const bytes& b) { return B{}.vec(prefix, b).v; }
bytes fillb(std::size_t n, unsigned x = 0x61) { return B{}.fill(n, x).v; }
bytes xt(unsigned type, const bytes& data) { return B{}.u16(type).vec(2, data).v; }
bytes cat(std::initializer_list<bytes> parts) {
  bytes out;
  for (const auto& p : parts)
    out.insert(out.end(), p.begin(), p.end());
  return out;
}

std::vector<std::uint16_t> to_vec(u16_list l) {
  std::vector<std::uint16_t> v;
  for (std::size_t i = 0; i < l.size(); ++i)
    v.push_back(l[i]);
  return v;
}

// Re-encodes one parsed extension with the typed decoder and encoder for it; true when
// the type is one the library handles (the raw bytes are written otherwise).
bool reencode(const extension& e, ext_context where, writer& w) {
  const bool ch = where == ext_context::client_hello;
  switch (e.type) {
  case ext::server_name:
    if (ch) {
      write_server_name(w, *parse_server_name(e.data));
    } else {
      REQUIRE(parse_empty(e.data).has_value());
      write_empty_extension(w, ext::server_name);
    }
    return true;
  case ext::supported_groups:
    write_supported_groups(w, to_vec(*parse_supported_groups(e.data)));
    return true;
  case ext::signature_algorithms:
  case ext::signature_algorithms_cert:
    write_signature_algorithms(w, e.type, to_vec(*parse_signature_algorithms(e.data)));
    return true;
  case ext::alpn:
    if (ch) {
      std::vector<std::string_view> names;
      auto it = parse_alpn(e.data)->names();
      while (auto n = it.next())
        names.push_back(*n);
      write_alpn(w, names);
    } else {
      const std::string_view one[1] = {*parse_alpn_selected(e.data)};
      write_alpn(w, one);
    }
    return true;
  case ext::pre_shared_key:
    if (ch) {
      const auto p = parse_pre_shared_key_client(e.data);
      REQUIRE(p.has_value());
      std::vector<psk_identity> ids;
      std::vector<std::span<const std::byte>> bs;
      for (std::size_t i = 0; i < p->count; ++i) {
        ids.push_back(p->identity(i));
        bs.push_back(p->binder(i));
      }
      write_pre_shared_key_client(w, ids, bs);
    } else {
      write_pre_shared_key_server(w, *parse_pre_shared_key_server(e.data));
    }
    return true;
  case ext::early_data:
    if (where == ext_context::new_session_ticket)
      write_early_data_ticket(w, *parse_early_data_ticket(e.data));
    else {
      REQUIRE(parse_empty(e.data).has_value());
      write_empty_extension(w, ext::early_data);
    }
    return true;
  case ext::supported_versions:
    if (ch)
      write_supported_versions_list(w, to_vec(*parse_supported_versions_list(e.data)));
    else
      write_selected_version(w, *parse_selected_version(e.data));
    return true;
  case ext::cookie:
    write_cookie(w, *parse_cookie(e.data));
    return true;
  case ext::psk_key_exchange_modes:
    write_psk_key_exchange_modes(w, *parse_psk_key_exchange_modes(e.data));
    return true;
  case ext::key_share:
    if (ch) {
      key_share_list l;
      REQUIRE(parse_key_share_client(e.data, l).has_value());
      write_key_share_client(w, std::span(l.entries, l.count));
    } else if (where == ext_context::hello_retry_request) {
      write_key_share_hrr(w, *parse_key_share_hrr(e.data));
    } else {
      write_key_share_server(w, *parse_key_share_server(e.data));
    }
    return true;
  default:
    w.u16(e.type);
    w.vector(2, e.data, 0, 0xffff);
    return false;
  }
}

// Each extension of `list`, re-encoded, equals its raw form. Returns how many were typed.
int check_extensions(const extension_list& list, ext_context where) {
  int typed = 0;
  for (const auto& e : list.all()) {
    bytes out(e.data.size() + 64);
    writer w(out);
    typed += reencode(e, where, w) ? 1 : 0;
    REQUIRE(w.ok());
    CHECK(to_hex(w.written()) == to_hex(xt(e.type, bytes(e.data.begin(), e.data.end()))));
  }
  return typed;
}

struct counts {
  int messages = 0, typed_extensions = 0;
};

// Parses `m` (a whole message), checks its extensions and writes it back.
void round_trip(const bytes& m, counts& n) {
  const auto hdr = parse_handshake_header(m);
  REQUIRE(hdr.has_value());
  REQUIRE(hdr->length + 4 == m.size());
  const auto body = std::span(m).subspan(4);
  bytes out(m.size() + 16);
  writer w(out);
  switch (hdr->type) {
  case handshake_type::client_hello: {
    client_hello ch;
    REQUIRE(parse_client_hello(body, ch).has_value());
    n.typed_extensions += check_extensions(ch.extensions, ext_context::client_hello);
    write_client_hello(w, ch);
    break;
  }
  case handshake_type::server_hello: {
    server_hello sh;
    REQUIRE(parse_server_hello(body, sh).has_value());
    n.typed_extensions +=
        check_extensions(sh.extensions, sh.hello_retry_request ? ext_context::hello_retry_request
                                                               : ext_context::server_hello);
    write_server_hello(w, sh);
    break;
  }
  case handshake_type::encrypted_extensions: {
    encrypted_extensions ee;
    REQUIRE(parse_encrypted_extensions(body, ee).has_value());
    n.typed_extensions += check_extensions(ee.extensions, ext_context::encrypted_extensions);
    write_encrypted_extensions(w, ee);
    break;
  }
  case handshake_type::certificate: {
    const auto c = parse_certificate(body);
    REQUIRE(c.has_value());
    std::vector<certificate_entry> entries;
    auto it = c->entries();
    while (auto e = it.next())
      entries.push_back(*e);
    CHECK(!entries.empty());
    write_certificate(w, c->request_context, entries);
    break;
  }
  case handshake_type::certificate_verify: {
    const auto cv = parse_certificate_verify(body);
    REQUIRE(cv.has_value());
    write_certificate_verify(w, *cv);
    break;
  }
  case handshake_type::finished: {
    const auto f = parse_finished(body, 32);
    REQUIRE(f.has_value());
    write_finished(w, f->verify_data);
    break;
  }
  case handshake_type::new_session_ticket: {
    new_session_ticket t;
    REQUIRE(parse_new_session_ticket(body, t).has_value());
    n.typed_extensions += check_extensions(t.extensions, ext_context::new_session_ticket);
    write_new_session_ticket(w, t);
    break;
  }
  case handshake_type::end_of_early_data:
    REQUIRE(parse_end_of_early_data(body).has_value());
    write_end_of_early_data(w);
    break;
  default:
    return; // CertificateRequest (client certificates are not in scope)
  }
  REQUIRE(w.ok());
  CHECK_EQ(to_hex(w.written()), to_hex(m));
  ++n.messages;
}

const std::vector<step>& trace() {
  static const auto steps = read_steps("rfc8448.txt");
  return steps;
}

bytes message(const std::string& section, const std::string& step_text, int nth = 0) {
  for (const auto& s : trace())
    if (s.section == section && s.contains(step_text) && nth-- == 0)
      for (const auto& [k, v] : s.fields)
        return hex(v);
  return {};
}

} // namespace

TEST_CASE("rfc 8448 messages parse and serialize back to the same bytes") {
  REQUIRE(trace().size() > 200);
  counts n;
  for (const auto& s : trace()) {
    if (!s.contains("handshake message") || s.fields.empty())
      continue;
    auto m = hex(s.fields.begin()->second);
    const auto hdr = parse_handshake_header(m);
    REQUIRE(hdr.has_value());
    if (hdr->length + 4 != m.size())
      continue; // the resumed ClientHello without binders; the whole one is below
    round_trip(m, n);
  }
  // The resumed ClientHello with its pre_shared_key, from its record.
  for (const auto& s : trace())
    if (s.section == "resumed" && s.text == "client send handshake record" &&
        s["payload"].rfind("01", 0) == 0)
      round_trip(hex(s["payload"]), n);
  // 6 ClientHellos + 1 whole resumed one, 6 ServerHellos, 5 EncryptedExtensions,
  // 5 Certificates, 5 CertificateVerifies, 10 Finished, 1 ticket, 1 EndOfEarlyData.
  CHECK_EQ(n.messages, 39);
  CHECK(n.typed_extensions >= 60);
}

TEST_CASE("rfc 8448 simple ClientHello and ServerHello fields") {
  const auto chm = message("simple", "construct a ClientHello");
  client_hello ch;
  REQUIRE(parse_client_hello(std::span(chm).subspan(4), ch).has_value());
  CHECK_EQ(ch.legacy_version, 0x0303);
  CHECK(ch.legacy_session_id.empty());
  CHECK_EQ(ch.cipher_suites.size(), 3u);
  CHECK_EQ(ch.cipher_suites[0], 0x1301);
  CHECK_EQ(ch.cipher_suites[1], 0x1303);
  CHECK(ch.has_extensions);
  CHECK_EQ(*parse_server_name(ch.extensions.find(ext::server_name)->data), "server");
  CHECK(parse_supported_versions_list(ch.extensions.find(ext::supported_versions)->data)
            ->contains(tls13));
  key_share_list shares;
  REQUIRE(parse_key_share_client(ch.extensions.find(ext::key_share)->data, shares).has_value());
  REQUIRE(shares.count == 1);
  CHECK_EQ(shares.entries[0].group, 0x001d);
  CHECK_EQ(to_hex(shares.entries[0].key_exchange),
           "99381de560e4bd43d23d8e435a7dbafeb3c06e51c13cae4d5413691e529aaf2c");
  const auto shm = message("simple", "construct a ServerHello");
  server_hello sh;
  REQUIRE(parse_server_hello(std::span(shm).subspan(4), sh).has_value());
  CHECK(!sh.hello_retry_request);
  CHECK_EQ(sh.cipher_suite, 0x1301);
  CHECK_EQ(*parse_selected_version(sh.extensions.find(ext::supported_versions)->data), tls13);
  const auto ks = parse_key_share_server(sh.extensions.find(ext::key_share)->data);
  REQUIRE(ks.has_value());
  CHECK_EQ(to_hex(ks->key_exchange),
           "c9828876112095fe66762bdbf7c672e156d6cc253b833df1dd69b1b04e751f0f");
  const auto nstm = message("simple", "construct a NewSessionTicket");
  new_session_ticket t;
  REQUIRE(parse_new_session_ticket(std::span(nstm).subspan(4), t).has_value());
  CHECK_EQ(t.ticket_lifetime, 30u);
  CHECK_EQ(to_hex(t.ticket_nonce), "0000");
  CHECK_EQ(*parse_early_data_ticket(t.extensions.find(ext::early_data)->data), 1024u);
}

TEST_CASE("rfc 8448 hello retry request is recognized and carries group and cookie") {
  const auto m = message("hrr", "construct a ServerHello", 0);
  server_hello sh;
  REQUIRE(parse_server_hello(std::span(m).subspan(4), sh).has_value());
  CHECK(sh.hello_retry_request);
  CHECK_EQ(*parse_key_share_hrr(sh.extensions.find(ext::key_share)->data), 0x0017);
  REQUIRE(sh.extensions.find(ext::cookie) != nullptr);
  CHECK(parse_cookie(sh.extensions.find(ext::cookie)->data)->size() > 0);
  const auto second = message("hrr", "construct a ServerHello", 1);
  server_hello sh2;
  REQUIRE(parse_server_hello(std::span(second).subspan(4), sh2).has_value());
  CHECK(!sh2.hello_retry_request);
  // A random that differs from the HelloRetryRequest value in its first or last byte is
  // a ServerHello, where the HRR's cookie is not allowed.
  for (std::size_t at : {std::size_t{0}, std::size_t{31}}) {
    auto near = m;
    near[4 + 2 + at] ^= std::byte{1};
    server_hello sh3;
    CHECK(parse_server_hello(std::span(near).subspan(4), sh3).error() == alert::illegal_parameter);
  }
  // An HRR may not carry a ServerHello-only extension (pre_shared_key).
  bytes body =
      cat({B{}.u16(0x0303).v, bytes(hello_retry_request_random, hello_retry_request_random + 32),
           vec(1, {}), B{}.u16(0x1301).u8(0).v,
           vec(2, cat({xt(ext::supported_versions, B{}.u16(tls13).v),
                       xt(ext::pre_shared_key, B{}.u16(0).v)}))});
  server_hello bad;
  CHECK(parse_server_hello(body, bad).error() == alert::illegal_parameter);
}

TEST_CASE("rfc 8448 resumed ClientHello: psk identity, binder and truncation point") {
  bytes m;
  for (const auto& s : trace())
    if (s.section == "resumed" && s.text == "client send handshake record" &&
        s["payload"].rfind("01", 0) == 0)
      m = hex(s["payload"]);
  REQUIRE(m.size() == 512);
  client_hello ch;
  REQUIRE(parse_client_hello(std::span(m).subspan(4), ch).has_value());
  const auto* last = &ch.extensions.entries[ch.extensions.count - 1];
  CHECK_EQ(last->type, ext::pre_shared_key);
  const auto p = parse_pre_shared_key_client(last->data);
  REQUIRE(p.has_value());
  CHECK_EQ(p->count, 1u);
  CHECK_EQ(p->binder(0).size(), 32u);
  CHECK_EQ(p->identity(0).identity.size(), 178u);
  // The binder transcript: the message without the binders list (RFC 8448's prefix).
  CHECK_EQ(m.size() - p->binders_wire_size(), 477u);
  CHECK_EQ(to_hex(std::span(m).first(477)), to_hex(message("resumed", "construct a ClientHello")));
  CHECK_EQ(to_hex(p->binder(0)),
           "3add4fb2d8fdf822a0ca3cf7678ef5e88dae990141c5924d57bb6fa31b9e5f9d");
}

// --- 4.2 rules ---------------------------------------------------------------------------

namespace {
// A ClientHello body around an extension block's contents.
bytes hello(const bytes& extensions, std::size_t session = 0,
            const bytes& suites = {std::byte{0x13}, std::byte{0x01}}) {
  return cat({B{}.u16(0x0303).fill(32, 7).v, vec(1, fillb(session)), vec(2, suites),
              vec(1, {std::byte{0}}), vec(2, extensions)});
}
// 9 bytes: over the ClientHello's 8-byte minimum for the extensions block.
bytes versions() { return xt(ext::supported_versions, vec(1, B{}.u16(tls13).u16(tls12).v)); }
alert ch_error(const bytes& body) {
  client_hello ch;
  const auto r = parse_client_hello(body, ch);
  return r ? alert::close_notify : r.error();
}
} // namespace

TEST_CASE("extension_types holds max_extensions types of any value and refuses one more, "
          "unchanged") {
  extension_types set;
  for (std::size_t i = 0; i < max_extensions; ++i) // 0, 2049, ..., 63519: past any mask
    CHECK(set.add(static_cast<std::uint16_t>(i * 2049)));
  CHECK(set.contains(0));
  CHECK(set.contains(2049));
  CHECK(set.contains(static_cast<std::uint16_t>((max_extensions - 1) * 2049)));
  CHECK(!set.add(0xff01));
  CHECK_EQ(std::size_t{set.count}, max_extensions);
  CHECK(!set.contains(0xff01));
  CHECK(!set.contains(1));
}

TEST_CASE("duplicate extensions are refused with illegal_parameter") {
  CHECK(ch_error(hello(versions())) == alert::close_notify);
  CHECK(ch_error(hello(cat({versions(), versions()}))) == alert::illegal_parameter);
  // Unknown types too, while they are kept (below).
  CHECK(ch_error(hello(cat({versions(), xt(0xfafa, {}), xt(0xfafa, {})}))) ==
        alert::illegal_parameter);
  encrypted_extensions ee;
  const auto block = cat({xt(ext::server_name, {}), xt(ext::server_name, {})});
  CHECK(parse_encrypted_extensions(vec(2, block), ee).error() == alert::illegal_parameter);
  CHECK(parse_encrypted_extensions(vec(2, cat({xt(0xfafa, {}), xt(0xfafa, {})})), ee).error() ==
        alert::illegal_parameter);
}

TEST_CASE("a recognized extension outside its messages is refused") {
  encrypted_extensions ee;
  CHECK(parse_encrypted_extensions(vec(2, xt(ext::key_share, B{}.u16(29).vec(2, fillb(32)).v)), ee)
            .error() == alert::illegal_parameter);
  CHECK(parse_encrypted_extensions(vec(2, xt(ext::supported_versions, B{}.u16(tls13).v)), ee)
            .error() == alert::illegal_parameter);
  CHECK(
      parse_encrypted_extensions(vec(2, xt(ext::alpn, vec(2, vec(1, fillb(2))))), ee).has_value());
  CHECK(parse_encrypted_extensions(vec(2, xt(0x1234, fillb(3))), ee).has_value()); // unknown
  // psk_key_exchange_modes only in a ClientHello; cookie not in a ServerHello.
  server_hello sh;
  const auto sh_body = [](const bytes& exts) {
    return cat({B{}.u16(0x0303).fill(32, 1).v, vec(1, {}), B{}.u16(0x1301).u8(0).v, vec(2, exts)});
  };
  CHECK(parse_server_hello(sh_body(cat({versions(), xt(ext::cookie, vec(2, fillb(1)))})), sh)
            .error() == alert::illegal_parameter);
  CHECK(parse_server_hello(sh_body(cat({B{}.u16(ext::supported_versions).vec(2, B{}.u16(tls13).v).v,
                                        xt(ext::psk_key_exchange_modes, vec(1, fillb(1, 1)))})),
                           sh)
            .error() == alert::illegal_parameter);
  new_session_ticket t;
  const auto nst =
      cat({B{}.u32(1).u32(2).v, vec(1, {}), vec(2, fillb(1)), vec(2, xt(ext::server_name, {}))});
  CHECK(parse_new_session_ticket(nst, t).error() == alert::illegal_parameter);
}

TEST_CASE("pre_shared_key must be the last ClientHello extension") {
  const auto psk =
      xt(ext::pre_shared_key,
         cat({vec(2, cat({vec(2, fillb(1)), B{}.u32(0).v})), vec(2, vec(1, fillb(32)))}));
  CHECK(ch_error(hello(cat({versions(), psk}))) == alert::close_notify);
  CHECK(ch_error(hello(cat({psk, versions()}))) == alert::illegal_parameter);
  // An unknown extension after it, too (it is not kept, but it is seen).
  CHECK(ch_error(hello(cat({versions(), psk, xt(0xfafa, {})}))) == alert::illegal_parameter);
}

TEST_CASE("extension count: a ClientHello's unknown ones are not counted; 33 elsewhere refused") {
  // tlsfuzzer's test-tls13-large-number-of-extensions: thousands of unassigned types in a
  // ClientHello are ignored (RFC 8446 9.3): the first are kept, the rest dropped, and a
  // recognized type after them is still kept.
  bytes block = versions();
  for (unsigned i = 0; i < 4000; ++i)
    block = cat({block, xt(0x7000 + i, {})});
  const bytes sni = xt(ext::server_name, vec(2, cat({B{}.u8(0).v, vec(2, fillb(3))})));
  client_hello ch;
  REQUIRE(parse_client_hello(hello(cat({block, sni})), ch).has_value());
  CHECK(ch.extensions.count < max_extensions);
  CHECK(ch.extensions.find(ext::supported_versions) != nullptr);
  CHECK(ch.extensions.find(ext::server_name) != nullptr);
  CHECK(ch.extensions.find(0x7000) != nullptr);
  CHECK(ch.extensions.find(0x7000 + 3999) == nullptr);
  // A repeat among the dropped ones is not looked for.
  CHECK(ch_error(hello(cat({block, xt(0x7000 + 3999, {})}))) == alert::close_notify);
  // A response keeps every extension (the client checks each was offered): 32 at most.
  bytes ee_block;
  for (unsigned i = 0; i < max_extensions; ++i)
    ee_block = cat({ee_block, xt(0x7000 + i, {})});
  encrypted_extensions ee;
  CHECK(parse_encrypted_extensions(vec(2, ee_block), ee).has_value());
  ee_block = cat({ee_block, xt(0x7100, {})});
  CHECK(parse_encrypted_extensions(vec(2, ee_block), ee).error() == alert::decode_error);
}

// --- Length fields: 0, 1, max, max + 1 ---------------------------------------------------

TEST_CASE("ClientHello: session id 0..32, suites 2..2^16-2 even, compression 1..255") {
  CHECK(ch_error(hello(versions(), 0)) == alert::close_notify);
  CHECK(ch_error(hello(versions(), 1)) == alert::close_notify);
  CHECK(ch_error(hello(versions(), 32)) == alert::close_notify);
  CHECK(ch_error(hello(versions(), 33)) == alert::decode_error);
  CHECK(ch_error(hello(versions(), 0, {})) == alert::decode_error);
  CHECK(ch_error(hello(versions(), 0, fillb(1))) == alert::decode_error);
  CHECK(ch_error(hello(versions(), 0, fillb(3))) == alert::decode_error);
  CHECK(ch_error(hello(versions(), 0, fillb(0xfffe))) == alert::close_notify);
  CHECK(ch_error(hello(versions(), 0, fillb(0xffff))) == alert::decode_error);
  const auto with_compression = [](const bytes& c) {
    return cat(
        {B{}.u16(0x0303).fill(32).v, vec(1, {}), vec(2, fillb(2)), vec(1, c), vec(2, versions())});
  };
  CHECK(ch_error(with_compression({})) == alert::decode_error);
  CHECK(ch_error(with_compression(fillb(1, 0))) == alert::close_notify);
  CHECK(ch_error(with_compression(fillb(255, 0))) == alert::close_notify);
}

TEST_CASE("ClientHello: extensions block 8..2^16-1, absent, truncated, trailing bytes") {
  // 7 bytes, supported_versions alone with one version: a TLS 1.3 hello under its
  // minimum of 8.
  CHECK(ch_error(hello(xt(ext::supported_versions, vec(1, B{}.u16(tls13).v)))) ==
        alert::decode_error);
  CHECK(ch_error(hello(xt(0x7000, fillb(4)))) == alert::close_notify);
  CHECK(ch_error(hello(xt(0x7000, fillb(0xffff - 4)))) == alert::close_notify);
  // Shorter blocks without supported_versions are a TLS 1.2 client's (extensions
  // <0..2^16-1> in RFC 5246): parsed, for the server to refuse with protocol_version.
  CHECK(ch_error(hello(xt(0x7000, fillb(3)))) == alert::close_notify);
  CHECK(ch_error(hello(xt(35, {}))) == alert::close_notify); // session_ticket, 4 bytes
  CHECK(ch_error(hello({})) == alert::close_notify);
  // No extensions at all (a TLS 1.2 client): parsed, has_extensions false.
  const auto no_ext =
      cat({B{}.u16(0x0303).fill(32).v, vec(1, {}), vec(2, fillb(2)), vec(1, fillb(1, 0))});
  client_hello ch;
  REQUIRE(parse_client_hello(no_ext, ch).has_value());
  CHECK(!ch.has_extensions);
  // An extension whose data runs past the block.
  auto broken = hello(versions());
  broken[broken.size() - 6] = std::byte{0x20}; // the extension's data length
  CHECK(ch_error(broken) == alert::decode_error);
  auto trailing = hello(versions());
  trailing.push_back(std::byte{0});
  CHECK(ch_error(trailing) == alert::decode_error);
  // Every truncation but the one that ends after the compression methods (no extensions).
  const auto whole = hello(versions());
  for (std::size_t n = 0; n < whole.size(); ++n)
    if (n != 41)
      CHECK(ch_error(bytes(whole.begin(), whole.begin() + std::ptrdiff_t(n))) ==
            alert::decode_error);
}

TEST_CASE("ClientHello: a TLS 1.2 extensions block shorter than 8 writes back unchanged") {
  // The forms parse_client_hello takes for a TLS 1.2 client: no extensions field, an empty
  // one, and one 4-byte extension: write_client_hello writes each as it came (the
  // fuzzer's canonical re-encoding; tls_handshake_fuzz's crash input).
  const bytes no_ext =
      cat({B{}.u16(0x0303).fill(32).v, vec(1, {}), vec(2, fillb(2)), vec(1, fillb(1, 0))});
  for (const bytes& body : {no_ext, hello({}), hello(xt(0x7000, fillb(3)))}) {
    client_hello ch;
    REQUIRE(parse_client_hello(body, ch).has_value());
    bytes out(body.size() + 16);
    writer w(out);
    write_client_hello(w, ch);
    REQUIRE(w.ok());
    const bytes msg = cat({B{}.u8(1).u24(static_cast<unsigned>(body.size())).v, body});
    CHECK(to_hex(w.written()) == to_hex(msg));
  }
}

TEST_CASE("ServerHello: session echo 0..32, extensions 6..2^16-1, compression 0") {
  const auto body = [](std::size_t session, unsigned compression, const bytes& exts) {
    return cat({B{}.u16(0x0303).fill(32, 1).v, vec(1, fillb(session)),
                B{}.u16(0x1301).u8(compression).v, vec(2, exts)});
  };
  server_hello sh;
  const auto sv = xt(ext::supported_versions, B{}.u16(tls13).v); // 6 bytes
  CHECK(parse_server_hello(body(0, 0, sv), sh).has_value());
  CHECK(parse_server_hello(body(32, 0, sv), sh).has_value());
  CHECK(parse_server_hello(body(33, 0, sv), sh).error() == alert::decode_error);
  CHECK(parse_server_hello(body(0, 0, xt(0x7000, fillb(1))), sh).error() ==
        alert::decode_error); // 5 bytes
  CHECK(parse_server_hello(body(0, 1, sv), sh).error() == alert::illegal_parameter);
  CHECK(parse_server_hello(body(0, 0, xt(0x7000, fillb(0xffff - 4))), sh).has_value());
}

TEST_CASE("EncryptedExtensions: empty block accepted, short block refused") {
  encrypted_extensions ee;
  CHECK(parse_encrypted_extensions(vec(2, {}), ee).has_value());
  CHECK_EQ(ee.extensions.count, 0u);
  CHECK(parse_encrypted_extensions({}, ee).error() == alert::decode_error);
  CHECK(parse_encrypted_extensions(vec(2, fillb(3)), ee).error() == alert::decode_error);
}

TEST_CASE("Certificate: context 0..255, list 0.., cert_data 1.., entry extensions") {
  const auto entry = [](std::size_t n, const bytes& exts = {}) {
    return cat({vec(3, fillb(n)), vec(2, exts)});
  };
  CHECK(parse_certificate(cat({vec(1, {}), vec(3, {})})).has_value());
  CHECK(parse_certificate(cat({vec(1, fillb(255)), vec(3, entry(1))})).has_value());
  CHECK(parse_certificate(cat({vec(1, fillb(1)), vec(3, entry(0))})).error() ==
        alert::decode_error);
  CHECK(parse_certificate(cat({vec(1, {}), vec(3, entry(70000))})).has_value());
  const auto three_bytes =
      cat({vec(1, {}), vec(3, cat({entry(5), entry(6), entry(7, xt(0x7000, {}))}))});
  const auto three = parse_certificate(three_bytes); // views into three_bytes
  REQUIRE(three.has_value());
  auto it = three->entries();
  int count = 0;
  while (auto e = it.next())
    CHECK_EQ(e->cert_data.size(), std::size_t(5 + count++));
  CHECK_EQ(count, 3);
  // An entry's extensions follow the 4.2 rules too.
  CHECK(
      parse_certificate(cat({vec(1, {}), vec(3, entry(5, cat({xt(0x7000, {}), xt(0x7000, {})})))}))
          .error() == alert::illegal_parameter);
  CHECK(parse_certificate(cat({vec(1, {}), vec(3, entry(5, xt(ext::key_share, {})))})).error() ==
        alert::illegal_parameter);
  CHECK(parse_certificate(cat({vec(1, {}), vec(3, entry(5)), fillb(1)})).error() ==
        alert::decode_error);
  // A list length that cuts an entry.
  auto cut = cat({vec(1, {}), vec(3, entry(5))});
  cut[3] = std::byte{9};
  CHECK(parse_certificate(cut).error() == alert::decode_error);
}

TEST_CASE("CertificateVerify, Finished, KeyUpdate, EndOfEarlyData lengths") {
  CHECK(parse_certificate_verify(cat({B{}.u16(0x0804).v, vec(2, {})})).has_value());
  CHECK(parse_certificate_verify(cat({B{}.u16(0x0804).v, vec(2, fillb(0xffff))})).has_value());
  CHECK(parse_certificate_verify(cat({B{}.u16(0x0804).v, vec(2, fillb(3)), fillb(1)})).error() ==
        alert::decode_error);
  CHECK(parse_certificate_verify(B{}.u16(0x0804).u8(0).v).error() == alert::decode_error);
  CHECK(parse_finished(fillb(31), 32).error() == alert::decode_error);
  CHECK(parse_finished(fillb(32), 32).has_value());
  CHECK(parse_finished(fillb(33), 32).error() == alert::decode_error);
  CHECK(parse_finished(fillb(48), 48).has_value());
  CHECK(parse_key_update(fillb(1, 0))->request == key_update_request::update_not_requested);
  CHECK(parse_key_update(fillb(1, 1))->request == key_update_request::update_requested);
  CHECK(parse_key_update(fillb(1, 2)).error() == alert::illegal_parameter);
  CHECK(parse_key_update(fillb(1, 255)).error() == alert::illegal_parameter);
  CHECK(parse_key_update({}).error() == alert::decode_error);
  CHECK(parse_key_update(fillb(2, 0)).error() == alert::decode_error);
  CHECK(parse_end_of_early_data({}).has_value());
  CHECK(parse_end_of_early_data(fillb(1)).error() == alert::decode_error);
}

TEST_CASE("NewSessionTicket: nonce 0..255, ticket 1..2^16-1, extensions 0..2^16-2") {
  const auto nst = [](std::size_t nonce, std::size_t ticket, const bytes& exts) {
    return cat({B{}.u32(7200).u32(0x01020304).v, vec(1, fillb(nonce)), vec(2, fillb(ticket)),
                vec(2, exts)});
  };
  new_session_ticket t;
  CHECK(parse_new_session_ticket(nst(0, 1, {}), t).has_value());
  CHECK(parse_new_session_ticket(nst(255, 0xffff, {}), t).has_value());
  CHECK_EQ(t.ticket_age_add, 0x01020304u);
  CHECK(parse_new_session_ticket(nst(0, 0, {}), t).error() == alert::decode_error);
  CHECK(parse_new_session_ticket(nst(1, 1, xt(0x7000, fillb(0xfffe - 4))), t).has_value());
  CHECK(parse_new_session_ticket(nst(1, 1, xt(0x7000, fillb(0xffff - 4))), t).error() ==
        alert::decode_error);
  CHECK(parse_new_session_ticket(nst(1, 1, xt(ext::early_data, B{}.u32(5).v)), t).has_value());
  auto trailing = nst(1, 1, {});
  trailing.push_back(std::byte{0});
  CHECK(parse_new_session_ticket(trailing, t).error() == alert::decode_error);
}

TEST_CASE("supported_versions, supported_groups, signature_algorithms list lengths") {
  CHECK(parse_supported_versions_list(vec(1, {})).error() == alert::decode_error);
  CHECK(parse_supported_versions_list(vec(1, fillb(1))).error() == alert::decode_error);
  CHECK(parse_supported_versions_list(vec(1, fillb(2))).has_value());
  CHECK(parse_supported_versions_list(vec(1, fillb(254)))->size() == 127u);
  CHECK(parse_supported_versions_list(vec(1, fillb(255))).error() == alert::decode_error);
  CHECK(parse_selected_version(fillb(2)).has_value());
  CHECK(parse_selected_version(fillb(1)).error() == alert::decode_error);
  CHECK(parse_selected_version(fillb(3)).error() == alert::decode_error);
  CHECK(parse_supported_groups(vec(2, {})).error() == alert::decode_error);
  CHECK(parse_supported_groups(vec(2, fillb(1))).error() == alert::decode_error);
  CHECK(parse_supported_groups(vec(2, fillb(2))).has_value());
  CHECK(parse_supported_groups(vec(2, fillb(0xfffe))).has_value());
  CHECK(parse_supported_groups(vec(2, fillb(0xffff))).error() == alert::decode_error);
  CHECK(parse_signature_algorithms(vec(2, {})).error() == alert::decode_error);
  CHECK(parse_signature_algorithms(vec(2, fillb(2))).has_value());
  CHECK(parse_signature_algorithms(vec(2, fillb(0xfffe))).has_value());
  CHECK(parse_signature_algorithms(vec(2, fillb(0xffff))).error() == alert::decode_error);
  CHECK(parse_supported_groups(cat({vec(2, fillb(2)), fillb(1)})).error() == alert::decode_error);
}

TEST_CASE("key_share: shares 0.., key_exchange 1.., one per group, at most 16") {
  const auto share = [](unsigned group, std::size_t n) {
    return cat({B{}.u16(group).v, vec(2, fillb(n))});
  };
  key_share_list l;
  CHECK(parse_key_share_client(vec(2, {}), l).has_value());
  CHECK_EQ(l.count, 0u);
  CHECK(parse_key_share_client(vec(2, share(29, 0)), l).error() == alert::decode_error);
  CHECK(parse_key_share_client(vec(2, share(29, 1)), l).has_value());
  CHECK(parse_key_share_client(vec(2, share(29, 0xffff - 4)), l).has_value());
  CHECK(parse_key_share_client(vec(2, cat({share(29, 32), share(29, 32)})), l).error() ==
        alert::illegal_parameter);
  bytes many;
  for (unsigned g = 0; g < max_key_shares; ++g)
    many = cat({many, share(0x100 + g, 1)});
  CHECK(parse_key_share_client(vec(2, many), l).has_value());
  CHECK_EQ(l.count, max_key_shares);
  CHECK(l.find(0x100 + 15) != nullptr);
  CHECK(l.find(29) == nullptr);
  many = cat({many, share(0x200, 1)});
  CHECK(parse_key_share_client(vec(2, many), l).error() == alert::illegal_parameter);
  // With the groups to keep (the server's): the others are framed and counted, never kept,
  // however many (tlsfuzzer's test-tls13-unrecognised-groups sends 221 unknown ones).
  bytes unknown;
  for (unsigned g = 0; g < 221; ++g)
    unknown = cat({unknown, share(34 + g, 128)});
  const std::uint16_t keep[] = {29, 23};
  CHECK(parse_key_share_client(vec(2, cat({unknown, share(29, 32)})), l, keep).has_value());
  CHECK_EQ(l.count, 1u);
  CHECK_EQ(l.total, 222u);
  CHECK(l.find(29) != nullptr);
  CHECK(parse_key_share_client(vec(2, cat({share(29, 32), share(29, 32)})), l, keep).error() ==
        alert::illegal_parameter);
  CHECK(parse_key_share_client(vec(2, cat({unknown, share(29, 0)})), l, keep).error() ==
        alert::decode_error);
  CHECK(parse_key_share_server(share(29, 32)).has_value());
  CHECK(parse_key_share_server(share(29, 0)).error() == alert::decode_error);
  CHECK(parse_key_share_server(cat({share(29, 32), fillb(1)})).error() == alert::decode_error);
  CHECK_EQ(*parse_key_share_hrr(B{}.u16(23).v), 23);
  CHECK(parse_key_share_hrr(fillb(3)).error() == alert::decode_error);
}

TEST_CASE("server_name: one host_name, non-empty, no NUL") {
  const auto sni = [](unsigned type, const bytes& name) {
    return vec(2, cat({B{}.u8(type).v, vec(2, name)}));
  };
  CHECK_EQ(*parse_server_name(sni(0, fillb(1))), "a");
  CHECK(parse_server_name(sni(0, fillb(0xffff - 3))).has_value());
  CHECK(parse_server_name(sni(0, {})).error() == alert::decode_error);
  CHECK(parse_server_name(vec(2, {})).error() == alert::decode_error);
  CHECK(parse_server_name(sni(1, fillb(3))).error() == alert::decode_error);
  CHECK(parse_server_name(sni(0, B{}.u8('a').u8(0).u8('b').v)).error() == alert::decode_error);
  const auto two = vec(2, cat({B{}.u8(0).v, vec(2, fillb(2)), B{}.u8(0).v, vec(2, fillb(2))}));
  CHECK(parse_server_name(two).error() == alert::illegal_parameter);
  CHECK(parse_empty({}).has_value());
  CHECK(parse_empty(fillb(1)).error() == alert::decode_error);
}

TEST_CASE("alpn: list 2.., names 1..255; the server's has exactly one") {
  CHECK(parse_alpn(vec(2, {})).error() == alert::decode_error);
  CHECK(parse_alpn(vec(2, vec(1, {}))).error() == alert::decode_error);
  // An empty name in a list long enough otherwise.
  CHECK(parse_alpn(vec(2, cat({vec(1, {}), vec(1, fillb(1))}))).error() == alert::decode_error);
  CHECK(parse_alpn(vec(2, vec(1, fillb(1)))).has_value());
  CHECK(parse_alpn(vec(2, vec(1, fillb(255)))).has_value());
  const auto list =
      vec(2, cat({vec(1, bytes{std::byte{'h'}, std::byte{'2'}}), vec(1, fillb(8, 'x'))}));
  const auto l = parse_alpn(list); // views into list
  REQUIRE(l.has_value());
  CHECK(l->contains("h2"));
  CHECK(!l->contains("http/1.1"));
  CHECK(parse_alpn(vec(2, cat({vec(1, fillb(2)), fillb(1)}))).error() == alert::decode_error);
  CHECK_EQ(*parse_alpn_selected(vec(2, vec(1, fillb(2, 'h')))), "hh");
  CHECK(parse_alpn_selected(vec(2, cat({vec(1, fillb(2)), vec(1, fillb(2))}))).error() ==
        alert::decode_error);
}

TEST_CASE("pre_shared_key: identities 7.., identity 1.., binders 33.., binder 32..255") {
  const auto id = [](std::size_t n) { return cat({vec(2, fillb(n)), B{}.u32(9).v}); };
  const auto psk = [](const bytes& ids, const bytes& binders) {
    return cat({vec(2, ids), vec(2, binders)});
  };
  CHECK(parse_pre_shared_key_client(psk(id(1), vec(1, fillb(32)))).has_value());
  CHECK(parse_pre_shared_key_client(psk(id(0), vec(1, fillb(32)))).error() == alert::decode_error);
  CHECK(parse_pre_shared_key_client(psk(id(1), vec(1, fillb(31)))).error() == alert::decode_error);
  // A 31-byte binder after a whole one (the list itself is over its 33-byte minimum).
  CHECK(parse_pre_shared_key_client(
            psk(cat({id(1), id(2)}), cat({vec(1, fillb(32)), vec(1, fillb(31))})))
            .error() == alert::decode_error);
  CHECK(parse_pre_shared_key_client(psk(id(1), vec(1, fillb(255)))).has_value());
  CHECK(parse_pre_shared_key_client(psk({}, vec(1, fillb(32)))).error() == alert::decode_error);
  CHECK(parse_pre_shared_key_client(psk(id(1), {})).error() == alert::decode_error);
  CHECK(parse_pre_shared_key_client(psk(cat({id(1), id(2)}), vec(1, fillb(32)))).error() ==
        alert::illegal_parameter);
  const auto two_bytes =
      psk(cat({id(1), id(5)}), cat({vec(1, fillb(32, 1)), vec(1, fillb(40, 2))}));
  const auto two = parse_pre_shared_key_client(two_bytes); // views into two_bytes
  REQUIRE(two.has_value());
  CHECK_EQ(two->count, 2u);
  CHECK_EQ(two->identity(1).identity.size(), 5u);
  CHECK_EQ(two->identity(1).obfuscated_ticket_age, 9u);
  CHECK_EQ(two->binder(1).size(), 40u);
  CHECK_EQ(two->binders_wire_size(), 2u + 33u + 41u);
  CHECK_EQ(*parse_pre_shared_key_server(B{}.u16(1).v), 1);
  CHECK(parse_pre_shared_key_server(fillb(1)).error() == alert::decode_error);
}

TEST_CASE("psk_key_exchange_modes 1..255, cookie 1..2^16-1, early_data in a ticket") {
  CHECK(parse_psk_key_exchange_modes(vec(1, {})).error() == alert::decode_error);
  CHECK(parse_psk_key_exchange_modes(vec(1, fillb(1, 1))).has_value());
  CHECK(parse_psk_key_exchange_modes(vec(1, fillb(255, 1))).has_value());
  CHECK(parse_cookie(vec(2, {})).error() == alert::decode_error);
  CHECK(parse_cookie(vec(2, fillb(1))).has_value());
  CHECK(parse_cookie(vec(2, fillb(0xffff))).has_value());
  CHECK(parse_cookie(cat({vec(2, fillb(1)), fillb(1)})).error() == alert::decode_error);
  CHECK_EQ(*parse_early_data_ticket(B{}.u32(0xffffffff).v), 0xffffffffu);
  CHECK(parse_early_data_ticket(fillb(3)).error() == alert::decode_error);
  CHECK(parse_early_data_ticket(fillb(5)).error() == alert::decode_error);
}

TEST_CASE("the writer refuses out-of-range vectors and a short buffer") {
  std::byte small[8];
  writer w(small);
  write_finished(w, fillb(32));
  CHECK(!w.ok());
  bytes out(300);
  writer w2(out);
  const std::uint16_t none[1] = {};
  write_supported_groups(w2, std::span(none).first(0)); // an empty list is under the minimum
  CHECK(!w2.ok());
  writer w3(out);
  write_alpn(w3, std::span<const std::string_view>{});
  CHECK(!w3.ok());
  writer w4(out);
  const auto one = fillb(1);
  const psk_identity ids[1] = {{one, 0}};
  write_pre_shared_key_client(w4, ids, {});
  CHECK(!w4.ok());
  writer w5(out);
  const std::uint16_t two[2] = {0x0304, 0x0303};
  write_supported_versions_list(w5, two);
  CHECK(w5.ok());
  CHECK_EQ(to_hex(w5.written()), "002b00050403040303");
}

// --- Reassembly --------------------------------------------------------------------------

namespace {
bytes server_flight() {
  for (const auto& s : trace())
    if (s.section == "simple" && s.text == "server send handshake record" &&
        s["payload"].rfind("08", 0) == 0)
      return hex(s["payload"]);
  return {};
}

std::vector<std::pair<handshake_type, std::size_t>> drain(handshake_reader& r, bool& error) {
  std::vector<std::pair<handshake_type, std::size_t>> out;
  for (;;) {
    if (out.size() > 16) { // bounded: a reader that repeats a message must not hang
      error = true;
      return out;
    }
    auto m = r.next();
    if (!m) {
      error = true;
      return out;
    }
    if (!*m)
      return out;
    out.emplace_back((*m)->type, (*m)->raw.size());
  }
}
} // namespace

TEST_CASE("reassembly: four messages in one record are returned in place") {
  const auto flight = server_flight();
  REQUIRE(flight.size() == 657);
  std::byte storage[64];
  handshake_reader r(storage);
  REQUIRE(r.push(flight).has_value());
  std::vector<handshake_type> types;
  std::size_t at = 0;
  while (true) {
    auto m = r.next();
    REQUIRE(m.has_value());
    if (!*m)
      break;
    // Zero copy: the view is into the record (the storage is far smaller than a message).
    CHECK((*m)->raw.data() == flight.data() + at);
    at += (*m)->raw.size();
    types.push_back((*m)->type);
  }
  CHECK_EQ(at, flight.size());
  REQUIRE(types.size() == 4);
  CHECK(types[0] == handshake_type::encrypted_extensions);
  CHECK(types[1] == handshake_type::certificate);
  CHECK(types[2] == handshake_type::certificate_verify);
  CHECK(types[3] == handshake_type::finished);
  CHECK(r.empty());
  CHECK(r.check_boundary().has_value());
}

TEST_CASE("reassembly: the flight split into two records at every point") {
  const auto flight = server_flight();
  std::byte storage[1024];
  const std::vector<std::pair<handshake_type, std::size_t>> want = {
      {handshake_type::encrypted_extensions, 40},
      {handshake_type::certificate, 445},
      {handshake_type::certificate_verify, 136},
      {handshake_type::finished, 36}};
  for (std::size_t cut = 1; cut < flight.size(); ++cut) {
    handshake_reader r(storage);
    bool error = false;
    REQUIRE(r.push(std::span(flight).first(cut)).has_value());
    auto got = drain(r, error);
    const bool split_inside = !r.empty();
    REQUIRE(r.push(std::span(flight).subspan(cut)).has_value());
    const auto rest = drain(r, error);
    got.insert(got.end(), rest.begin(), rest.end());
    CHECK(!error);
    CHECK(got == want);
    CHECK(r.empty());
    // A cut inside a message leaves the reader mid-message: no key change, no other record.
    const bool at_boundary = cut == 40 || cut == 485 || cut == 621;
    CHECK(split_inside == !at_boundary);
  }
}

TEST_CASE("reassembly: one byte per record") {
  const auto flight = server_flight();
  std::byte storage[1024];
  handshake_reader r(storage);
  int messages = 0;
  for (std::size_t i = 0; i < flight.size(); ++i) {
    REQUIRE(r.push(std::span(flight).subspan(i, 1)).has_value());
    bool error = false;
    messages += static_cast<int>(drain(r, error).size());
    CHECK(!error);
  }
  CHECK_EQ(messages, 4);
  CHECK(r.empty());
}

TEST_CASE("reassembly: a message larger than the storage is refused") {
  const auto flight = server_flight();
  std::byte storage[444]; // the Certificate is 445 bytes
  handshake_reader r(storage);
  REQUIRE(r.push(std::span(flight).first(100)).has_value());
  auto m = r.next();
  REQUIRE(m.has_value());
  REQUIRE(m->has_value()); // EncryptedExtensions, whole in the record
  auto c = r.next();
  CHECK(!c.has_value());
  CHECK(c.error() == alert::illegal_parameter);
  // The same when the header itself arrives split.
  handshake_reader r2(storage);
  REQUIRE(r2.push(std::span(flight).subspan(40, 2)).has_value());
  CHECK(!r2.next().value().has_value());
  REQUIRE(r2.push(std::span(flight).subspan(42, 10)).has_value());
  CHECK(r2.next().error() == alert::illegal_parameter);
  // Exactly the size fits.
  std::byte exact[445];
  handshake_reader r3(exact);
  REQUIRE(r3.push(std::span(flight).subspan(40, 200)).has_value());
  CHECK(!r3.next().value().has_value());
  REQUIRE(r3.push(std::span(flight).subspan(240, 245)).has_value());
  const auto cert = r3.next();
  REQUIRE(cert.has_value() && cert->has_value());
  CHECK_EQ((*cert)->raw.size(), 445u);
  // The message completed in the storage was the record's last: the boundary is clean, as
  // a key change after a split Finished needs (5.1; RFC 8449's small records split it).
  CHECK(r3.check_boundary().has_value());
}

TEST_CASE("reassembly: another storage, but not in the middle of a message") {
  const auto flight = server_flight();
  std::byte first[1024], second[1024];
  handshake_reader r(first);
  bool error = false;
  REQUIRE(r.push(std::span(flight).first(50)).has_value());
  CHECK(!r.move_to(second)); // two that nobody has read
  CHECK_EQ(drain(r, error).size(), 1u);
  CHECK(!r.move_to(second)); // a part of the second
  REQUIRE(r.push(std::span(flight).subspan(50)).has_value());
  CHECK_EQ(drain(r, error).size(), 3u);
  REQUIRE(r.move_to({}));
  REQUIRE(r.push(std::span(flight).first(40)).has_value()); // one that is whole needs no storage
  CHECK_EQ(drain(r, error).size(), 1u);
  CHECK(!error);
  REQUIRE(r.move_to(second));
  std::ranges::fill(first, std::byte{0});
  REQUIRE(r.push(std::span(flight).subspan(40, 200)).has_value());
  CHECK_EQ(drain(r, error).size(), 0u);
  REQUIRE(r.push(std::span(flight).subspan(240, 245)).has_value());
  const auto split = r.next();
  REQUIRE(split.has_value() && split->has_value());
  CHECK((*split)->raw.data() == second);
  CHECK(r.move_to(first)); // that one is read
  handshake_reader none({});
  REQUIRE(none.push(std::span(flight).first(20)).has_value());
  CHECK(none.next().error() == alert::illegal_parameter);
}

TEST_CASE("reassembly: boundary checks and push before draining") {
  const auto flight = server_flight();
  std::byte storage[1024];
  handshake_reader r(storage);
  REQUIRE(r.push(std::span(flight).first(50)).has_value());
  CHECK(r.check_boundary().error() == alert::unexpected_message); // unread messages
  CHECK(r.push(std::span(flight).subspan(50, 10)).error() == alert::internal_error);
  bool error = false;
  CHECK_EQ(drain(r, error).size(), 1u);
  CHECK(r.check_boundary().error() == alert::unexpected_message); // a partial Certificate
  REQUIRE(r.push(std::span(flight).subspan(50)).has_value());
  CHECK_EQ(drain(r, error).size(), 3u);
  CHECK(r.check_boundary().has_value());
  // A header split before its length is known.
  handshake_reader r2(storage);
  REQUIRE(r2.push(std::span(flight).first(2)).has_value());
  CHECK(!r2.next().value().has_value());
  CHECK(r2.check_boundary().error() == alert::unexpected_message);
  REQUIRE(r2.push(std::span(flight).subspan(2, 38)).has_value());
  const auto ee = r2.next();
  REQUIRE(ee.has_value() && ee->has_value());
  CHECK((*ee)->type == handshake_type::encrypted_extensions);
  CHECK(r2.next().value() == std::nullopt);
  CHECK(r2.empty());
}

TEST_CASE("handshake header parse") {
  CHECK(parse_handshake_header(fillb(3)).error() == alert::decode_error);
  const auto h = parse_handshake_header(B{}.u8(20).u24(0x123456).v);
  REQUIRE(h.has_value());
  CHECK(h->type == handshake_type::finished);
  CHECK_EQ(h->length, 0x123456u);
}
