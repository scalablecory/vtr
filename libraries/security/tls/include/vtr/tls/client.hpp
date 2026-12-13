// The TLS 1.3 client (RFC 8446), sans-I/O over a static provider (decision 0045); the step
// interface, output sizing and closure are in connection.hpp.
//
// start() writes the ClientHello: a random and (in middlebox compatibility mode, D.4) a
// session ID from the provider's generator; the provider's suites, groups and signature
// schemes in their order; one key share, for the first group; server_name (RFC 6066) when
// the server name is a DNS name; ALPN (RFC 7301) when the caller lists protocols;
// psk_key_exchange_modes (psk_dhe_ke) when tickets are wanted; and pre_shared_key with
// one ticket (4.2.11) when `resume` holds a usable session. 0-RTT is never offered
// (decision 0045).
//
// Checks on the server's messages, with the alert for each:
//   a message other than the one the state expects                     unexpected_message
//   a second HelloRetryRequest                                          unexpected_message
//   ServerHello without supported_versions and with the downgrade
//     sentinel in its random (4.1.3)                                    illegal_parameter
//   ServerHello without supported_versions otherwise (TLS 1.2 or older) protocol_version
//   supported_versions other than TLS 1.3                               illegal_parameter
//   legacy_version other than 0x0303 (with supported_versions)          illegal_parameter
//   legacy_session_id_echo not ours                                     illegal_parameter
//   a cipher suite not offered, or not the HelloRetryRequest's          illegal_parameter
//   an extension we did not send (the HelloRetryRequest's cookie
//     excepted), early_data in EncryptedExtensions                       unsupported_extension
//   no key_share in a ServerHello                                       missing_extension
//   a key share for another group than ours; an invalid point or an
//     all-zero X25519 secret (7.4)                                      illegal_parameter
//   a HelloRetryRequest naming a group not offered or the one we sent a
//     share for, or that would change nothing (4.1.4)                   illegal_parameter
//   a selected PSK identity other than 0, or a suite whose hash is not
//     the ticket's                                                      illegal_parameter
//   an ALPN protocol not offered                                        illegal_parameter
//   a non-empty certificate_request_context in the handshake            illegal_parameter
//   a CertificateRequest without signature_algorithms                   missing_extension
//   an empty Certificate (4.4.2.4)                                      decode_error
//   certificate entry extensions (none were requested)                  unsupported_extension
//   more certificates than the authenticator takes                      certificate_unknown
//   a chain the authenticator refuses                                   its alert
//   a leaf key larger than the provider's schemes accept                unsupported_certificate
//   a CertificateVerify scheme not offered or not for CertificateVerify illegal_parameter
//   a CertificateVerify signature that does not verify                  decrypt_error
//   a Finished that does not verify                                     decrypt_error
//   a NewSessionTicket lifetime over 7 days (4.6.1)                     illegal_parameter
// The codec's own checks (handshake.hpp) and the record layer's (record.hpp) come first.
// In QUIC mode (quic.hpp): no compatibility mode, the transport parameters in the
// ClientHello, and EncryptedExtensions without quic_transport_parameters is
// missing_extension, without ALPN no_application_protocol.
//
// A server that requests a client certificate gets an empty Certificate message (4.4.2:
// the client has none, decision 0045); post-handshake authentication is not offered, so a
// later CertificateRequest is unexpected_message.
//
// Tickets: a NewSessionTicket with a lifetime is reported as event::ticket, the step's
// `data` holding the ticket's bytes (valid, like application data, until the next call);
// ticket() then holds the session (the PSK of 4.6.1, wiped when it dies). The caller copies
// the bytes and points the session's `ticket` at its copy; until it does, the session is
// not usable, so no view of a dropped record is ever offered.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <variant>
#include <vtr/tls/authenticate.hpp>
#include <vtr/tls/connection.hpp>
#include <vtr/x509/hostname.hpp>

namespace vtr::tls {

// The longest PSK a TLS 1.3 suite derives (SHA-384).
inline constexpr std::size_t max_psk = 48;
// RFC 8446 4.6.1: no ticket lives longer than 7 days.
inline constexpr std::uint32_t max_ticket_lifetime = 604800;

// What a client keeps from a NewSessionTicket to resume a session (4.6.1). The ticket's
// bytes are the caller's: copy them where `ticket` can point while the session is kept.
// A session is bound to the server name it was issued under (whose certificate was
// verified for it): the client offers it only when connecting to that name again (4.6.1).
struct session {
  std::uint16_t suite = 0;
  secret_bytes<max_psk> psk;
  std::uint8_t psk_size = 0;
  std::span<const std::byte> ticket;
  std::uint32_t age_add = 0;
  std::uint32_t lifetime = 0; // seconds
  std::uint64_t received_ms = 0;
  // Hash of the server name (detail::session_binding, ALPN empty), psk_size bytes.
  std::array<std::byte, max_psk> name_binding{};

  [[nodiscard]] session clone() const noexcept {
    session s;
    s.suite = suite;
    s.psk = psk.clone();
    s.psk_size = psk_size;
    s.ticket = ticket;
    s.age_add = age_add;
    s.lifetime = lifetime;
    s.received_ms = received_ms;
    s.name_binding = name_binding;
    return s;
  }
  // Whether the session may still be offered at `now_ms`.
  [[nodiscard]] bool usable(std::uint64_t now_ms) const noexcept {
    return !ticket.empty() && psk_size != 0 && now_ms >= received_ms &&
           now_ms - received_ms <= std::uint64_t(lifetime) * 1000;
  }
};

template <tls_provider P, authenticator A>
struct client_config {
  // The generator of the random, the session ID and the key shares. No default.
  typename P::random& random;
  // The clock tickets age by and certificates are validated at. No default.
  clock_ref clock;
  // Validates the server's chain for server_name.
  A& authenticator;
  // The server's name: sent as server_name when it is a DNS name (not for an IP literal,
  // RFC 6066 3) and checked against the certificate by the authenticator.
  std::string_view server_name = {};
  // Application protocols to offer, in preference order (RFC 7301).
  std::span<const std::string_view> alpn = {};
  // A session to resume; must stay valid until the handshake completes.
  const session* resume = nullptr;
  // Middlebox compatibility mode (D.4): a session ID and change_cipher_spec.
  bool middlebox_compat = true;
  // Send psk_key_exchange_modes, so the server may issue tickets.
  bool request_tickets = true;
  crypto::cpu_features cpu = {};
};

template <tls_provider P, authenticator A = x509_authenticator<typename P::schemes>>
class client : public detail::core<P, client<P, A>> {
  using base = detail::core<P, client<P, A>>;
  friend base;
  using suites = typename P::suites;
  using groups = typename P::groups;
  using schemes = typename P::schemes;
  using base::digest_max;

public:
  using config = client_config<P, A>;

  // `storage` holds a handshake message split across records and bounds the largest the
  // client accepts (the server's Certificate is the largest: 16 KiB covers usual chains).
  client(const config& c, std::span<std::byte> storage) noexcept : base(storage, c.cpu), cfg_(c) {}

  // Writes the ClientHello into `out`; its size. internal_error when called twice, when
  // the generator fails, when server_name is neither a DNS name nor an IP literal, or when
  // `out` is too small.
  [[nodiscard]] result<std::size_t> start(std::span<std::byte> out) noexcept {
    if (state_ != state::idle)
      return std::unexpected(alert::internal_error);
    state_ = state::failed_start;
    this->begin_output(out);
    std::byte ip[16];
    std::string_view host = cfg_.server_name;
    if (host.ends_with('.'))
      host.remove_suffix(1);
    host_ = host;
    if (!host.empty() && x509::parse_ip(host, ip) == 0) {
      if (!x509::valid_dns_name(host, false))
        return std::unexpected(alert::internal_error);
      sni_ = host;
    }
    if (!cfg_.random.generate(random_))
      return std::unexpected(alert::internal_error);
    if constexpr (is_quic<P>) {
      // RFC 9001 8.1: QUIC needs an application protocol from ALPN.
      if (this->quic_.handler == nullptr || cfg_.alpn.empty())
        return std::unexpected(alert::internal_error);
    }
    if (compat()) {
      if (!cfg_.random.generate(session_id_))
        return std::unexpected(alert::internal_error);
      session_id_size_ = 32;
    }
    if (auto r = make_share(groups::codes[0]); !r)
      return std::unexpected(r.error());
    if (const session* s = cfg_.resume;
        s != nullptr && s->usable(cfg_.clock.unix_ms()) && s->lifetime <= max_ticket_lifetime) {
      // A session of a suite we offer, issued under this server name (4.6.1).
      suites::visit(s->suite, [&](auto suite) {
        using H = typename decltype(suite)::hash;
        const auto b = detail::session_binding<H>(host_, {});
        offer_psk_ = s->psk_size == H::digest_size &&
                     std::memcmp(b.data(), s->name_binding.data(), H::digest_size) == 0;
      });
    }
    this->plain_version_ = 0x0301; // the first ClientHello's record (5.1)
    auto hello = write_hello({});
    if (!hello && offer_psk_) {
      // A ticket that leaves the ClientHello too large for `out` (its size is the server's
      // choice, up to 2^16 - 1): a full handshake instead, so what a server issued cannot
      // stop the client from connecting to it again (review P11T-2).
      offer_psk_ = false;
      psk_dropped_ = true;
      this->transcripts_ = {};
      this->begin_output(out);
      hello = write_hello({});
    }
    if (!hello)
      return std::unexpected(hello.error());
    if (auto r = this->close_record(); !r)
      return std::unexpected(r.error());
    this->plain_version_ = legacy_record_version;
    this->rules_.ccs_allowed = true; // from the first ClientHello to the server's Finished
    state_ = state::wait_sh;
    return this->pos_;
  }

  [[nodiscard]] bool resumed() const noexcept { return psk_accepted_; }
  // The protocol the server selected (one of config.alpn), or empty.
  [[nodiscard]] std::string_view alpn() const noexcept {
    return alpn_index_ < cfg_.alpn.size() ? cfg_.alpn[alpn_index_] : std::string_view{};
  }
  [[nodiscard]] std::uint16_t key_share_group() const noexcept { return share_group_; }
  // The server's CertificateVerify scheme (0 when resumed).
  [[nodiscard]] std::uint16_t signature_scheme() const noexcept { return scheme_; }
  [[nodiscard]] bool hello_retried() const noexcept { return hello_retried_; }
  // config.resume was usable but not offered: the ClientHello with its ticket did not fit
  // start()'s `out`, so the handshake is a full one.
  [[nodiscard]] bool resumption_dropped() const noexcept { return psk_dropped_; }
  // The session of the last event::ticket, without its ticket bytes (the step's data).
  [[nodiscard]] const session& ticket() const noexcept { return ticket_; }

private:
  enum class state : std::uint8_t {
    idle,
    failed_start,
    wait_sh,
    wait_sh2,
    wait_ee,
    wait_cert_cr,
    wait_cert,
    wait_cv,
    wait_finished,
    done,
  };

  template <class... G>
  using share_of = std::variant<std::monostate, typename G::share...>;
  using share_variant = typename groups::template apply<share_of>;

  result<void> make_share(std::uint16_t code) noexcept {
    bool ok = false;
    groups::visit(code, [&](auto g) {
      using G = decltype(g);
      auto k = G::generate(cfg_.random);
      if (k) {
        share_.template emplace<typename G::share>(std::move(*k));
        ok = true;
      }
    });
    share_group_ = code;
    if (!ok)
      return std::unexpected(alert::internal_error);
    return {};
  }

  // The ClientHello (the second when `cookie` or the state says so).
  result<void> write_hello(std::span<const std::byte> cookie) noexcept {
    std::span<const std::byte> pub;
    detail::visit_active(share_, [&](const auto& k) { pub = k.public_key(); });
    const key_share_entry share{share_group_, pub};
    const session* s = cfg_.resume;
    std::uint32_t obfuscated_age = 0;
    if (offer_psk_)
      obfuscated_age =
          static_cast<std::uint32_t>(cfg_.clock.unix_ms() - s->received_ms) + s->age_add;
    std::byte zeros[digest_max]{};
    const auto body = [&](writer& w) {
      w.u16(tls12);
      w.bytes(random_);
      w.vector(1, std::span<const std::byte>(session_id_, session_id_size_), 0, 32);
      const auto cs = w.open(2);
      for (const std::uint16_t c : suites::codes)
        w.u16(c);
      w.close(cs, 2, 0xfffe);
      w.u8(1);
      w.u8(0);
      const auto exts = w.open(2);
      if (!sni_.empty())
        write_server_name(w, sni_);
      write_supported_groups(w, groups::codes);
      write_key_share_client(w, std::span(&share, 1));
      const std::uint16_t version = tls13;
      write_supported_versions_list(w, std::span(&version, 1));
      write_signature_algorithms(w, ext::signature_algorithms, schemes::codes);
      if (!cfg_.alpn.empty())
        write_alpn(w, cfg_.alpn);
      if constexpr (record_size_limit_of<P> != 0)
        write_record_size_limit(w, record_size_limit_of<P>);
      if constexpr (is_quic<P>) {
        w.u16(ext::quic_transport_parameters); // RFC 9001 8.2
        w.vector(2, this->quic_.local_params, 0, 0xffff);
      }
      if (!cookie.empty())
        write_cookie(w, cookie);
      if (cfg_.request_tickets || offer_psk_) {
        const std::byte modes[1] = {std::byte{1}}; // psk_dhe_ke
        write_psk_key_exchange_modes(w, modes);
      }
      if (offer_psk_) {
        const psk_identity id{s->ticket, obfuscated_age};
        const std::span<const std::byte> binder(zeros, s->psk_size);
        write_pre_shared_key_client(w, std::span(&id, 1), std::span(&binder, 1));
      }
      w.close(exts, 0, 0xffff);
    };
    // The binder (4.2.11.2): HMAC over the transcript so far and the hello up to the
    // binders list.
    const auto patch = [&](std::span<std::byte> msg) {
      if (!offer_psk_)
        return;
      suites::visit(s->suite, [&](auto suite) {
        using H = typename decltype(suite)::hash;
        constexpr std::size_t d = H::digest_size;
        auto t = this->template transcript_for<H>();
        t.update(msg.first(msg.size() - (2 + 1 + d)));
        const early_secret<H> early(s->psk.view().first(d));
        const auto key = finished_key<H>(early.binder_key(psk_kind::resumption).view());
        const auto b = verify_data<H>(key.view(), t.current());
        std::memcpy(msg.data() + msg.size() - d, b.data(), d);
      });
    };
    // What we sent, for the rule that the server answers only what was asked (4.2); a
    // hello the record cannot hold whole fails the handshake (no answer refused wrongly).
    bool recorded = true;
    const auto after = [&](std::span<const std::byte> msg) {
      this->hash_message(msg);
      sent_ = {};
      client_hello ch;
      recorded = parse_client_hello(msg.subspan(handshake_header_size), ch).has_value();
      for (std::size_t i = 0; recorded && i < ch.extensions.all().size(); ++i)
        recorded = sent_.add(ch.extensions.all()[i].type);
    };
    auto r = this->emit(handshake_type::client_hello, body, patch, after);
    return r && !recorded ? result<void>(std::unexpected(alert::internal_error)) : r;
  }

  // Middlebox compatibility mode (D.4): never with QUIC (RFC 9001 8.4).
  [[nodiscard]] bool compat() const noexcept {
    if constexpr (is_quic<P>)
      return false;
    else
      return cfg_.middlebox_compat;
  }

  [[nodiscard]] bool sent(std::uint16_t type) const noexcept { return sent_.contains(type); }

  // --- Handshake ---------------------------------------------------------------------

  result<bool> on_handshake_message(const handshake_message& m, step& s) noexcept {
    switch (state_) {
    case state::wait_sh:
    case state::wait_sh2:
      if (m.type == handshake_type::server_hello)
        return on_server_hello(m);
      break;
    case state::wait_ee:
      if (m.type == handshake_type::encrypted_extensions)
        return on_encrypted_extensions(m);
      break;
    case state::wait_cert_cr:
      if (m.type == handshake_type::certificate_request)
        return on_certificate_request(m);
      [[fallthrough]];
    case state::wait_cert:
      if (m.type == handshake_type::certificate)
        return on_certificate(m);
      break;
    case state::wait_cv:
      if (m.type == handshake_type::certificate_verify)
        return on_certificate_verify(m);
      break;
    case state::wait_finished:
      if (m.type == handshake_type::finished)
        return on_finished(m, s);
      break;
    default:
      break;
    }
    return std::unexpected(alert::unexpected_message);
  }

  // The version and legacy_session_id_echo of a ServerHello or HelloRetryRequest
  // (4.1.3, 4.1.4).
  result<void> check_hello_common(const server_hello& sh) const noexcept {
    const extension* sv = sh.extensions.find(ext::supported_versions);
    if (sv == nullptr) {
      static constexpr std::byte downgrade[7] = {std::byte{0x44}, std::byte{0x4f}, std::byte{0x57},
                                                 std::byte{0x4e}, std::byte{0x47}, std::byte{0x52},
                                                 std::byte{0x44}};
      const auto tail = sh.random.last(8);
      if (std::memcmp(tail.data(), downgrade, 7) == 0 &&
          (tail[7] == std::byte{0} || tail[7] == std::byte{1}))
        return std::unexpected(alert::illegal_parameter);
      return std::unexpected(alert::protocol_version);
    }
    auto v = parse_selected_version(sv->data);
    if (!v)
      return std::unexpected(v.error());
    if (*v != tls13 || sh.legacy_version != tls12) // 4.1.3: legacy_version is 0x0303
      return std::unexpected(alert::illegal_parameter);
    if (sh.legacy_session_id_echo.size() != session_id_size_ ||
        std::memcmp(sh.legacy_session_id_echo.data(), session_id_, session_id_size_) != 0)
      return std::unexpected(alert::illegal_parameter);
    if (!suites::contains(sh.cipher_suite))
      return std::unexpected(alert::illegal_parameter);
    return {};
  }

  result<bool> on_server_hello(const handshake_message& m) noexcept {
    server_hello sh;
    if (auto r = parse_server_hello(m.body, sh); !r)
      return std::unexpected(r.error());
    if (sh.hello_retry_request)
      return on_hello_retry_request(sh, m);
    if (auto r = check_hello_common(sh); !r)
      return std::unexpected(r.error());
    if (state_ == state::wait_sh2 && sh.cipher_suite != this->suite_)
      return std::unexpected(alert::illegal_parameter);
    for (const auto& e : sh.extensions.all())
      if (!sent(e.type))
        return std::unexpected(alert::unsupported_extension);
    std::size_t hash_size = 0;
    suites::visit(sh.cipher_suite,
                  [&](auto suite) { hash_size = decltype(suite)::hash::digest_size; });
    if (const extension* p = sh.extensions.find(ext::pre_shared_key)) {
      auto idx = parse_pre_shared_key_server(p->data);
      if (!idx)
        return std::unexpected(idx.error());
      if (*idx != 0 || !offer_psk_ || cfg_.resume->psk_size != hash_size)
        return std::unexpected(alert::illegal_parameter);
      psk_accepted_ = true;
    }
    const extension* ks = sh.extensions.find(ext::key_share);
    if (ks == nullptr)
      return std::unexpected(alert::missing_extension);
    auto entry = parse_key_share_server(ks->data);
    if (!entry)
      return std::unexpected(entry.error());
    if (entry->group != share_group_)
      return std::unexpected(alert::illegal_parameter);
    this->suite_ = sh.cipher_suite;
    this->suite_fixed_ = true;
    this->hash_message(m.raw);
    result<void> r = std::unexpected(alert::internal_error);
    suites::visit(this->suite_, [&](auto suite) { r = key_handshake<decltype(suite)>(*entry); });
    if (!r)
      return std::unexpected(r.error());
    state_ = state::wait_ee;
    return true;
  }

  template <class S>
  result<void> key_handshake(const key_share_entry& peer) noexcept {
    result<void> r = std::unexpected(alert::internal_error);
    detail::visit_active(share_, [&](const auto& k) {
      auto shared = k.agree(peer.key_exchange);
      if (!shared) {
        r = std::unexpected(alert::illegal_parameter);
        return;
      }
      const std::span<const std::byte> psk =
          psk_accepted_
              ? std::span<const std::byte>(cfg_.resume->psk.view().first(cfg_.resume->psk_size))
              : std::span<const std::byte>{};
      this->template derive_handshake_secrets<S>(psk, shared->view());
      r = {};
    });
    share_.template emplace<std::monostate>(); // the private key is wiped (its secret dies)
    if (!r)
      return r;
    using H = typename S::hash;
    if (auto rk = this->template set_read_key<S>(base::template get<H>(this->s_hs_)); !rk)
      return rk;
    if (auto w = this->template set_write_key<S>(base::template get<H>(this->c_hs_)); !w)
      return w;
    // D.4: a change_cipher_spec before our first protected record.
    this->ccs_pending_ = compat() && !ccs_sent_;
    ccs_sent_ = true;
    return {};
  }

  result<bool> on_hello_retry_request(const server_hello& sh, const handshake_message& m) noexcept {
    if (state_ == state::wait_sh2)
      return std::unexpected(alert::unexpected_message); // one HelloRetryRequest (4.1.4)
    if (auto r = check_hello_common(sh); !r)
      return std::unexpected(r.error());
    for (const auto& e : sh.extensions.all())
      if (e.type != ext::cookie && !sent(e.type))
        return std::unexpected(alert::unsupported_extension);
    std::uint16_t group = share_group_;
    const extension* ks = sh.extensions.find(ext::key_share);
    if (ks != nullptr) {
      auto g = parse_key_share_hrr(ks->data);
      if (!g)
        return std::unexpected(g.error());
      if (!groups::contains(*g) || *g == share_group_)
        return std::unexpected(alert::illegal_parameter);
      group = *g;
    }
    std::span<const std::byte> cookie;
    if (const extension* c = sh.extensions.find(ext::cookie)) {
      auto v = parse_cookie(c->data);
      if (!v)
        return std::unexpected(v.error());
      cookie = *v;
    }
    if (ks == nullptr && cookie.empty())
      return std::unexpected(alert::illegal_parameter); // would change nothing (4.1.4)
    this->suite_ = sh.cipher_suite;
    this->suite_fixed_ = true;
    hello_retried_ = true;
    suites::visit(this->suite_, [&](auto suite) {
      using H = typename decltype(suite)::hash;
      auto& t = this->template transcript_for<H>();
      t.replace_with_message_hash();
      t.update(m.raw);
      if (offer_psk_ && cfg_.resume->psk_size != H::digest_size)
        offer_psk_ = false; // the ticket's hash is not the suite's (4.1.4)
    });
    if (group != share_group_)
      if (auto r = make_share(group); !r)
        return std::unexpected(r.error());
    if (compat() && !ccs_sent_) {
      if (auto r = this->write_change_cipher_spec(); !r)
        return std::unexpected(r.error());
      ccs_sent_ = true;
    }
    if (auto r = write_hello(cookie); !r)
      return std::unexpected(r.error());
    state_ = state::wait_sh2;
    return true;
  }

  result<bool> on_encrypted_extensions(const handshake_message& m) noexcept {
    encrypted_extensions ee;
    if (auto r = parse_encrypted_extensions(m.body, ee); !r)
      return std::unexpected(r.error());
    for (const auto& e : ee.extensions.all()) {
      // We never send early data, so a server cannot accept it.
      if (e.type == ext::early_data || !sent(e.type))
        return std::unexpected(alert::unsupported_extension);
      if (e.type == ext::server_name) {
        if (auto r = parse_empty(e.data); !r)
          return std::unexpected(r.error());
      } else if (e.type == ext::alpn) {
        auto name = parse_alpn_selected(e.data);
        if (!name)
          return std::unexpected(name.error());
        std::size_t i = 0;
        while (i < cfg_.alpn.size() && cfg_.alpn[i] != *name)
          ++i;
        if (i == cfg_.alpn.size())
          return std::unexpected(alert::illegal_parameter);
        alpn_index_ = i;
      } else if (e.type == ext::record_size_limit) {
        // Only when we sent one (the check above): RFC 8449 4.
        auto v = parse_record_size_limit(e.data);
        if (!v)
          return std::unexpected(v.error());
        this->set_peer_limit(*v);
        if constexpr (record_size_limit_of<P> != 0)
          this->limit_.enforce = true; // the server knows ours from now on
      } else if (e.type == ext::quic_transport_parameters) {
        // Sent only in QUIC mode, so received only then (the check above).
        if constexpr (is_quic<P>) {
          if (!this->quic_.handler->peer_parameters(e.data))
            return std::unexpected(alert::internal_error);
        }
      }
    }
    if constexpr (is_quic<P>) {
      if (ee.extensions.find(ext::quic_transport_parameters) == nullptr)
        return std::unexpected(alert::missing_extension); // RFC 9001 8.2
      if (alpn_index_ >= cfg_.alpn.size())
        return std::unexpected(alert::no_application_protocol); // RFC 9001 8.1
    }
    this->hash_message(m.raw);
    state_ = psk_accepted_ ? state::wait_finished : state::wait_cert_cr;
    return false;
  }

  // A CertificateRequest during the handshake (4.3.2): we answer with no certificate.
  result<bool> on_certificate_request(const handshake_message& m) noexcept {
    reader r(m.body);
    const auto context = r.vector(1, 0, 0xff);
    const auto block = r.vector(2, 2, 0xffff);
    if (!r.done())
      return std::unexpected(alert::decode_error);
    extension_list exts;
    if (auto e = parse_extensions(block, ext_context::certificate_request, exts); !e)
      return std::unexpected(e.error());
    const extension* sa = exts.find(ext::signature_algorithms);
    if (sa == nullptr)
      return std::unexpected(alert::missing_extension);
    if (auto l = parse_signature_algorithms(sa->data); !l)
      return std::unexpected(l.error());
    if (!context.empty())
      return std::unexpected(alert::illegal_parameter);
    certificate_requested_ = true;
    this->hash_message(m.raw);
    state_ = state::wait_cert;
    return false;
  }

  result<bool> on_certificate(const handshake_message& m) noexcept {
    auto c = parse_certificate(m.body);
    if (!c)
      return std::unexpected(c.error());
    if (!c->request_context.empty())
      return std::unexpected(alert::illegal_parameter);
    std::span<const std::byte> chain[A::max_chain];
    std::size_t n = 0;
    auto it = c->entries();
    while (auto e = it.next()) {
      if (!e->extensions.empty())
        return std::unexpected(alert::unsupported_extension);
      if (n == A::max_chain)
        return std::unexpected(alert::certificate_unknown);
      chain[n++] = e->cert_data;
    }
    if (n == 0)
      return std::unexpected(alert::decode_error);
    const auto now_s = static_cast<std::int64_t>(cfg_.clock.unix_ms() / 1000);
    auto key =
        cfg_.authenticator.authenticate(certificate_chain(chain, n), cfg_.server_name, now_s);
    if (!key)
      return std::unexpected(key.error());
    if (auto r = keep_peer_key(*key); !r)
      return std::unexpected(r.error());
    this->hash_message(m.raw);
    state_ = state::wait_cv;
    return false;
  }

  // Copies the leaf's key (views into the Certificate message) for the CertificateVerify,
  // which may arrive in a later record.
  result<void> keep_peer_key(const x509::public_key_view& k) noexcept {
    const auto spki = k.spki;
    if (spki.size() > sizeof peer_spki_)
      return std::unexpected(alert::unsupported_certificate);
    std::memcpy(peer_spki_, spki.data(), spki.size());
    peer_key_ = x509::public_key_view{};
    peer_key_.algorithm = k.algorithm;
    peer_key_.spki = std::span<const std::byte>(peer_spki_, spki.size());
    const auto rebase = [&](std::span<const std::byte> v, std::span<const std::byte>& to) -> bool {
      if (v.empty())
        return true;
      if (v.data() < spki.data() || v.data() + v.size() > spki.data() + spki.size())
        return false;
      to = peer_key_.spki.subspan(static_cast<std::size_t>(v.data() - spki.data()), v.size());
      return true;
    };
    if (!rebase(k.key, peer_key_.key) || !rebase(k.rsa_modulus, peer_key_.rsa_modulus) ||
        !rebase(k.rsa_exponent, peer_key_.rsa_exponent))
      return std::unexpected(alert::unsupported_certificate);
    return {};
  }

  result<bool> on_certificate_verify(const handshake_message& m) noexcept {
    auto cv = parse_certificate_verify(m.body);
    if (!cv)
      return std::unexpected(cv.error());
    if (!schemes::certificate_verify(cv->algorithm))
      return std::unexpected(alert::illegal_parameter);
    std::byte content[max_signed_content];
    std::size_t n = 0;
    suites::visit(this->suite_, [&](auto suite) {
      using H = typename decltype(suite)::hash;
      const auto th = this->template transcript_for<H>().current();
      n = certificate_verify_content(th, content);
    });
    if (!schemes::verify(cv->algorithm, peer_key_, std::span<const std::byte>(content, n),
                         cv->signature))
      return std::unexpected(alert::decrypt_error);
    scheme_ = cv->algorithm;
    this->hash_message(m.raw);
    state_ = state::wait_finished;
    return false;
  }

  result<bool> on_finished(const handshake_message& m, step& s) noexcept {
    result<void> r = std::unexpected(alert::internal_error);
    suites::visit(this->suite_, [&](auto suite) { r = finish_handshake<decltype(suite)>(m); });
    if (!r)
      return std::unexpected(r.error());
    state_ = state::done;
    this->phase_ = base::phase::connected;
    s.what = event::handshake_done;
    return true;
  }

  template <class S>
  result<void> finish_handshake(const handshake_message& m) noexcept {
    using H = typename S::hash;
    auto fin = parse_finished(m.body, H::digest_size);
    if (!fin)
      return std::unexpected(fin.error());
    if (!this->template check_finished<S>(this->s_hs_, fin->verify_data))
      return std::unexpected(alert::decrypt_error);
    this->hash_message(m.raw);
    const auto th = this->template transcript_for<H>().current(); // ClientHello..server Finished
    this->template keep_exporter<H>(th);
    const auto c_ap = derive_secret<H>(base::template get<H>(this->master_), "c ap traffic", th);
    const auto s_ap = derive_secret<H>(base::template get<H>(this->master_), "s ap traffic", th);
    if (auto rk = this->template set_read_key<S>(s_ap.view()); !rk)
      return rk;
    this->app_read_ = true;
    this->rules_.ccs_allowed = false;
    if (certificate_requested_) {
      if (auto r = this->emit_hashed(handshake_type::certificate,
                                     [](writer& w) {
                                       w.u8(0);  // certificate_request_context
                                       w.u24(0); // no certificates
                                     });
          !r)
        return r;
    }
    const auto ours = this->template finished_value<S>(this->c_hs_);
    if (auto r = this->emit_hashed(handshake_type::finished, [&](writer& w) { w.bytes(ours); }); !r)
      return r;
    const auto th2 = this->template transcript_for<H>().current(); // ..client Finished
    base::store(this->res_master_,
                derive_secret<H>(base::template get<H>(this->master_), "res master", th2).view());
    if (auto r = this->template set_write_key<S>(c_ap.view()); !r)
      return r;
    this->c_hs_ = {};
    this->s_hs_ = {};
    this->master_ = {};
    return {};
  }

  // --- After the handshake -------------------------------------------------------------

  result<void> on_post_handshake(const handshake_message& m, step& s) noexcept {
    if (m.type != handshake_type::new_session_ticket) {
      if constexpr (is_quic<P>) {
        // RFC 9001 4.4: post-handshake client authentication is not used with QUIC.
        if (m.type == handshake_type::certificate_request)
          this->quic_.violation = true;
      }
      return std::unexpected(alert::unexpected_message);
    }
    new_session_ticket t;
    if (auto r = parse_new_session_ticket(m.body, t); !r)
      return r;
    if constexpr (is_quic<P>) {
      // RFC 9001 4.6.1: a ticket's early_data, if any, must hold 0xffffffff.
      if (const extension* e = t.extensions.find(ext::early_data)) {
        auto v = parse_early_data_ticket(e->data);
        if (!v)
          return std::unexpected(v.error());
        if (*v != 0xffffffffu) {
          this->quic_.violation = true;
          return std::unexpected(alert::illegal_parameter);
        }
      }
    }
    if (t.ticket_lifetime > max_ticket_lifetime)
      return std::unexpected(alert::illegal_parameter);
    if (t.ticket_lifetime == 0)
      return {}; // to be discarded at once (4.6.1)
    ticket_ = session{};
    suites::visit(this->suite_, [&](auto suite) {
      using H = typename decltype(suite)::hash;
      secret<H> psk;
      (void)resumption_psk<H>(base::template get<H>(this->res_master_), t.ticket_nonce, psk);
      std::memcpy(ticket_.psk.data().data(), psk.view().data(), H::digest_size);
      ticket_.psk_size = H::digest_size;
      const auto b = detail::session_binding<H>(host_, {});
      std::memcpy(ticket_.name_binding.data(), b.data(), H::digest_size);
    });
    ticket_.suite = this->suite_;
    ticket_.ticket = {}; // the caller's copy of s.data, which lives only until the next step
    ticket_.age_add = t.ticket_age_add;
    ticket_.lifetime = t.ticket_lifetime;
    ticket_.received_ms = cfg_.clock.unix_ms();
    s.what = event::ticket;
    s.data = t.ticket;
    return {};
  }

  config cfg_;
  share_variant share_;
  session ticket_;
  x509::public_key_view peer_key_;
  std::byte peer_spki_[schemes::max_spki];
  std::byte random_[32]{};
  std::byte session_id_[32]{};
  std::string_view sni_;
  std::string_view host_; // server_name without a trailing dot
  extension_types sent_;  // the extensions of our last ClientHello (write_hello)
  std::size_t alpn_index_ = static_cast<std::size_t>(-1);
  std::uint16_t share_group_ = 0;
  std::uint16_t scheme_ = 0;
  std::uint8_t session_id_size_ = 0;
  state state_ = state::idle;
  bool psk_dropped_ = false;
  bool offer_psk_ = false;
  bool psk_accepted_ = false;
  bool ccs_sent_ = false;
  bool hello_retried_ = false;
  bool certificate_requested_ = false;
};

} // namespace vtr::tls
